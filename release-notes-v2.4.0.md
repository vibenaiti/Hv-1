# v2.4.0 — harness de compatibilidade (P0 do agente) + aliases do Wave + auditoria via MCP

Release que troca "corrigir script por script" por um **mecanismo**: um harness que audita
qualquer script externo e classifica a compatibilidade por medição, plugado no MCP. Também
traz os P0 e os aliases de superfície achados pelos dois agentes externos.

## O que foi integrado

### 1. Harness de compatibilidade (agente A) — `roblox/tool/compat`, deploy `C:\hv\compat`

- `compat_probe.lua` — lente dinâmica: monta proxy do **ambiente real** (`getfenv(0)`),
  reencaminha `getfenv`/`load`/`loadstring`, registra misses de global, capacidades chamadas
  (contagem por nome), falhas silenciosas (nativo devolvendo nil), escritas, erro+traceback.
- `hvcompat.py` + `hvcompat.cmd` — orquestrador: aquisição URL/arquivo + sha256, checagem de
  sintaxe, detecção/decodificação de containers (base85/base64 + gzip/zlib/LZ4), assinatura de
  VM-em-Lua, manifesto do runner, veredito **A/B/C** com `evidence_level`.
- Ferramenta MCP nova **`hv_compat_probe`** (19 ferramentas no total) — roda o harness e devolve
  o relatório estruturado.
- CLI: **`hv2ctl caps`** devolve o manifesto de capacidades em JSON.

### 2. Correção de método na auditoria

A primeira auditoria (minha) instrumentou `_G` e não achou nada porque o payload resolve o
ambiente por **`getfenv(0)`**. O harness mede o ambiente do próprio chunk. Registrado em
`docs/MCP.md` e no relatório.

### 3. Superfície do Wave (agente B) — `docs/WAVE-SURFACE.md` (731 linhas)

Extração estática da instalação local (888 MB): o Wave embute `lsp.d.luau` (blob UTF-16,
21.892 chars, offset `0x173454`) → **221 identificadores = 203 funções + 18 classes**.
Isso corrige o número que eu vinha citando ("184") — número de site, não o medido.
Também documenta como o Wave executa (Loader.exe/Module.dll Themida, WebSocket loopback na
porta do arquivo `Port` = 64920, multi-instance via `ROBLOX_singletonEvent`), extras
(Pre-ReplicatedFirst, RakNet, ScriptHub, Wave MCP com token) e a classificação de 151 nomes
ausentes no nosso manifesto: 72 implementáveis fora de processo, 78 só in-process, 1 irrelevante.

### 4. Aliases de superfície (custo baixo, ganho imediato)

`queueonteleport`, `printconsole`, `get_thread_identity`, `set_thread_identity`, `httpget`,
`httppost`, `keyclick`, `rconsolehide`, `rconsoledebug` (+ `keyrelease`, `dofile`,
`base64encode/decode` que já existiam). Manifesto passou de **111 → 120 funções**.

## Defeitos P0 corrigidos (achados pelo agente A)

| # | Defeito | Efeito | Correção |
|---|---|---|---|
| D2 | `l_print` usava `lua_tostring` e `strcat` em `char[1024]` | booleano saía como `nil`; risco de overflow | `luaL_tolstring` (respeita `__tostring`) + buffer que cresce |
| D1 | `loadfile`/`dofile` passavam **fonte crua** para `luau_load` | `bytecode version mismatch` em qualquer arquivo | compila com `compile_source` antes do `luau_load` |
| D3 | runner CLI `--exec` sem `game` | limitação de medição offline | documentado (host não tem jogo por desenho) |
| D4 | manifesto só em texto | veredito sem fonte confiável | `hv2ctl caps` + `{"cmd":"modules"}` no pipe |

Verificado ao vivo: `print(true, false, nil, {}, 1.5)` → `true false nil table: 0x… 1.5`;
`loadfile` → function; `dofile` → `[dofile] rodou 42`; os 9 aliases são `function`.

## Veredito do script alvo (medido no executor vivo, 2.4.0)

```
runid hvc21434720 · runner live · 1184665 bytes · sha256 7375330…
sintaxe OK · blob base85 1151944 chars → 921552 bytes, entropia 7.458, magic custom/opaque
compiled=1 ran=0 · err loadstring:10: attempt to call a nil value
calls: setmetatable=1119 tonumber=197 rawset=38 select=8 getgenv=5 type=5 pcall=2
       identifyexecutor=1 print=1 loadstring=1 tostring=1 getfenv=1
miss=0 · silent=0 · writes=0 · env_keycount=145
verdict: C / undetermined — container opaco; nenhuma capacidade ausente nomeada
```

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx-ui.exe | 1477632 | `55B0A3F722C920DC62E31221E7D4CA21C4CF1C9BD1D2DCEC914CDB0AC792E7DA` |
| mo-rbx-host.exe | 1417216 | `6EE1B43E92EA3D09AE5F28EF0C70E681DDFE97B7B4B7A6439D70B924F3057646` |
| hv2ctl.exe | 790016 | `DA2894E20D90710A385D4957F49BD89E2D351A6729B2166B44D3C0F4A8AB8020` |
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

Selftest: **64 pass / 0 fail em 4008 ms** · manifesto **18 módulos / 120 funções**.

## Known issues

- O script alvo segue classe **C**: o container do payload não decodifica com os magics
  testados (gzip/zlib/LZ4/bytecode). Só decodificar o ofuscador resolve — é trabalho de
  engenharia reversa, caso a caso, não capacidade do executor.
- `evidence=undetermined` é honesto, não falha do harness: sem nome, não se inventa nome.
- 78 dos 151 nomes do Wave são **in-process** (hooks/remotes/RakNet) — impossíveis no desenho
  externo, permanecem `absent` no manifesto.
- Runner `host` não tem `game` (por desenho); use `live` para medir scripts de jogo.
- `events_truncated` pode marcar 1 em payloads grandes (teto de eventos do probe).

## Documentação nova

`docs/COMPAT-HARNESS.md` (relatório completo do mecanismo, matriz de testes e prioridades),
`docs/WAVE-SURFACE.md` (superfície do Wave com evidência por offset), `roblox/tool/compat/*`.