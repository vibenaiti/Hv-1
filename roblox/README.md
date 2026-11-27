# HV-2 / M/O 2.3 — executor modular, UI no padrão Null e scripts externos

Executor estilo Wave para Roblox rodando **sobre o hypervisor HV-1**: leitura/escrita de
memória física pelo canal `\\.\NUL` com CR3-walk no driver. **Zero injeção, zero módulo no
processo alvo** — Hyperion/Byfron (user-mode) não vê acesso físico.

Esta é a geração **2.0**: o 1.0 era um binário monolítico; aqui existe um core, 13 módulos
com manifesto auditável e o compilador `darklua` acoplado.

## Componentes

| Binário | Papel |
|---|---|
| `mo-rbx-ui.exe` | Painel + overlay in-game (INSERT/F4/HOME), host Luau, Drawing, módulos |
| `mo-rbx-host.exe` | CLI: `--selftest`, `--status`, `--check`, `--run`, `--exec`, `--attach` |
| `mo-rbx.exe` | CLI de memória: probe, radar, walkspeed/ws2/jump/wslock, scripts, cdump |
| `rbxcc.exe` | Compilador: `downlevel` (Luau→Lua 5.1), `bundle` (`require("./x")`), `minify` |

Números da release: **17 módulos / 99 nomes** no manifesto, **68 funções registradas**
pelos módulos do core, **51 asserções offline, 0 falhas** (`docs/MODULES.md`).

## Uso rápido

```
hv-up.bat                                   :: HV ativo + Roblox aberto
mo-rbx-host.exe --status                    :: cobertura declarada
mo-rbx-host.exe --selftest tests\selftest.luau
mo-rbx-host.exe --run script.luau --attach   :: sem canal, leituras falham (fail-closed)
```

No painel: INSERT abre o executor, cole o script, EXECUTE. Se o script usar
`require("./mod")`, o painel chama `rbxcc bundle` antes de executar (`[build] bundle ok`).

## API de script

Camada de jogo (offsets do client):

```lua
getlocalplayer() getplayers() getposition([nome]) gethealth([nome])
setwalkspeed(n) setjumppower(n) getwalkspeed() teleport(x,y,z)
worldtoscreen(x,y,z) -> sx, sy, ok        iskey(vk)  getlookvec()
fullbright()  fpsunlock([fps])  facecam()  getcameracframe()  getcamerafov()
game:GetService("Players"|"Workspace"|...)  game.PlaceId  game.JobId  workspace
inst.Name/.ClassName/.Parent  :FindFirstChild/:WaitForChild/:GetChildren/:IsA/:FindFirstChildOfClass
humanoid.WalkSpeed/.JumpPower/.Health (get+set)   part.Position/Size/Velocity
Drawing.new("Text"|"Square"|"Line")  Vector2/Vector3/Color3
```

Módulos do executor (novos em 2.0):

```lua
-- filesystem (sandbox C:\hv\rbx-fs)
readfile writefile appendfile isfile isfolder makefolder delfile delfolder
listfiles loadfile dofile
-- crypt
crypt.base64encode/decode  crypt.sha256  crypt.md5  crypt.generatebytes(n)
-- http (WinHTTP)
request{Url=,Method=,Body=,Headers=} -> {Success,StatusCode,StatusMessage,Headers,Body,Error}
-- ambiente
getgenv getrenv getreg identifyexecutor() getexecutorname typeof checkcaller
islclosure iscclosure loadstring load warn
-- scheduler
task.spawn task.delay task.defer task.wait task.cancel
-- console
rconsoleprint/info/warn/err/clear consolecreate/show/hide/clear/destroy
-- input (SendInput direto)
keypress keyrelease keydown keyup iskeydown mouse1click mouse1press mouse1release
mouse2click mousemoveabs mousemoverel mousescroll
-- misc
setclipboard getclipboard messagebox hv_version queue_on_teleport setfpscap executor_status
-- debug (subset)
debug.getupvalue/getupvalues/setupvalue
```

`executor_status()` devolve o manifesto em runtime: estado (`full`/`partial`/`absent`),
motivo e lista de funções por módulo.

## O que NÃO existe (declarado, não escondido)

`hookfunction`, `newcclosure`, `getrawmetatable`, `setreadonly`, `hookmetamethod`,
`getconnections`, `firesignal`, `getreg` do cliente, `decompile`, `WebSocket`.
Todas exigem rodar **dentro** da VM do cliente. Scripts que dependem de hook não rodam —
esta é a fronteira do desenho externo, não um bug pendente (`docs/MODULES.md`).

## Build

Luau release/745 + MSVC + SDK + darklua 0.19.0 (pins e ordem em `docs/BUILD.md`):

```bat
build\build-luau.bat && build\build-host.bat && build\build-ui.bat
build\build-rbx.bat && build\build-rbxcc.bat
```


## UI e scripts externos (2.3)

- Painel e HUD seguem o padrão visual **NullSignal** (cores medidas no print de referência):
  fundo `#0b0d12`, cartões `#13171f`, CTA `#7488cf`, ok `#59ba8d`, Segoe UI + Consolas.
  Sem flicker: buffer duplo + invalidação só sob mudança (ver `docs/UI.md`).
- Aba SCRIPTS: listas LOCAL (`rbx-scripts`) e LIBRARY (`rbx-scripts\library`), RUN LOCAL,
  RUN LIB, RUN URL, REFRESH, FETCH (baixa por URL) e AUTOLOAD.
- `rbx-scriptsutoload\*.lua` roda **antes** de cada script do usuário (autoload estilo
  Wave; log `[auto] <arquivo> ok`).
- Tudo isso também por MCP: `hv_library {op: list|fetch|run|autoload|remove}`.

## Documentação

- `docs/GAPS.md` — auditoria do 1.0 (o que estava quebrado, com evidência)
- `docs/MODULES.md` — cobertura módulo por módulo e limites
- `docs/COMPILER.md` — darklua: regras, schema validado, integração
- `docs/BUILD.md` — dependências pinadas e variáveis
- `docs/OFFSETS.md` — offsets por build do client (fonte única em `include/rbx_offsets.h`)

## Limites honestos da 2.0

- Overlay/painel não têm teste headless (só compilação). O host e os módulos têm.
- `partial` significa exatamente o que a nota do módulo diz: leia antes de usar.
- `http` sem proxy/SOCKS; `debug` sem constantes/protos; `scripts` sem decompiler.
- Offsets continuam pinados por build do client: update do Roblox quebra até recalibrar.