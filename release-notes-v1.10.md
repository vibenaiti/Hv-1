# HV-1 v1.10 — "The Wave Master" (Adaptive Pumping, Parent Cache Reconciler, Wave Orchestrator)

Data: 2026-11-18
Base: v1.9 (Ponte In-Process). **Sem regressão:** as dez suítes anteriores seguem verdes;
gate novo `verify-master.sh` **25 pass / 0 fail / 0 skip** (27 quando o gate faz o próprio build) e o
comando canônico `bash scripts/run_tests.sh` fecha **566 pass / 0 fail**.

**Nota de numeração (mesma situação da v1.8):** o pedido chegou rotulado "v2.0: The Wave Master". A
v2.0 do repositório **já existe** (`release-notes-v2.0.md` é a linha "M/O 2.0" anterior) e o
`version.json` resolve o arquivo de notas pelo número — usar "2.0" faria o `verify-all` conferir hashes
no release errado. Esta entrega é a **v1.10** da série corrente, com o nome de produto do pedido.

## Premissas medidas antes de implementar

```
"o pump atual usa Sleep(20ms)"
    -> VERDADE no pump simples (`hv1.bridge.pump()`), que espera por EVENTO numa janela de 20 ms.
       O v2.0 acrescenta `hv1.bridge.pump_adaptive(ms)`: o alvo do Sleep vem da ATIVIDADE.

"o re-parenteio de instancias vivas nao atualiza o cache de filhos do engine, causando memory leak"
    -> A segunda metade estava ERRADA para o v1.9: nao existia cache de filhos (toda consulta varria
       os 256 slots), logo nao havia vazamento — havia CUSTO (O(n) por consulta). O v1.10 cria o cache
       (marca de sujo + carga sob demanda) e o reconciler que o poda; o "leak" vira numero MEDIDO
       (entradas invalidas remanescentes), nao afirmacao.

"hookar o GC do Luau"
    -> Nao existe callback de GC no Luau. O gancho REAL e' o finalizador de userdata
       (`lua_newuserdatadtor`). E `collectgarbage` nao existe neste build: a coleta so' pode ser pedida
       por `lua_gc(L, LUA_GCCOLLECT)`, exposta como `hv1.bridge.gc_collect()`.

"A suite deve permanecer 539 checks pass"
    -> Correto: 539 era o numero medido no v1.9. Com o gate novo (27 com build) o canonico fecha 566.
```

## 1. Adaptive Pumping (`hv1.bridge.pump_adaptive(ms)`)

Latência = intervalo **entre iterações consecutivas** do pump, medido com QPC (GetTickCount64 tem passo
de 15,6 ms e mediria zero em tudo que este pump mede). Atividade = chamadas de API da Ponte por segundo
em janela deslizante de 1 s:

```
taxa > 10/s  -> ATIVO   -> alvo de 1 ms
taxa <= 10/s -> INATIVO -> alvo de 20 ms (economia)
```

Medido nesta rodada (Ace v1.10):

```
[log] PUMP_ADAPTIVE: latency=2.0ms (active) -> 20.4ms (inactive) | ticks=394 active=353 idle=40 transitions=1 rate=0.0/s target=1ms/20ms
ACE PUMP active_ms=1.98 idle_ms=20.33 ticks=394 active_ticks=353 idle_ticks=40 transitions=1
```

Requisito de < 5 ms no modo ativo: **cumprido (1,91–2,11 ms em cinco execuções)**.

**Ponto fraco medido e declarado:** `Sleep(1)` no Windows **não** dorme 1 ms (timer padrão ~15,6 ms).
Para o número existir, o modo ativo pede `timeBeginPeriod(1)` enquanto roda (winmm, linkado no build);
sem isso o modo ativo mediria ~15 ms e o requisito seria impossível. O custo é real (energia/CPU), por
isso só durante o pump, e o modo inativo volta ao timer normal.

## 2. Parent Cache Reconciler

- **Cache no pai**: cada slot guarda até 64 filhos (índices 1-based). `create`/`Parent=` só marcam o pai
  como **sujo**; a lista é reconstruída na primeira consulta (lazy) e cai em varredura direta se passar
  do teto (correção > cache).
- **Gancho de GC**: o proxy é alocado com `lua_newuserdatadtor`; o finalizador roda quando o coletor
  recolhe o userdata e derruba a contagem de proxies do slot. `hv1.bridge.gc_collect([wave])` força a
  coleta (`lua_gc`) para que o caminho seja **medido** num teste.
- **`hv1.bridge.reconcile()`**: 1) reconstrói os pais sujos; 2) poda entradas cujo alvo foi liberado
  (`Destroy`) ou cujo proxy foi coletado; 3) conta o que sobrou de inválido = `leak`.

Cenário do briefing, medido:

```
ACE RECONCILER removed=50 active=50 leak=0 entries=0
[log] CACHE_RECONCILED: removed=50, active=50, leak=0 (cache_entries=0, rebuilt=0, collected_by_gc=0, proxies=150)
ACE WEAKREF proxies_coletados=150 proxies_vivos=0 leak=0
```

A leitura **não depende** do reconcile: `FindFirstChild`/`GetChildren` ignoram entradas cujo slot já foi
liberado (`slotof()` devolve NULL) — o reconcile é limpeza de referência, não correção de leitura, e o
Ace assere exatamente isso (`reconciler.leitura_nao_usa_entrada_morta`).

## 3. Wave Orchestrator + Message Bus

**Por que `lua_State` por wave:** neste Luau (standalone release/745) **não existe** `setfenv`/`getfenv`
nem `_ENV`. Namespace por tabela não isola nada — um wave enxergaria os globais do outro e do host. O
único isolamento real disponível é de **estado**: globais, registry e pilha próprios por wave.

- `hv1.waves.run(nome, fonte)` — cada wave roda em co-rotina própria, acordada pelo pump.
- `wait(s)` dentro do wave é **yield de Lua** (não de C): esperar não bloqueia o pump nem os outros waves.
- `hv1.waves.{tick, count, list, status, logs, pause, resume, stop, isolation}`.
- `hv1.msg.{subscribe, publish, stats}` — bus compartilhado; o payload cruza estado por **cópia de
  valor** (tabelas até profundidade 4). Função/userdata/thread não cruza (vira nil, contado em `dropped`).

Medido:

```
[log] ORCHESTRATOR: 3 waves active, namespace_isolation=ok (globais distintos=3, host=<<nil>>)
ACE ISO host=nil afk=afk speed=speed ui=ui
ACE BUS published=14 delivered=14 dropped=0 speed_mult=128
```

O veredito de isolamento é **medido no C**: o orquestrador pergunta a cada estado o valor do mesmo global
(`__probe_global`) e compara com o número de waves ativos.

**Correção de causa raiz (custou uma bancada):** o corpo do wave roda numa **co-rotina** (thread do mesmo
estado). Assinar em `hv1.msg` registrava o handler NESSA thread — e entregar depois seria chamar um thread
suspenso no meio de um yield: travou (medido: `host->wave` parou). Conserto: `owner_state()` registra e
entrega no estado PRINCIPAL do wave.

## 4. Memória (estabilidade com 1000 ciclos)

```
ACE MEM criados=1100 reciclados=1000 slots_used=50 high_water=100 working_set_kb=7076 delta_kb=128
```

- Lista livre de slots: 1000 criações/destruições **reciclaram** os mesmos slots (`reciclados=1000`).
- `slots_used` 50 → 50 e `high_water` 100 → 100 (não subiu).
- Working set delta **128 KB** em 1000 ciclos (limite do gate: 8 MB).

## 5. Orchestrator API (Luau)

```lua
-- 3 waves simultaneos, cada um em estado proprio
hv1.waves.run("afk",   'TAG="afk"  for i=1,60 do hv1.msg.publish("inactive",{wave="afk"}); wait(0.005) end')
hv1.waves.run("speed", 'TAG="speed" hv1.msg.subscribe("inactive", function(m) hv1.wave.mult=(hv1.wave.mult or 1)*2 end)
                       for i=1,60 do wait(0.005) end')
hv1.waves.run("ui",    'TAG="ui"   local sg = hv1.bridge.create_instance("ScreenGui"); wait(0.01)')

-- o pump adaptativo move os waves enquanto mede a latencia
local p = hv1.bridge.pump_adaptive(1500)          -- active_ms < 5, idle_ms ~ 20

-- laudo do isolamento e do bus
local iso = hv1.waves.isolation("TAG")            -- iso.waves = {afk="afk", speed="speed", ui="ui"}
hv1.msg.publish("speed", { multiplier = 2 })      -- bus: host -> wave
local m = hv1.msg.stats()                         -- subscriptions / published / delivered / dropped
```

## 6. Artefatos

| caminho | papel |
|---|---|
| `roblox/src/rbx_waves.cpp` (+`include/rbx_waves.h`) | orquestrador + message bus (novo) |
| `roblox/src/rbx_bridge.cpp` | adaptive pump, reconciler, cache de filhos, lista livre, memória |
| `roblox/tool/baits/test_wave_master.luau` | Ace v1.10 (32 checagens) |
| `roblox/tool/verify-master.sh` | gate (25 sem build / 27 com build) |
| `roblox/docs/ORCHESTRATOR.md` | desenho + números + limites |
| `roblox/build/build-{host,ui}.bat` | passam a compilar `rbx_waves.cpp` e linkar `winmm.lib` |

Regressões cobertas pelo gate: `selftest 89/0`, manifesto do adapter, `Instance.new` ainda levanta por
padrão (contrato do v1.8) e o gate do v1.9 (`verify-bridge`) segue verde — inclusive o Ace v1.9.

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  d6537524902b6d50def3d049a87b1366ebddd7ea1afb3f75da10fd41f93c7371
mo-rbx-ui.exe    d1449327ff21c936a8002df2f53717dd2fa5294114bc52b879eb827f2a3182f1
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
```

## Pontos fracos auto-declarados

1. **Timer de 1 ms**: o modo ativo exige `timeBeginPeriod(1)` (custo de energia real). O alvo de 1 ms é
   ALVO: o medido é ~2 ms (custo do próprio tick + jitter).
2. **`bridge.on` (Event Bus do v1.9) não recebeu o conserto de estado-dono** do bus do v1.10: handler
   registrado de dentro de um wave seria entregue no thread suspenso. O bus novo resolve; a API antiga
   não foi portada — limite declarado.
3. **Payload do bus é cópia por valor**: função/userdata/thread não atravessam estado; tabelas com
   metatable perdem o metamodelo.
4. **Ordem de acordar é por índice de slot**, não por prazo: `wait(0.001)` e `wait(0.05)` andam no mesmo
   passo do pump. Não é um scheduler com fila de prioridade.
5. **`active=50` do cenário é literal** porque a fase do Reconciler roda primeiro, com o heap vazio;
   qualquer objeto criado antes mudaria o número. O gate conta em cima do número medido.
6. **`gc_collect` é API de diagnóstico** (não existe `collectgarbage` neste Luau): num script de usuário é
   um ponto de parada do coletor, não algo a chamar em laço.
