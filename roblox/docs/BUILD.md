# Build — HV-2 2.0

Todos os builds saem da árvore do repositório. Nenhum caminho de máquina está fixo no
fonte: os bats leem variáveis de ambiente com defaults para a bancada `C:\hv`.

## Dependências (pinadas)

| Dependência | Pin | Por quê |
|---|---|---|
| Luau | `luau-lang/luau` commit `2a3d8937c19c8fd9f7b72b6ec9068c62760e6588` (release/745) | mesma família do client Roblox 0.745.x; `Luau::compile` + `luau_load` |
| darklua | `seaofvoices/darklua` v0.19.0 (`darklua-windows-x86_64.zip`) | `downlevel` / `bundle` / `minify` |
| MSVC | BuildTools 14.44 (v143) | `/std:c++17`, `/MT` |
| Windows SDK | 10.0.28000.1721 (`C:\hv\wdk\...`) | WinHTTP, BCrypt |
| `mo_vanguard.h` | árvore do driver HV-1 (`C:\hv\work-65e\src\products\mo_vanguard\inc`) | structs/IOCTLs do canal `\\.\NUL` |

Obter as duas dependências baixáveis:

```bat
git clone https://github.com/luau-lang/luau C:\hv\luau
git -C C:\hv\luau checkout 2a3d8937c19c8fd9f7b72b6ec9068c62760e6588
gh release download v0.19.0 -R seaofvoices/darklua -p darklua-windows-x86_64.zip -D C:\hv\darklua
```

## Variáveis

| Var | Default | Uso |
|---|---|---|
| `HV_ROOT` | `C:\hv` | raiz de saída dos binários |
| `LUAU_ROOT` | `%HV_ROOT%\luau` | fontes do Luau |
| `LUAU_OBJ` | `%HV_ROOT%\luau-obj` | objetos + `objs.rsp` |
| `OUT` | `%HV_ROOT%\<exe>` | caminho do binário |
| `RBXCC_DARKLUA` | busca local | caminho do `darklua.exe` |

## Ordem

```bat
build\build-luau.bat    :: 68 objetos da VM (uma vez por pin)
build\build-host.bat    :: mo-rbx-host.exe  (CLI + selftest)
build\build-ui.bat      :: mo-rbx-ui.exe    (overlay + painel)
build\build-rbx.bat     :: mo-rbx.exe       (CLI de memória)
build\build-rbxcc.bat   :: rbxcc.exe        (ponte darklua)
```

`build-host` e `build-ui` exigem `%LUAU_OBJ%\objs.rsp` (gerado por `build-luau`).

## Verificação

```bat
mo-rbx-host.exe --status
mo-rbx-host.exe --selftest tests\selftest.luau     :: 51 asserções, canal nulo
mo-rbx-host.exe --check arquivo.luau               :: SYNTAX-OK / SYNTAX-FAIL
rbxcc.exe bundle main.luau out.lua
```

Resultado medido nesta release: 51 pass / 0 fail em ~4,0 s; `--status` reporta
17 módulos / 99 nomes.

## Estrutura

```
roblox/
  include/   rbx_core.h  rbx_modules.h  rbx_offsets.h
  src/       rbx_core.cpp rbx_task.cpp rbx_modules.cpp rbx_compiler.cpp
             mod_fs.cpp mod_crypt.cpp mod_http.cpp mod_env.cpp mod_console.cpp
             mod_input.cpp mod_misc.cpp mod_debug.cpp
             mo-rbx-host.cpp mo-rbx-ui.cpp mo-rbx.c
  tool/rbxcc/  rbxcc.c  luau2lua.json5  bundle.json5
  tests/       selftest.luau
  build/       build-luau.bat build-host.bat build-ui.bat build-rbx.bat build-rbxcc.bat
  docs/        GAPS.md MODULES.md COMPILER.md BUILD.md OFFSETS.md
```

## Nota

`mo-rbx-ui.exe` é GUI: não há teste automatizado de overlay/painel. Ele compartilha o
mesmo `rbx_core` + módulos exercitados pelo selftest do host; a parte específica de UI
(overlay, painel, worker) é verificada por compilação e não por execução headless —
declarado no release notes.