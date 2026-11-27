# COMPAT-NOTES — regras de compatibilidade do motor (v2.5.0)

Notas vivas: cada linha aqui nasceu de uma medição no cliente vivo, não de suposição.

## 1. Um único scheduler, cooperativo

Scripts do usuário rodam como **thread do scheduler** (`task.spawn` interno), não por `pcall`
direto. Consequências obrigatórias:

- `wait` global **é** `task.wait` (cede). Um `wait` que dorme (`Sleep`) segura o lock Lua e
  **mata o tick da UI** — foi o que impedia os eventos de `RunService` de disparar.
- `task.wait(0)` também precisa ceder (mínimo ~1 ms), senão `while true do wait() end` vira
  busy loop e trava o worker.
- O loop da UI faz, na ordem: `__compatPump(dt)` → `rbx::task_step(now)` → `ontick(dt)`.
  Callback de evento entra no scheduler (`task.spawn`), nunca é chamado cru: se o script der
  `wait()` dentro do callback, ele cede normal em vez de estourar.

### Regra de aridade do `lua_resume`

`lua_resume(L, from, nargs)` espera a **função + nargs já empilhados**. Ao criar a thread para
`task.spawn(fn, a, b)` é obrigatório guardar `nargs` no slot: com `nargs=0` o argumento passa a
ser tratado como a função (`attempt to call a number value`). Depois da primeira retomada,
`nargs` passa a 1 (o tempo decorrido do yield).

## 2. `lua_newuserdata` empurra na pilha — leia os argumentos ANTES

Construtores (`Vector3.new`, `Vector2.new`, `Color3.new`, ...) devem ler todos os argumentos
para variáveis locais **antes** de `lua_newuserdata`. O userdata novo entra no topo da pilha;
com menos argumentos que o esperado, ele ocupa exatamente o índice do argumento faltante e a
leitura pega o próprio userdata:

```
Vector3.new(1)  ->  invalid argument #2 to 'v3_new' (number expected, got userdata)
```

`Color3.new` já fazia certo; `v3_new`/`v2_new`/`v3_mul` foram corrigidos em 2.5.0.

## 3. `game:GetService` é por **ClassName**, não por Name

`RunService` tem `Name == "Run Service"` (com espaço). O lookup por nome falha silenciosamente.
Ordem correta: filho por nome → filho por classe (normalizando espaço/`_`/caixa) → casos
especiais (`Workspace`).

## 4. Falhar com o nome

Capacidade ausente falha **nomeada**, no log e no erro (`Instance.new`, `game:GetObjects`,
`setfpscap`, `queue_on_teleport`, `set_thread_identity`). "missing method" sem causa custou
uma rodada inteira de investigação — não repetir.

## 5. Diagnóstico NÃO pode poluir o processo

Envolver globais (`_G.f = wrapper`) para rastrear chamadas **persiste** no processo do painel e
contamina as medições seguintes (18 scripts passaram a falhar com
`loadstring:1: attempt to call a nil value` por causa de um wrapper de trace esquecido).
Reinicie o painel antes de medir de novo. Prefira: `exec` de um probe isolado, ou
`HV2_SCHED_LOG=1` para depurar o scheduler.

## 6. Eventos de `RunService` são do painel (20 Hz)

`RenderStepped/Heartbeat/Stepped/...` vêm do tick do painel (50 ms), com `Connect/Once/Fire`,
não do frame do cliente. Medido: 9 disparos em 0,6 s. Para UI/animação leve serve; para
timing de precisão, não.

## 7. Sandbox de arquivos

`readfile`/`writefile`/`dofile` vivem em `C:\hv\rbx-fs` e **só aceitam caminho relativo**
(`corpus/x.lua`). Caminho absoluto devolve `nil` (sem erro) — armadilha para scripts de teste.
