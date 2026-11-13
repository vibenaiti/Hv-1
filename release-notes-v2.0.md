# v2.0 — HV-2 / M/O 2.0: executor modular + compilador Luau acoplado

Geração 2.0 do módulo M/O (Roblox) sobre o HV-1. Substitui o binário monolítico do 1.0 por
core + módulos com manifesto auditável, e acopla o darklua como compilador do produto.

## Validado (bancada C:\hv, Windows 10 19045.7184, MSVC 14.44, SDK 10.0.28000)

- `mo-rbx-host.exe --selftest tests\selftest.luau` → **51 pass / 0 fail em 4014 ms**
  (canal nulo: nenhum Roblox, nenhum HV). Cobre filesystem, crypt, http, env, task,
  console, misc, debug, loadstring, scheduler e a política fail-closed do canal.
- `mo-rbx-host.exe --status` → **17 módulos, 99 nomes**; 68 funções registradas pelo core,
  3 entradas de ferramenta (compiler), 17 nomes da camada de jogo, 11 declarados `absent`.
- Vetores criptográficos verificados no selftest: base64 RFC 4648 (`Man`→`TWFu`, `Ma`→`TWE=`,
  `M`→`TQ==`), `sha256("abc")` = `ba7816bf...f20015ad`, `md5("abc")` = `900150983cd24fb0d6963f7d28e17f72`.
- Compilador: `rbxcc downlevel` converte caso com `--!strict`, `+=`, `//`, string interpolada,
  `continue`, `if-expr`, `0b1010` → 453 bytes, `--check` = SYNTAX-OK, zero resíduo de sintaxe
  Luau (`grep` = 0 linhas). `rbxcc bundle` de projeto com `require("./mod")` → 410 bytes,
  executado no host imprimindo `mul=42`.
- Testes negativos: `rbxcc` sem args rc=2; entrada inexistente rc=4; `--check` com sintaxe
  inválida rc=1 com linha/coluna; `mo-rbx.exe` sem canal rc=1 (`attach falhou`).
- Corrida corrigida: `ontick`, `task_step` e `__compatPump` agora rodam sob o mesmo
  `g_luaLock` do worker (no 1.0 o `ontick` rodava fora do lock).

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx.exe | 232448 | `33307C2D164BCA1AF40DC8D450386F660C53A58E5ACC66AE23908034724FF5EC` |
| mo-rbx-host.exe | 1412096 | `EE8B7A3BF80D4534CDAAE6DFEA7AF2CA1A18E3C13BE8D2A4155C63E7ADF52E3C` |
| mo-rbx-ui.exe | 1443840 | `6EEA8099686289340DCB9BE23ED969851BE5F35085BDAF5732833D1CD3BCB78B` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

## Mudanças

- Árvore real (Luau, VM release/745) entra no repo: o 1.0 publicado era Lua 5.4 e divergia
  da bancada (`mo-rbx-ui.c` 978 linhas × `mo-rbx-ui.cpp` 1528 linhas).
- Core único (`rbx_core`) com canal HV/nulo, primitivas fail-closed, log e scheduler.
- 9 módulos novos de core: filesystem sandboxado, crypt (BCrypt), http (WinHTTP), env,
  task, console, input (SendInput direto — sem `CreateProcess` por tecla), misc, debug.
- Manifesto de módulos com estado `full`/`partial`/`absent` + motivo; `executor_status()`
  expõe o mesmo em runtime.
- `rbxcc.exe` (ponte darklua 0.19.0) + `luau2lua.json5` + `bundle.json5`; painel empacota
  `require("./x")` antes de executar.
- `http_request` deixou de mentir status: 1.0 devolvia `StatusCode=200`/`Success=true`
  mesmo em falha; 2.0 usa WinHTTP e devolve código real, headers e `Error`.
- Offsets em fonte única (`include/rbx_offsets.h`); `rname` declarada antes do uso
  (era `C4013`); bats sem caminho de máquina fixo no fonte.

## Known issues

- `mo-rbx-ui.exe` (GUI/overlay) tem verificação por compilação, **não** por execução
  headless: overlay, painel e hotkeys não foram exercitados nesta release.
- Nenhum teste com Roblox real nesta release: leitura/escrita de jogo (`instances`,
  `scripts`, `drawing`) não foi revalidada in-game com o client atual.
- `partial` e `absent` conforme `docs/MODULES.md`: sem `hookfunction`/`getrawmetatable`/
  `getconnections`/`decompile`/WebSocket por exigirem execução in-process.
- `http` sem proxy/SOCKS; `debug` sem `getconstants`/`getprotos`; `drawing` só
  Text/Square/Line (Image/Circle/Quad/Triangle em 2.1).
- darklua não é embutido no executável: `rbxcc` depende do binário externo pinado.

## Commits incluídos

Ver diff completo de `feature/roblox-mo-2.0` contra `main` (`aca9b51`).

## Documentação

`roblox/docs/GAPS.md` (auditoria do 1.0), `docs/MODULES.md` (cobertura),
`docs/COMPILER.md`, `docs/BUILD.md`, `docs/OFFSETS.md`, `roblox/README.md`.