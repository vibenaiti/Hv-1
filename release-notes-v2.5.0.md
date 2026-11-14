# HV-2 2.5.0 — scheduler cooperativo, eventos de RunService, corpus medido

Foco desta versão: **operatividade e compatibilidade** (visual fica para a parte de UI do
projeto). Tudo abaixo foi medido no cliente vivo (0.747), painel reiniciado por build.

## Correções com número

| # | defeito | antes (medido) | depois (medido) |
|---|---|---|---|
| 1 | `task.spawn(fn, arg)` | `[task] erro: attempt to call a number value` — o `lua_resume` recebia `nargs=0` e tratava o argumento como a função | `task.spawn(function(a,b) ... end, 5, 'x')` → `DOIS ARGS 5 x` |
| 2 | `wait` global | `Sleep()` sob o lock Lua: bloqueava o tick da UI (nenhum evento disparava) | `wait` = `task.wait` (cede); script roda como thread do scheduler → `[exec] ok (scheduler)` |
| 3 | `task.wait(0)` | retornava sem ceder → `while true do wait() end` travava o worker | sempre cede (mínimo 1 ms) |
| 4 | `RunService` | `GetService("RunService")` = nil (Name real é `"Run Service"`) | proxy com `RenderStepped/PreRender/Stepped/Heartbeat/PreSimulation/PostSimulation`: **9 disparos em 0,6 s** (ritmo do painel, 20 Hz — não é o 60 Hz do cliente) |
| 5 | `Vector3.new()` / `Vector3.new(x)` / `Vector2.new(x)` | `invalid argument #N to 'v3_new' (number expected, got userdata)` — o userdata era alocado **antes** de ler os argumentos e caía no índice do argumento faltante | `Vector3.new(1)` → `1.000000, 0.000000, 0.000000`; 3 args ok |
| 6 | erro de thread do scheduler | invisível (log do core ia só para stderr) | `rbx::set_log` → log do painel; **foi assim que o bug 1 apareceu** |
| 7 | `newproxy()` | Luau devolve userdata sem erro (compatível) — verificado, sem mudança necessária | — |

Não-mudança registrada de propósito: `task.wait` ceder não quebra a suíte — `mo-rbx-host.exe
--selftest` → **64 pass / 0 fail**.

## Corpus: 11/19 carregaram (ver `tool/corpus/`)

19 scripts públicos do repo `RayVoid_Scripts`, rodados no executor vivo com harness
não-bloqueante (corrotina + 12 resumes):

```
RUNS           11    INSTANCE     4    MISSING    2    OTHER    1    TIMEOUT/LOOP  1
```

Transparência: **o corpus não se moveu** nesta versão — os 19 scripts morrem antes de tocar os
caminhos corrigidos. As correções 1–5 foram validadas por prova direta (`task.spawn` com args,
`Vector3.new(1)`, contador de `RenderStepped`), não pelo corpus. O corpus serve para
priorizar: os 4 `INSTANCE` são a mesma família e morrem todos na linha 756, chamando
`game:GetObjects("rbxassetid://10804731440")` (modelo *Rayfield Interface Suite*) para montar a
GUI — precisa criar instância no heap do cliente.

## Infra nova

- `tool/corpus/corpus_run.py` — runner do corpus (classifica o primeiro bloqueio).
- `tool/corpus/README.md` — método, vereditos, resultado de referência.
- `tool/corpus/arity_probe.lua` — varredura de aridade das funções globais.

## Limites conhecidos (o que ainda não roda)

1. `Instance.new` / `game:GetObjects` — falham **com nome** no log e no erro; a família que
   constrói GUI por código/hub não roda out-of-process.
2. `grow-a-chicken-fighter` — `attempt to index nil with 'WaitForChild'` (objeto que devolvemos
   nil onde o cliente devolve instância).
3. `storage-hunters-open-world` — erro de aridade **sem nome** dentro da chunk interna;
   rastreado até as chamadas de builtin (`tostring/type/pcall/...`) mas ainda não identificado.
4. `VirtualUser` continua ausente da árvore (log explícito quando pedido).
5. Eventos de `RunService` rodam no ritmo do painel (20 Hz), não no frame do cliente.

## Binários

`mo-rbx-ui.exe` sha256 `ec8e3b11…` · `mo-rbx-host.exe` sha256 `47454aa3…` (prefixos).
