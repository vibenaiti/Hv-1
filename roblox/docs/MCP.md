# hv2mcp — controlador do executor por MCP

Servidor MCP local (stdio, JSON-RPC 2.0, sem dependências) que dá a um agente controle
total do executor HV-2: leitura/escrita no jogo, execução de script no cliente vivo,
compilação, filesystem e controle da UI.

```
Hermes  --MCP-->  hv2mcp (node)  --processo-->  hv2ctl.exe   --IOCTL/CR3-walk-->  Roblox
                                     |
                                     +--named pipe \\.\pipe\hv2-ctl-->  mo-rbx-ui.exe (cliente vivo)
```

## Registro no Hermes

```bash
hermes mcp add hv2 --command cmd.exe --args /c 'C:\hv\hv2mcp\run.cmd'
hermes mcp list                 # hv2 ... 17 tools  enabled
hermes mcp test hv2
```
Observação: em bash, caminhos com `\` precisam de aspas simples (`'C:\hv\...'`); sem elas o
shell come as barras e o servidor não sobe ("Connection closed").

Ferramentas aparecem como `mcp_hv2_<nome>`. Requer nova sessão ou `/reload-mcp`.

## Ferramentas (19)

| Ferramenta | Argumentos | O que faz |
|---|---|---|
| `hv2ctl caps` (CLI) | — | manifesto de capacidades em JSON, mesma fonte do `--status` |
| `hv_status` | — | pid/base, place/job, jogadores, WS alvo, lock, overlay/painel |
| `hv_probe` | — | DataModel, servidor, local player (nome/UserId/char), posição, Humanoid, câmera |
| `hv_read` | `va`, `n=32`, `as_text=false` | leitura física por VA (falha explícita) |
| `hv_write` | `va`, `hex` | escrita com readback |
| `hv_players` | — | lista com pos/dist/HP/UserId |
| `hv_radar` | `ticks=1`, `interval_ms=500` | N ticks de posições |
| `hv_scripts` | `root?`, `depth=6` | walk de LocalScript/ModuleScript/Script (VA, bytecode, hash) |
| `hv_instance` | `va`, `child?`, `depth?` | classe/nome/parent, filho por nome ou árvore |
| `hv_modules` | — | manifesto (estado full/partial/absent + motivo) |
| `hv_exec` | `code`, `wait_ms=1200` | executa Luau no cliente vivo e devolve o log novo |
| `hv_exec_file` | `path`, `wait_ms=1500` | executa arquivo local (empacota `require("./x")`) |
| `hv_exec_url` | `url`, `wait_ms=2000` | baixa e executa script da web |
| `hv_log` | `n=60` | últimas linhas do log do executor |
| `hv_ui` | `overlay`/`panel`/`tab`/`ws`/`lock`/`jp_index`/`vk`/`quit` | controle da UI (tab: 0=EXECUTOR, 1=SCRIPTS, 2=INFO) |
| `hv_fs` | `op`(read/write/list/delete), `path`, `data?` | sandbox `C:\hv\rbx-fs` + leitura sob `C:\hv` |
| `hv_build` | `op`(downlevel/bundle/minify/check), `input`, `output?` | compilador darklua + check de sintaxe |
| `hv_library` | `op`(list/fetch/run/autoload/remove), `name?`, `url?` | biblioteca de scripts externos: baixa, executa e marca para autoload |
| `hv_compat_probe` | `target`, `runner?`(live/host), `strict?`, `budget_s?` | audita QUALQUER script e devolve veredito A/B/C + evidência (bytes/hash/blobs/VM, capacidades chamadas, misses, falhas silenciosas) |
| `hv_test_run` | `code`\|`path`, `wait_ms=4000` | roda um teste e devolve só o log dele |

## Camada de baixo: `hv2ctl.exe`

Toda operação é um subprocesso `hv2ctl` com saída JSON de uma linha. Comandos:

```bat
hv2ctl status
hv2ctl probe [--pid N]
hv2ctl read  <va-hex> <n> [--text]
hv2ctl write <va-hex> <hexbytes>
hv2ctl ws <valor> | jp <valor>
hv2ctl players
hv2ctl radar [--ticks N] [--interval ms]
hv2ctl scripts [--root <va>] [--depth N]
hv2ctl child <va> <nome> | class <va> | tree <va> [--depth N]
hv2ctl uis '{"cmd":"..."}'      JSON inline para o pipe da UI
hv2ctl ui <arquivo.json>        JSON a partir de arquivo
```

## Canal de controle da UI (`\\.\pipe\hv2-ctl`)

Uma linha JSON por requisição, uma por resposta:

| Comando | Resposta |
|---|---|
| `{"cmd":"status"}` | pid, base, place, job, ws_target, lock, overlay, panel, players |
| `{"cmd":"log","n":80}` | últimas N linhas do log |
| `{"cmd":"exec","code":"..."}` | enfileira no worker (mesmo caminho do EXECUTE) |
| `{"cmd":"execfile","path":"..."}` | idem, lendo arquivo |
| `{"cmd":"execurl","url":"..."}` | `loadstring(game:HttpGet(url))()` |
| `{"cmd":"ws","value":40,"lock":true}` | alvo de WalkSpeed + lock |
| `{"cmd":"jp","index":1..3}` | alvo de JumpPower |
| `{"cmd":"lock","on":true}` | liga/desliga o lock |
| `{"cmd":"overlay","on":true}` | overlay in-game on/off |
| `{"cmd":"panel","on":true}` | painel on/off |
| `{"cmd":"modules"}` | manifesto serializado |
| `{"cmd":"hotkey","vk":45}` | pressiona tecla virtual |
| `{"cmd":"quit"}` | encerra o executor |

## Auditoria de compatibilidade (`hv_compat_probe`)

Harness completo em `roblox/tool/compat` (deploy em `C:\hv\compat`), documentação em
`docs/COMPAT-HARNESS.md`. Roda no executor vivo (ou no host offline) e mede:

- estático: bytes, sha256, sintaxe, blobs (base85/base64 + magics), sinais de VM-em-Lua, tokens;
- dinâmico: compilou? rodou? erro+traceback, tempo, **capacidades chamadas** (contagem por nome),
  **misses** de global, **falhas silenciosas** (nativo devolvendo nil), escritas em _G;
- veredito: **A** roda · **B** roda com limitação nomeada · **C** bloqueado (por capacidade
  in-process nomeada, ou por container opaco sem decodificação).

O proxy é do **ambiente real** (`getfenv(0)`), não de `_G` — foi o erro da primeira auditoria:
payload ofuscado resolve símbolos no ambiente do próprio chunk.

## Scripts externos (estilo Wave)

- `hv_library fetch url=... [name=...]` baixa (Node, segue até 3 redirects) e grava em
  `C:\hvbx-scripts\library\`.
- `hv_library run name=...` executa a partir da biblioteca (mesmo caminho do painel).
- `hv_library autoload name=...` copia para `autoload/`; esses scripts rodam **antes** de
  cada script do usuário e o log registra `[auto] <arquivo> ok`.
- No painel, os mesmos fluxos existem na aba SCRIPTS (RUN LIB / FETCH / AUTOLOAD).

## Segurança e limites

- O pipe fica em `\\.\pipe\hv2-ctl` na máquina local; qualquer processo do usuário pode abrir.
  Não há autenticação: trate como canal local de confiança (é uma ferramenta de bancada do
  próprio dono). Se virar multi-usuário, adicionar token por sessão.
- `hv_fs` escreve só dentro de `C:\hv\rbx-fs`; leitura é restrita a caminhos sob `C:\hv`.
- `hv_write` mexe em memória do processo alvo: não há undo. Prefira `hv_read` antes.
- `hv_exec` roda código arbitrário no cliente: é o objetivo do produto, mas não há sandbox.

## Fluxo típico de teste

```
hv_status                       -> o executor está vivo? qual jogo?
hv_probe                        -> offsets ok? (place, posição, HP)
hv_exec_file HV2_TESTE.lua      -> suite em jogo
hv_log n=120                    -> log completo da suite
hv_test_run path=... wait_ms=6000
hv_build op=check input=script.luau
```
