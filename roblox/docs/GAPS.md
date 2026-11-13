# Auditoria de lacunas — M/O 1.0 → HV-2 2.0 (Parte 0)

Data: 2026-11-13. Base: `vibenaiti/Hv-1` (HEAD `aca9b51`, merge da PR #4 "Roblox M/O 1.0")
e a árvore de bancada `C:\hv\work-65e\src\tools\tests`.

Cada linha abaixo foi medida, não estimada. Onde houve erro de compilação ou divergência
de arquivo, o número/erro exato está citado. Este documento é a entrada para a Parte 1
(integração dos módulos) e para o release `v2.0`.

## 1. O que o repositório entregava × o que rodava na bancada

| Artefato | No git (v1.0) | Na bancada | Divergência |
|---|---|---|---|
| `mo-rbx-ui` | `src/mo-rbx-ui.c` — 978 linhas, Lua 5.4 (`luaL_newstate`) | `mo-rbx-ui.cpp` — 1528 linhas, VM Luau (`luau_load`) | arquivos diferentes: `diff` = `1,1401c1,978` |
| `mo-rbx-host` | `src/mo-rbx-host.c` — 264 linhas, Lua 5.4 | inexistente como Luau | host só existia no runtime antigo |
| `mo-rbx` (CLI) | `src/mo-rbx.c` — 416 linhas | `mo-rbx.c` — 1781 linhas | `diff` = `1,1781c1,416` |
| build | bats apontando para `C:\hv\work-65e\...` | idem | repo não compila a partir do próprio repo |

Consequência medida: compilar a árvore do repo com os bats do repo falha —
`cl : Command line error D8003 : missing source filename` (build-rbx.bat sem `%1`) e
`fatal error C1083: Cannot open include file: 'stdint.h'` (paths do SDK sem aspas).
O que existe publicado como 1.0 **não** é o binário que rodava.

## 2. Defeitos de código confirmados

1. **`rname` usada antes da declaração** (`mo-rbx.c` linha 123, definida na 132):
   reproduzido como `warning C4013: 'rname' undefined; assuming extern returning int`.
   Em C isso é declaração implícita — retorno `int` assumido; corrigido com forward
   declaration nesta versão.
2. **`http_request` da 1.0 mentia o status**: corpo fixo com
   `StatusCode = 200` e `Success = true` mesmo quando `InternetOpenUrlA` falhava
   (`mo-rbx-ui.c` linhas 109-112). Qualquer script que checasse `Success` passava.
3. **Input por subprocesso**: cada tecla chamava
   `system("C:\\hv\\mo-input.exe key %s")` — um `CreateProcess` por tecla, sem retorno
   verificado do `SendInput`.
4. **Corrida na VM**: o worker de execução pegava `g_luaLock`, mas o `ontick` chamado no
   loop principal da UI rodava **fora** do lock — dois acessos concorrentes ao mesmo
   `lua_State`.
5. **Offsets duplicados**: 36 `#define OFF_*` repetidos em UI, CLI e host, sem fonte única.
   Um update de build do cliente exigia editar 3 arquivos.
6. **Zero testes automatizados**: nenhuma asserção no repo; a "validação" era manual no jogo.

## 3. Lacunas de superfície (comparado ao Wave / UNC)

Referência de mercado: Wave divulga 184 funções em 15 categorias e 100% no sUNC
(`getwave.gg/documentation`, `roscripts.io/executors/wave`). A 1.0 registrava 22 globais
+ `game`/`workspace`/`Drawing`/`Vector2/3`/`Color3`/`Instance`.

Faltavam por completo: `crypt` (base64/hash), `task.*` (spawn/delay/defer/wait),
console (`rconsole*`), `listfiles/delfile/makefolder/isfolder`, `request`,
`typeof`, `identifyexecutor`, `loadfile/dofile`, `debug.getupvalues`,
manifesto de cobertura — e o **compilador** (bundle de `require("./x")`, downlevel).

Ausências estruturais (não são "faltou tempo", são consequência do desenho):
`hookfunction`, `newcclosure`, `getrawmetatable`, `hookmetamethod`, `getconnections`,
`firesignal`. Todas exigem executar **dentro** da VM do cliente. O M/O é externo por
construção (leitura física + CR3-walk, zero injeção); declará-las como
"absent" no manifesto é a única resposta honesta.

## 4. O que a Parte 1 tinha de resolver

1. Trazer a árvore real (Luau) para o repo e fazer o build sair do próprio repo.
2. Fonte única de offsets + core sem dependência de UI.
3. Registro de módulos com estado (`full`/`partial`/`absent`) e motivo — auditável.
4. Implementar os módulos que o desenho permite (fs, crypt, http, env, task, console,
   input, misc, debug) e acoplar o compilador (darklua) ao produto.
5. Corrigir os defeitos 1-6 acima.
6. Suite offline executável sem Roblox, com número de aprovações.

Resultado: ver `docs/MODULES.md` (cobertura), `docs/COMPILER.md` (darklua),
`README.md` (produto) e `release-notes-v2.0.md` (números da release).