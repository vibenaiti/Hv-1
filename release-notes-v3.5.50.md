# v3.5.50 — Sistema de Gestão de Assinaturas (mapa por build, derivação pela âncora do throw, uid da memória)

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` com o cliente aberto →
**verify-prod 173 pass / 4 fail / 0 skip** e **verify-all 15 PASS / 0 FAIL / 3 SKIP**.
Os 4 FAIL são os mesmos 4 casos ancorados em byte da **build 0.746** (medidos como FAIL só quando o
cliente é 0.747 — tabela por build no anexo da v3.5.49); nenhum caso desta versão falha.

## 1. `build_signatures.json` (na raiz do projeto) — 100% dirigido por dados

```
id=0.747.0.377     hash=4ea8e85481e34f46  off_place=0x388 off_children=0x280 off_uid=0xB8 off_parent=0x60
                                          throw=0x266A470 rawrun=0x266A440 f_call=0x268D6F0
id=0.747.0.7471481 hash=4ea8e85481e34f46  (ALIAS do MESMO binário: o recurso do módulo diz 0.747.0.377 e
                                          o nome do log diz 0.747.0.7471481) — mesmos valores
id=0.746.0.55699   hash=null              off_place=0x368 off_children=0x280 off_uid=null off_parent=null
                                          throw=0x26360E0 rawrun=null f_call=null
                                          (null = NÃO medido naquela build; o mapa não inventa offset)
```

Carregador `po_load_build_signatures`/`po_build_sig_find` em `production_optimizer.cpp` e integração no
`hv_dr`: build detectada e **ausente do mapa → `ERROR_UNKNOWN_BUILD`, exit 5, nada é chamado no alvo**.
A chave só é aceita quando a versão vem do **recurso do próprio módulo** (`bd.version_trusted`) — medido:
para um alvo que não é o cliente o `bd_detect` devolve a versão do log e a bancada era recusada.

## 2. Derivação pela âncora do throw (`po_derive_vm_functions`)

Medido no cliente vivo (build 0.747.0.377, pid 23736), varrendo 69,4–75,3 MB da .text (≈47,5% do módulo):

```
DERIVE build=0.747.0.377 hash=4ea8e85481e34f46 no_mapa=SIM
DERIVE throw=0x266A470(hits=1) rawrun=0x266A440(hits=1 delta=-48) f_call=0x268D6F0(aob_hits=3 xref=1) mapa=IGUAL
DERIVE=OK
```

Método, com as contagens que sustentam cada etapa:

| Etapa | AOB | hits | Critério de aceitação |
|---|---|---|---|
| `luaD_throw` | `48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20` (15 B) | **1** | único → âncora |
| `luaD_rawrunprotected` | `48 89 4C 24 08 48 83 EC 38 48 8B C2` (12 B) | **1** | único **e** delta com o throw igual ao do mapa (`-0x30`); senão `ERROR_DELTA_MISMATCH` |
| `f_call` (Pfunc) | `40 53 55 56 48 81 EC 80 00 00 00` (11 B) | **3** | **AOB sozinha não certifica**: exige `lea rdx,[rip+Pfunc]` a ≤24 B de um `E8` cujo alvo é o rawrun — 1 site só em `0x268D6F0` |

**Premissa do briefing refutada por medição:** f_call **não** está a ±64 KB do throw — está a
**0x223280 (2,24 MB)** dele. Proximidade sozinha nunca acharia f_call; o que desambigua é o xref a
`luaD_rawrunprotected` (44 call sites para o rawrun foram medidos).

`--update-signatures` reescreve o mapa com o que foi derivado (mesma lista, entrada da build atualizada).

## 3. `--uid` vira hint: o uid sai da MEMÓRIA (`po_extract_session_uid`)

Certifica o LocalPlayer pelo back-pointer do Parent (offsets do mapa) e lê o UserId **do próprio objeto**.
Divergência com `--uid` → `WARNING_UID_MISMATCH` **e a memória vence**. Medido na bancada:

```
RUN sig: off_place=0x1A0 off_children=0x70            <- offsets vindos do MAPA (não do código)
MEASURE uid: ok=1 player=0x1C7C9C32400 uid_mem=4242424242 uid_hint=999 mismatch=1
WARNING_UID_MISMATCH: --uid=999 mas a memoria do LocalPlayer diz 4242424242; usando o da MEMORIA
RUN status=SUCCESS ... valor=42
JSON: player_uid_memory=4242424242 player_uid_hint=999 uid_mismatch=true signature_source=map
```

`--uid-strict` preserva o comportamento antigo (hint manda) para quem precisa do modo estrito.

## 4. Checagens novas na suíte (seção 5t, 13 checagens, todas PASS)

`mapa carrega 3 entradas` · `entrada 0.747 traz os RVAs medidos` · `0.746 publica null no que NÃO foi
medido` · `build desconhecida -> exit 5 (fail-closed)` · `JSON nomeia ERROR_UNKNOWN_BUILD` · `offsets
aplicados PELO MAPA` · `--uid errado -> WARNING_UID_MISMATCH` · `uid da MEMÓRIA venceu o hint` · `chunk
roda com o uid da memória` · `throw/rawrun/f_call derivados no cliente vivo` · `AOB do throw e do rawrun
com 1 hit cada` · `f_call desambiguado por xref (AOB tinha 3 hits)` · `derivacao == mapa`.

## Análise de risco (do "proximity scan")

1. **AOB não-única**: a de f_call tem 3 hits em 74 MB → aceitar por AOB seria aceitar 2 falsos positivos.
   O guard é estrutural (xref + exigir exatamente 1 site) e a contagem vai no JSON.
2. **Delta como contrato**: o rawrun tem de estar exatamente a `-0x30` do throw (valor do mapa). Um
   falso positivo com delta diferente vira `ERROR_DELTA_MISMATCH` em vez de RVA errada.
3. **Fail-closed em três níveis**: build fora do mapa (`ERROR_UNKNOWN_BUILD`), campo não medido
   (`ERROR_INCOMPLETE_SIGNATURE` no consumidor) e ambiguidade (`ERROR_FCALL_AMBIGUOUS`).
4. **Sem certificação, sem execução**: script com dep≠0 e LocalPlayer não certificado continua
   `DENY_NO_PLAYER`/`ERROR_NO_PLAYER` (exit 4).

## Pontos fracos declarados

- A AOB do throw é de 15 B (a mesma família nas duas builds medidas) — se um dia houver >1 hit, a
  derivação inteira falha fechada (é o comportamento desejado, mas significa "sem RVA").
- A entrada 0.746 tem `off_uid/off_parent/rawrun/f_call = null`: operação dependente de jogador nessa
  build exige medição nova (o mapa não chuta).
- O alias `0.747.0.7471481` é um nome de log, não um hash: os dois ids apontam para `4ea8e85481e34f46`.
- A varredura de derivação custa ~70-75 MB de leitura (~10-20 s) e é por rodada; em produção o mapa
  responde primeiro e a derivação só roda com `--update-signatures` (ou quando o mapa falhar).
- Os 4 casos de fingerprint/produção seguem vermelhos **enquanto o cliente for 0.747** (âncoras de byte
  da 0.746) — o mapa novo não os conserta: eles medem `needle_hits` de um fingerprint antigo.

## Arquivos

`build_signatures.json` (raiz), `roblox/tool/probes/production_optimizer.{h,cpp}` (mapa + derivação +
`po_extract_session_uid` + `po_update_signatures`), `hv_dr.cpp` (`--signatures`, `--update-signatures`,
`--uid-strict`, `--sig-strict-build`, fail-closed, campos novos no JSON), `rcm_selftest.cpp`
(`--builds`, `--derive-vm`, `--session-uid`), `po_sig.py`/`po_aob2.py`/`xref_fcall.py` (probes de
medição das AOB/xref), `roblox/tool/verify-prod.sh` (seção 5t).

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.50.sha256`):
- `hv_dr.exe`         eefddc4ebaf6c487d9dcfd567b00e468ac8d72f3ebeb6291b0de971d3783f7e0
- `rcm_selftest.exe`  969b764c7dad0588b0d9b624f9926749bbf41131f3bdad4320c3d675539ab52b
- `state_scanner.exe` aaeaa1f8285e5c63b066e7537255fb6e8f7f1ce6dd7fc575fb847954223e81c1

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
