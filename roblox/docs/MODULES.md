# Módulos HV-2 2.0 — cobertura declarada

Fonte de verdade: `src/rbx_modules.cpp` (manifesto). A tabela abaixo é gerada a partir
de `mo-rbx-host.exe --status`, não escrita à mão.

```
HV-2 2.8.0 — 18 modulos, 168 funcoes
```

A tabela abaixo é gerada de `mo-rbx-host.exe --status` (fonte: `src/rbx_modules.cpp`).
A contagem de `--status` soma os nomes do core + a camada de jogo da UI + os `absent`.
A versão 2.6.0 fechou a lacuna entre o runtime e o manifesto (`loadstring`, `load`,
`writeclipboard`, `write_clipboard` já existiam mas não eram declarados) e adicionou a
superfície do Wave que é implementável fora de processo (120 → 140 nomes).

## Estados

- `full` — implementado e exercitado no selftest offline (81 asserções, 0 falhas).
- `partial` — funciona com limite conhecido, declarado na coluna "limite".
- `absent` — impossível neste desenho (fora de processo). Não é stub silencioso: o nome
  existe no manifesto e a ausência é reportada por `executor_status()`.

| Módulo | Estado | Funcs | Limite / motivo |
|---|---|---:|---|
| filesystem | full | 11 | sandbox em `C:\hv\rbx-fs`, 8 MiB/arquivo, `..`/drive/UNC recusados |
| crypt | full | 12 | base64 próprio (vetor RFC 4648 no selftest) + sha256/md5 via BCrypt; sem HMAC; `base64.encode/decode` e `crypt.base64.*` |
| http | full | 7 | WinHTTP, corpo ≤ 8 MiB, sem proxy/SOCKS configurável; `request` + `http.Request/Get` |
| environment | partial | 12 | `getreg` devolve a VM do executor, não o registro do cliente; `loadstring/load/executescript` completos |
| task | full | 5 | cooperativo, passo no loop do host/UI (50 ms) |
| console | full | 17 | saída no log do executor; não abre console Win32; aliases `rconsole*` do Wave |
| input | full | 15 | `SendInput` direto (sem `CreateProcess`); exige jogo em foco; `mouse2press/release` |
| misc | partial | 15 | `queue_on_teleport`/`setfpscap` devolvem `false` com motivo; `isrbxactive`/`iswindowactive` com janela real |
| debug | partial | 3 | só upvalues da VM do executor; sem `getconstants`/`getprotos` |
| compiler | full | 3 | `rbxcc downlevel/bundle/minify` (darklua 0.19.0 pinado) |
| instances | partial | 11 | leitura/escrita por offset; `Instance.new` não existe |
| drawing | partial | 4 | overlay GDI: Text/Square/Line; Image/Circle/Quad/Triangle em 2.1 |
| scripts | partial | 2 | `getscripts`/`getscriptbytecode` por walk; sem `decompile` |
| closure | absent | 4 | `hookfunction`/`newcclosure` exigem VM no processo alvo |
| metatable | absent | 3 | `getrawmetatable`/`setreadonly` exigem TValue in-process |
| connections | absent | 3 | `getconnections`/`firesignal` exigem o heap de sinais |
| websocket | absent | 1 | não implementado; `request` cobre o caso comum |

Não existe `unc_capabilities` fictício: `executor_status()` devolve este mesmo manifesto
em runtime, com `state`, `note` e a lista de funções por módulo.

## Contraste com Wave (referência de mercado)

Wave **declara** 184 funções / 15 categorias e 100% sUNC nos sites de mercado. Medição da
instalação local (`docs/WAVE-SURFACE.md`): o `lsp.d.luau` embutido lista **221 identificadores
= 203 funções + 18 classes**. Uso o número medido, não o do site. Comparação honesta:

- Categorias que o desenho externo permite (fs, http, crypt, console, input, task,
  drawing, misc, env): cobertas aqui em 2.0, com os limites da tabela.
- Categorias que exigem in-process (closures, metatable, connections, GC/registry,
  decompiler sobre o VM do cliente): declaradas `absent`. Implementá-las exige injeção —
  o que rompe a Lei 1 do M/O ("zero injeção, zero módulo no processo alvo").
- Consequência prática: **script comercial ofuscado com `hookfunction`/`getrawmetatable`
  não roda** (ex.: libs de GUI que dependem de hook). Scripts que usam fs/http/crypt/
  drawing/input funcionam.

## Notas técnicas de implementação

- Uma única VM: UI, CLI e selftest usam `rbx_core` + os mesmos módulos.
- Todos os quocientes de leitura passam por `rbx::mem_read` (fail-closed). Canal nulo
  (selftest) faz toda leitura de jogo falhar — nenhum valor falso é inventado.
- `debug.getupvalues` só vê upvalues reais: com `optimizationLevel=1` o Luau dobra
  constantes e `local c = 1; local f = function() return c end` tem `nups = 0` (testado).
- `getgenv()` devolve `_G`; `getrenv()` idem (não há ambiente do cliente a expor).
- `player/userdata` expõe `__type` para `typeof()` devolver `Instance`.