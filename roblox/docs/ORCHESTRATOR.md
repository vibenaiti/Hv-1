# ORCHESTRATOR.md — Adaptive Pumping, Parent Cache Reconciler e Wave Orchestrator (hv-1 v1.10)

Complemento da Ponte do v1.9 (`BRIDGE.md`). Três arestas novas, todas medidas.

## 1. Adaptive Pumping — `hv1.bridge.pump_adaptive(ms)`

| entrada | classificação | alvo de Sleep |
|---|---|---|
| `activity_rate > 10/s` | ATIVO | 1 ms |
| `activity_rate <= 10/s` | INATIVO | 20 ms |

- `activity_rate` = chamadas de API da Ponte na janela deslizante de 1 s (`api_tick()` em cada entry point,
  inclusive leitura/escrita de propriedade pelo metamodelo). Não é "estado declarado pelo script": é uso real.
- A latência reportada é o **intervalo entre iterações consecutivas**, medido com **QPC**
  (`QueryPerformanceFrequency/Counter`). `GetTickCount64` tem passo de 15,6 ms e mediria zero.
- `timeBeginPeriod(1)` é pedido **apenas durante o pump**: sem ele o `Sleep(1)` do Windows dorme ~15,6 ms e
  o requisito de < 5 ms seria inalcançável. Com ele, o medido é ~2 ms (tick + jitter).

```
[log] PUMP_ADAPTIVE: latency=2.0ms (active) -> 20.4ms (inactive) | ticks=394 active=353 idle=40 transitions=1 rate=0.0/s target=1ms/20ms
ACE PUMP active_ms=1.98 idle_ms=20.33 ticks=394 active_ticks=353 idle_ticks=40 transitions=1
```

Cinco execuções: ativo **1,91 / 1,97 / 1,98 / 2,00 / 2,11 ms** (todos < 5 ms); inativo **19,05 – 20,33 ms**.

## 2. Parent Cache Reconciler

- Cache do pai: até **64** filhos (índices 1-based). `create`/`Parent=` marcam **sujo**; a lista é
  reconstruída na 1ª consulta (lazy load) e cai em varredura direta se passar do teto.
- Gancho de GC = `lua_newuserdatadtor` (finalizador de userdata — o Luau não tem callback de GC nem
  `collectgarbage`). `hv1.bridge.gc_collect([wave])` força a coleta com `lua_gc(L, LUA_GCCOLLECT)`.
- `hv1.bridge.reconcile()` reconstrói sujos, poda entradas mortas/coletadas e **conta** o `leak`.

```
ACE RECONCILER removed=50 active=50 leak=0 entries=0
[log] CACHE_RECONCILED: removed=50, active=50, leak=0 (cache_entries=0, rebuilt=0, collected_by_gc=0, proxies=150)
ACE WEAKREF proxies_coletados=150 proxies_vivos=0 leak=0
```

Limite declarado: `Destroy()` **não** marca o pai sujo de propósito — a entrada fica *stale* e é o
Reconciler que a remove contando `removed` (é o vazamento que a release fecha). A **leitura** nunca usa
entrada morta (`slotof()` devolve NULL), então correção e limpeza são independentes — e o Ace prova isso.

## 3. Wave Orchestrator + Message Bus

```lua
hv1.waves.run(nome, fonte)                 -- co-rotina propria, acordada pelo pump
hv1.waves.{tick, count, list, status, logs, pause, resume, stop, isolation}
hv1.msg.{subscribe, publish, stats}        -- bus compartilhado entre estados
wait(s)                                    -- yield de Lua dentro do wave
hv1.wave = { name = "<nome>" }             -- namespace do wave
```

- **Isolamento por estado**: cada wave tem `lua_State` próprio (globais, registry, pilha). Neste Luau não
  existe `setfenv`/`getfenv`/`_ENV`, então namespace por tabela não isolaria nada.
- **Isolamento medido**: `hv1.waves.isolation(chave)` pergunta a cada estado o valor de um global
  (`__probe_global`, registrado em cada estado de wave) e compara com o número de waves ativos; o veredito
  sai no log do C, não no script:

```
[log] ORCHESTRATOR: 3 waves active, namespace_isolation=ok (globais distintos=3, host=<<nil>>)
ACE ISO host=nil afk=afk speed=speed ui=ui
```

- **Message Bus**: assinaturas guardam `(lua_State* do DONO, ref)`. Entregar é `lua_pcall` no estado do
  dono. Payload cruza estado por **cópia de valor** (tabelas até profundidade 4); função/userdata/thread
  viram `nil` e contam em `dropped`.
- **Causa raiz medida**: o corpo do wave roda numa co-rotina; assinar dentro dele registrava o handler na
  thread suspensa e a entrega seguinte **travava** (`host->wave` parou na bancada). `owner_state()` resolve:
  registra e entrega no estado principal do wave.

```
ACE BUS published=14 delivered=14 dropped=0 speed_mult=128
```

## 4. Memória (1000 ciclos)

```
ACE MEM criados=1100 reciclados=1000 slots_used=50 high_water=100 working_set_kb=7076 delta_kb=128
```

Lista livre de slots (`recycled`), `slots_used` estável, `high_water` sem subir, working set delta de
**128 KB** (limite do gate: 8 MB).

## 5. Onde isto é provado

```
bash roblox/tool/verify-master.sh      -> 25 pass / 0 fail (27 com build)
roblox/tool/baits/test_wave_master.luau -> 32 pass / 0 fail
bash scripts/run_tests.sh              -> 566 pass / 0 fail (11 suites)
```
