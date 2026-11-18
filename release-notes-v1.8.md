# HV-1 v1.8 — "Wave Adapter Universal" (Pre-Processor, Interceptor, Partial Mode)

Data: 2026-11-17
Base: v1.7 (marketplace/analytics/editor). **Sem regressão:** as oito suítes anteriores seguem verdes;
gate novo `verify-compat.sh` **23 pass / 0 fail / 0 skip**.

Nota de numeração: este pedido veio rotulado "v1.7", mas a v1.7 já foi entregue (marketplace global,
analytics na URL, editor com clique). Esta release é a **v1.8**.

## Premissas medidas antes de implementar (o que já existia e o que faltava)

```
loadstring("...")       -> existe e executa   (mapear é ROTEAR, não consertar undefined function)
require("path/to/x")    -> RECUSADO: "esquema nao suportado"   <- o furo real de compatibilidade
game:GetService("X")    -> funciona (sem cache)
```
Isso definiu o desenho: o pre-processador existe para `require` de caminho, normaliza `loadstring` e
`GetService`, e nada disso é apresentado como "correção de undefined function" — seria propaganda.

## 1. Script Pre-Processor (AST)
`roblox/src/rbx_adapter.cpp`: o **Parser do Luau** localiza as chamadas e o rewriter troca só o trecho da
expressão chamada (splice por offset) — não é pretty-printer, e por construction **não casa** a palavra
em comentário ou literal (verificado: `NEG apis=0`).

| origem | destino | medido |
|---|---|---|
| `loadstring(X)` | `hv1.load(X)` (devolve *chunk*) | 1 mapeada |
| `require(X)` | `hv1.modules.resolve(X)` | 1 mapeada |
| `game:GetService(X)` | `hv1.services_at(X)` (cache) | 1 mapeada |

```
ANALYZE apis=3 ls=1 req=1 gs=1 cframe=true gui=false
EXT helper=helper chunk=42                     <- script externo roda sem undefined function
ADAPTER_OK: 3 APIs mapped, 1 module resolved
```
**Desvio declarado:** o briefing pede `loadstring -> hv1.run`. Mapear para `hv1.run` quebra a semântica
(`loadstring(x)()` passaria a chamar uma TABELA — medido: "attempt to call a table value"), então o alvo é
`hv1.load`, que devolve o chunk; `hv1.run` é a porta do adapter (adapta + injeta + executa e devolve o
relatório).

## 2. Runtime Interceptor (injeção por necessidade)
O interceptor decide pelo CONTEÚDO do script (`.CFrame`, `Instance.new`/`ScreenGui`) e injeta só o que
faz sentido:

```
INTERCEPTOR: CFrame Lock injected, (telemetry off)      <- script A escreve CFrame, não cria UI
INTERCEPTOR: (cframe lock off) injected, Telemetry HUD active   <- script B cria ScreenGui
script neutro (1+1)  -> lock=false tel=false by=analysis        <- nada injetado por padrão
```
O HUD, quando o heap de instâncias não existe (menu), fica **ativo em modo console** com `mode="console"`
declarado — em vez de se dizer inativo. O CFrame Lock conecta no `RunService.Heartbeat` quando há
RunService/character; no menu não há, e isso está publicado (não medido in-game).

## 3. Partial Execution Mode (flags)
`hv1.run(script, {cframe_lock=false, telemetry=true})` — flag explícita vence a detecção:
```
PARTIAL_MODE: CFrame Lock disabled, Telemetry active
P lock=false tel=false by=flags ok=true
Q tel=true lock=true
```

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.8 `verify-compat.sh` | **23 pass / 0 fail / 0 skip** |
| APIs mapeadas | 3 (loadstring=1, require=1, GetService=1) |
| Módulo resolvido pelo `require` mapeado | 1 (arquivo real no sandbox do fs) |
| Script externo | roda sem `undefined function` (`ok=true`, helper/chunk impressos) |
| Negativo | API em comentário/literal = 0 mapeada; sintaxe quebrada = fail-closed |
| Interceptor | CFrame Lock por detecção; HUD por detecção; neutro = nada |
| Partial mode | flags ligam/desligam; `decided_by=flags` |
| Ace v1.8 (`test_wave_external.luau`) | 25 PASS / 0 FAIL (blob 5068 B) |

## Bugs próprios encontrados pela medição (no mesmo turno)

1. **`if` sem `else` derrubava o analisador**: `s->elsebody->as<...>()` com `elsebody == NULL` →
   segfault (exit 3221225477). Guardado; era o crash do Ace antes de qualquer saída.
2. **`hv1.modules` não existia** antes de `function hv1.modules.resolve(...)` → "attempt to index nil";
   o prelúdio agora garante a tabela.
3. **`loadstring -> hv1.run`** quebrava semântica (tabela chamada como função) → `hv1.load`.
4. **Log de erro falso no HUD**: `Instance.new` existe mas levanta no menu; o prelúdio passa a tratar
   "feature ativa, modo console" em vez de marcar inativo.
5. **`marketplace` no `modules.resolve`** poluía caminhos de arquivo com `MARKET_FETCH_FAIL`; o hub só
   é tentado para nome simples (sem `/`).

## Limites declarados

1. **Reescrita por splice, não por pretty-print**: cobre chamadas (o que o briefing pede); não
   transforma outras formas (ex.: atribuir `local f = loadstring` e chamar `f()` depois continua sendo
   `loadstring` — só a CHAMADA direta é mapeada).
2. **CFrame Lock/HUD não foram exercitados in-game**: o cliente está no menu (sem DataModel/character),
   então o que se mediu é a injeção, a detecção e o conector; a efetividade em jogo fica condicionada a
   entrar num lugar.
3. **O HUD em modo console** é fallback declarado, não a experiência final.
4. **Sem sandbox no `hv1.run`**: o script adaptado roda no VM do executor (o sandbox do v1.3 é uma porta
   separada, `hv1.sandbox.run`, e não foi aplicado aqui).
5. `hv_dr.exe` não é bit-reprodutível; `mo-client.dll` segue sem rebuild.

## Binários

```
mo-rbx-host.exe  eee31d3ba695c055fd34373352af844669be1a9b309eb8b354b1b7150429f7c8
mo-rbx-ui.exe    2e8625352f7ea36e200a4d9f6212a48465da9e7ede356ef808892f4e4b289d9d
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        1772f2dede43fc623251be933c87313b213219ad23de1bf1d5c347553fcb81a4   (informativo)
```

## Arquivos

```
roblox/src/rbx_adapter.cpp        (novo)  AST -> mapeamento por splice (Luau Parser)
roblox/include/rbx_adapter.h      (novo)
roblox/src/rbx_adapter_lua.cpp    (novo)  hv1.run / hv1.load / preludio do Core Runtime + flags
roblox/src/rbx_modules.cpp                manifesto: modulo "adapter" (compat)
roblox/tool/baits/test_wave_external.luau (novo) Ace v1.8
roblox/tool/verify-compat.sh      (novo)  gate v1.8
scripts/run_tests.sh                      roda as 9 suites
roblox/docs/WAVE-COMPAT-v1.8.md   (novo)  laudo
```

## Upgrade

```
bash roblox/tool/verify-compat.sh     # 23/0/0
bash roblox/tool/verify-integ.sh      # 46/0/0
bash roblox/tool/verify-harden.sh     # 43/0/0
bash roblox/tool/verify-dist.sh       # 38/0/0
bash roblox/tool/verify-prod.sh       # 228/0/0
```
