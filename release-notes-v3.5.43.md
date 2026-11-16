# v3.5.43 — Auditoria de consistência: janela de pilha mensurável, censo de referências e o veredito sobre LoadPlaceStreamSize

Data: 2026-11-16. Verificação: `roblox/tool/verify-prod.sh` → **83 pass, 0 fail, 0 skip**
(cliente 0.746.0.55699 / `f0ea5da9412f4e35` vivo, pid 23736).

Correções nascidas de três afirmações da auditoria que não se sustentavam na medição.

## 1. A janela de pilha agora tem tamanho publicado (e era 64 B)

`lx_validate_luau_load_internal` ganhou `win_cap` e passou a tentar do MAIOR cap para o menor,
publicando o tamanho **realmente lido** (`window_bytes`) e o pedido (`window_cap`). Antes o relatório
dizia "slots 64 B intactos" sem provar que 64 B era o que dava para medir.

Medido no alvo de controle (`rcm_selftest`, mesma chamada: `luau_load` + `f_call`):

```
cap=64     janela=64B      slots=1 gt=1 ok=1   93 ms
cap=256    janela=256B     slots=1 gt=1 ok=1   93 ms
cap=1024   janela=1024B    slots=1 gt=1 ok=1   93 ms
cap=4096   janela=4096B    slots=1 gt=1 ok=1   93 ms     <- 256 TValues, 64x a janela antiga
cap=16384  janela=1024B    slots=1 gt=1 ok=1   78 ms     <- pediu 16 KB, só 1 KB é legível
```

Consequência para a asserção: "intacto" vale para 4096 B em torno da chamada; acima disso a leitura
não fecha (fronteira de região), então **o maior número honesto é 4096 B**, não 64 B.

## 2. `LoadPlaceStreamSize`: censo de referências em vez de symbol genérico

`po_local_bootstrap_probe` passou a (a) nomear o alvo pelo próprio dump (`target`), (b) varrer a
imagem por referências ao texto — `lea/mov reg,[rip+disp32]` com REX.W e qword absoluto — em UMA
passada, e (c) classificar o papel. Status novos: `REF_ORPHAN` (texto sem referência) e
`REF_UNVALIDATED` (referência existe, ABI não provada). Ambos mantêm `ready=0`: nada é chamado.

Medido no cliente vivo (read-only, uma passada de 84.306.064 B de memória legível):

```
status=REF_ORPHAN target="LoadPlaceStreamSize" role=DATA_FIELD_SEM_REF
hits=1/0 dump="LoadPlaceStreamSize....." xref_lea=0 xref_qword=0   (1125 ms)
```

Ou seja: o único `LoadPlace*` do cliente **não tem uma única referência** em 84,3 MB legíveis —
é campo de dado de serialização. Chamá-lo porque "o nome parece um loader" seria inventar símbolo.
Ressalva declarada: 33,16 % do `.text` está ilegível nesta sessão, então isso é **ausência de
evidência**, não prova de ausência.

## 3. Números do cliente vivo que a auditoria pediu (re-medidos hoje)

```
.text            0x6561C1C = 106.258.972 B, 25954 páginas, 8603 legíveis (33,16 %)
rawrun 0xC6F0    página 0xC000     legível=1  hash 0x9D9DFC260363EC41 (igual nas duas passadas)
f_call 0x46D1E60 página 0x46D1000  legível=0  (RPM err=299 no primeiro byte)
âncora 0x26360E0 página 0x2636000  legível=1  hash 0xA7CDF316715DA43A
PIN do controle  61 páginas = 0,235 % das páginas do cliente e 0,709 % das legíveis
```

## Pontos fracos declarados

- O PIN continua sendo uma medida do ALVO DE CONTROLE. 61 páginas equivalem a 0,235 % do cliente;
  a transferência de "pineado" para o cliente não existe e não é afirmada em lugar nenhum do JSON.
- O censo de referências só vê o que é legível (84,3 MB nesta sessão). Referência em página fechada
  não aparece — por isso o status é `REF_ORPHAN`, não "não é função".
- A fixture de `luau_load` do controle não parseia container; a guarda de sanidade cobre `< 8 B`.
- `hv2ctl` (MCP) segue inoperante neste host: `uis status` → `pipe hv2-ctl indisponivel` e
  `hv_mem_read` → `err=299` num VA que um `ReadProcessMemory` direto lê sem erro.

## Arquivos e hashes

`lua_executor.{h,cpp}`, `production_optimizer.{h,cpp}`, `production_runner.cpp`, `rcm_selftest.cpp`,
`verify-prod.sh`.

Binários (`sha256` — mudam a cada rebuild por causa do timestamp do PE; a fonte é
`release-notes-v3.5.43.sha256`, regenerado no MESMO commit em que os binários foram construídos):
- `hv_dr.exe`         33b88b8e9b5c0726ed3ff50c1f912fdca287b34b8cfbe1e818e5399eb928212a
- `rcm_selftest.exe`  485e68fe36c91dcf13af3fddcd0675add6d231f24e6b6c0d364c7e3a93ade7f3
- `state_scanner.exe` aa742a4866743ff7c8ff4a579621811cc9d6302be8a50ecf48a4d2eab79a4f11

Artefatos do produto (inalterados nesta rodada, exigidos pelo `verify-all.sh`):
- `mo-rbx-host.exe`  6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f
- `mo-rbx-ui.exe`    07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3

Mesmos valores em `release-notes-v3.5.43.sha256`.