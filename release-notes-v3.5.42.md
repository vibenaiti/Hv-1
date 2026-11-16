# v3.5.42 — Camada final: censo por página (pin), validação semântica do luau_load e LOCAL_BOOTSTRAP fail-closed

Data: 2026-11-16. Verificação: `roblox/tool/verify-prod.sh` → **78 pass, 0 fail, 0 skip**
(execução com o cliente 0.746.0.55699 / `f0ea5da9412f4e35` vivo, pid 23736).

## Escopo

- **`luau_bait.{h,cpp}` — modo PIN (censo por página com hash)**: 5 funções novas públicas
  (`lbait_pages_measure`, `lbait_pages_diff`, `lbait_range_hash`, `lbait_pin_classify`,
  `lbait_pin_aggregate`, `lbait_pin_run`). Cada página de `.text` recebe um hash FNV-1a de 64 bits;
  o diff antes/depois classifica cada página em **estável / mudou / ficou legível / perdida**. A
  leitura é sempre alinhada à página (RPM é tudo-ou-nada entre páginas e devolve 0 B **sem erro**).
- **`lua_executor.cpp` — `lx_validate_luau_load_internal`**: valida a RVA de `luau_load` sem
  DataModel/place/rede. Emite o shim de 5 argumentos (env=0) numa página RWX do alvo, carrega o blob
  real do `hv_compile`, executa por `f_call` e exige **o valor** (42). Depois confere o estado do
  host: `L->top` igual, janela de 64 B de slots (incluindo o slot usado) byte-idêntica, cabeçalho da
  `gt` (tt/lsizenode/node) intacto. Guarda de sanidade antes de entrar: `blob_len >= 8` e
  `blob[0] == 0x0D`.
- **`production_optimizer.{h,cpp}` — fase LOCAL_BOOTSTRAP**: `po_local_bootstrap_probe` varre o
  `.text` **vivo** do alvo por página legível (VirtualQueryEx) atrás do needle do loader de place, em
  ASCII e UTF-16, e publica hits + 24 B do primeiro hit. `ready` nunca é 1 neste build: sem
  assinatura/ABI provada a fase **não chama nada** (fail-closed) e nomeia o motivo.
- **`production_runner.{h,cpp}`**: `ProdOpts.local_place` + estágio `local_bootstrap` +
  bloco `local_bootstrap` no JSON + erro nomeado `ERROR_LOCAL_BOOTSTRAP_UNAVAILABLE`.
- **`hv_dr.cpp`**: flag `--local-place <path>`.
- **`rcm_selftest.cpp`**: modos `--pin-unit` (unit test de classificação/agregação/diff),
  `--pin-drive`, `--sem-drive` (com `expect` parametrizável) e `--mem-census` (read-only:
  censo ×2 + hash por alvo + varredura do needle).
- **`verify-prod.sh`**: seções 5i2/5j/5k/5l (16 checagens novas) + contador de SKIP explicito.

## Medido — cliente vivo (read-only, nenhuma escrita, nenhuma chamada)

```
.text = 0x6561C1C = 106.258.972 B, 25954 páginas
legíveis: 35.434.496 B (33,4%)   ->  35.438.592 B em 800 ms
páginas: estaveis=8646 mudaram=0 novas=6 perdidas=5     (sem ação nossa)
alvo rawrun  0xC6F0    página 0xC000     legível=1  hash 0x9D9DFC260363EC41 (estável ×8)
alvo throw   0x26360E0 página 0x2636000  legível=1  hash 0xA7CDF316715DA43A (estável ×6)
alvo f_call  0x46D1E60 página 0x46D1000  legível=0  (RPM err=299 no byte 0)
needle "LoadPlace": 1 hit ASCII, 0 UTF-16, RVA 0x7626A87, dump="LoadPlaceStreamSize"
```

Conclusões que os números sustentam:

1. **A página do `f_call` está ilegível agora** — não é "RVA instável", é página fechada: o
   dispatcher não pode ser chamado nesse estado, e nenhuma varredura daquele endereço vai classificá-lo.
2. **A âncora de build casa byte a byte**: os 16 B de `luaD_throw`
   (`48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20 E8`) em RVA `0x26360E0` → identidade do binário
   confirmada por leitura direta, independente de tabela.
3. **O mapa de páginas oscila sozinho**: 6 páginas ficaram legíveis e 5 sumiram em 800 ms sem
   nenhuma ação do processo de análise. "Fixar por toque" não é verificável como estado estável —
   o modo PIN mede e publica isso em vez de afirmar.
4. **O único `LoadPlace*` do cliente é `LoadPlaceStreamSize`** — campo de serialização de place,
   não um loader chamável. Um bootstrap local por símbolo interno não tem alvo para chamar.

## Medido — alvo de controle (rcm_selftest, VM sintética)

```
PIN  (baits/vm_pin.lua): bait=1 ret=1 tt=3 | páginas 61 -> 61 (247.008 B) estaveis=61
                          mudaram=0 novas=0 perdidas=0 | alvos PINNED   (94 ms)
SEM  42:  luau_load chamado=1 rax=0 tt_funcao=7 | retorno tt=3 valor=42 esperado=42
          top 0x…10B0->0x…10B0 restaurado | slots 64 B intactos | gt intacta   (110 ms)
SEM  41:  SEM=FAIL valor=42 esperado=41 (controle negativo: a asserção não é tautológica)
SEM   4 B: SEM=FAIL sem chamar luau_load (guarda antes da chamada)
LB   NO_SYMBOL hits=0/0 em 0x59450 B do .text (needle montado em runtime)   (0 ms)
```

## Pontos fracos declarados

- **A fixture de `luau_load` do alvo de controle é um stub**: ela valida tamanho/`env==0`/versão,
  mas **não parseia o container**. Logo o controle negativo "blob truncado" só é honesto no limiar da
  guarda (`< 8 B`); um blob de 16 B truncado *passa* no controle porque a fixture não decodifica.
  Quem realmente parseia é o `luau_load` do cliente — e ele exige DataModel para ter `loadstring`.
- **O modo PIN não prova pinagem no cliente**: ele mede. No cliente a página do `f_call` não é
  legível e o mapa muda sozinho; o veredito correto é "não provado", não "pineado".
- **`hv2ctl` (MCP) falha nos dois canais**: `uis status` → `pipe hv2-ctl indisponivel (executor nao
  esta rodando)`; `hv_mem_read` no VA da âncora → `ReadProcessMemory err=299 rd=0` **enquanto** um
  RPM direto no mesmo VA lê 16 B corretos (6 leituras). O instrumento MCP está mentindo aqui; os
  números acima vêm do canal direto com a mesma disciplina.
- **A varredura do LOCAL_BOOTSTRAP se auto-casava**: um literal do needle no nosso `.text` produzia
  3 hits ASCII + 1 UTF-16 no alvo de controle. Corrigido montando o needle em runtime (XOR);
  medido depois: 0/0.

## Arquivos

11 arquivos alterados (+929/−29) + `roblox/tool/baits/vm_pin.lua` (novo, 77 linhas).

Binários (`sha256`, dos executáveis SHIPADOS nesta rodada — rebuild muda o timestamp do PE):
- `hv_dr.exe`        740272d9adfbd939894e06f76e56611fee1b480cfbb239d74f58f18e829dc7cb
- `rcm_selftest.exe` 7c27b1614dbfb538213923c68c13c8a4ca0ab4946c369d7b3c9f77fe04d3212e
- `state_scanner.exe` 5da773610fa30b6c9c48ff3fc4168346bf33d2c13baa933eb47138a3fbbf3e2f
- `mo-rbx-host.exe`  6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f
- `mo-rbx-ui.exe`    07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3