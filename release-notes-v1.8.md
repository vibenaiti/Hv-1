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

## Correção pós-entrega (v1.8b) — o fluxo `require("hv1://marketplace/<nome>@<versão>")`

Relato do usuário: `require("hv1://marketplace/my_wave@1.1")` → `MARKET_BAD_SPEC: nome invalido`. Medido:

1. **A mensagem existe só em builds anteriores ao commit `23808d1` (v1.6b)**, que foi quem aceitou `@` no
   nome. Os binários atuais aceitam — e as cópias pré-fix que eu havia deixado em disco
   (`C:\hv\upd\host_candidate.exe`, `C:\hv\v16_upd\*`, `C:\hv\v16_host_candidate.exe`) foram
   **removidas** nesta rodada justamente porque confundem: a única forma de reproduzir aquele erro hoje é
   rodando um binário antigo.
2. **Bug real encontrado ao verificar o fluxo**: `hv1.marketplace.install()` gravava o blob no cache mas
   **não gravava o sidecar `.sha256`**. Como a leitura do cache é fail-closed (blob sem sha = cache não
   confiável), o `require` de um wave **que o próprio usuário instalou** ia para a rede e terminava em
   `MARKET_FETCH_FAIL` com o hub fora do ar. Corrigido: install grava blob + sidecar.

Medido antes/depois (hub no ar para publicar/instalar, depois hub derrubado):

```
ANTES:  install  -> C:\hv\marketplace\my_wave@1.1.luau            (sem sidecar)
        require("hv1://marketplace/my_wave@1.1")  -> FAIL MARKET_FETCH_FAIL (hub fora)

DEPOIS: install  -> my_wave@1.1.luau (+ my_wave@1.1.luau.sha256)
        require("hv1://marketplace/my_wave@1.1")  -> MARKET_RESOLVED: marketplace/my_wave@1.1 -> 4.7KB blob
                                                     ok=true nome=my_wave prims=1  net=false cache=true
```

Também nesta rodada: a versão do produto estava **1.6** no binário enquanto `version.json` dizia 1.8 —
auto-update comparando versões com esse desvio não tem sentido. Agora `HV-2 1.8` / `hv_dr 1.8`, e o gate do
update deriva as versões do próprio binário (o literal digitado no gate quebrava a cada release).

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
mo-rbx-host.exe  c203d62a94948be0fa4473e7d016fcbea391b9cc9d052b849cf82754be089c22
mo-rbx-ui.exe    ebac55c32d0eb97cef6e006a5525308e471d1d6f18be577ffca1d162745d748a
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
