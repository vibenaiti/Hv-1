# HV-1 v1.2 — "Wave Composer" (JSON→Luau, Profiler, Community Hub)

Data: 2026-11-17
Base: v1.1 (228/228 prod + 39/39 wave-gate). **Sem regressão:** `verify-prod.sh` 228 pass / 0 fail,
`verify-wave.sh` 39 pass / 0 fail, gate novo `verify-composer.sh` 30 pass / 0 fail.

## O que entra

### 1. Wave Composer (No-Code)
- `hv_dr <pid> --compose my_wave.json [--out x.luau]` → `COMPOSE_OK: N primitives -> NB Luau blob`.
  O modo é resolvido **antes** do PID (compor não toca no alvo).
- JSON → Luau **autocontido**: o Core Runtime vai inlined, o script gerado não faz `require` de nada.
- Primitivas com validação de campo: `teleport` (`target:[x,y,z]`, `lock`), `afk` (`interval`,
  `action` jump|move), `mirror` (`players`, `hud`).
- Fail-closed: kind desconhecido, `target` malformado e JSON truncado saem em `COMPOSE_FAIL`
  **sem gravar o script**.
- API na VM: `hv1.composer.from_json / load / load_file / primitives / version`.
- Medido: 3 primitivas → **3577 B** de fonte; compila pelo encoder do cliente (`blob=3656 B`).

### 2. Performance Profiler (Host Hygiene)
- Custo de CPU **dentro** de cada hook (`pcall`, `xpcall`, `require`, `heartbeat`) com
  `QueryPerformanceCounter`.
- `HV_CPU = cpu_ms/frame`; `frame_ms` publicado junto (o percentual só é honesto com frame real).
- Medido no stress do Ace (100 operações/frame, 20 frames): **0.080 ms/frame** (< 2 ms, 25× de folga),
  `pcall` 6000 chamadas / 2.058 ms / máx 51.7 µs.
- Bug achado e corrigido nesta versão: `pcall` aninhado contava o mesmo tempo em dois slots e o
  `HV_CPU` dava **112,70 %** do frame. Guarda de profundidade (`prof_hook_enter/leave`), só o hook mais
  externo registra; regressão no gate (`bad=0` em 30 frames).

### 3. Community Hub
- `require("hv1://community/<autor>/<wave>")` com cache por autor
  (`C:\hv\marketplace\community\<autor>\<wave>.luau`), sha256 fail-closed e carga única por VM.
- Log: `MARKET_RESOLVED: community/top_developer/ultimate_afk -> 2.5KB blob` (medido: 2512 B).
- `hv1://community/sem_autor` → `MARKET_BAD_SPEC` (a URI exige autor).

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.2 `verify-composer.sh` | **30 pass / 0 fail / 0 skip** |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip (mirror sem DataModel) |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Selftest Luau + encoder | 89 pass / 0 fail |
| Wave composto (3 primitivas) | 3577 B fonte / 3656 B blob do cliente |
| HV_CPU (stress 100 ops/frame) | **0.080 ms/frame** (máx 0.152 ms) |
| Custo por chamada no caminho quente | 0.06 µs |
| Wave da comunidade | 2512 B |
| Ace v1.2 | 16 PASS / 0 FAIL (blob 5410 B) |

Provas: `C:/hv/v12-composer-gate.log`, `C:/hv/v12_wave.out.luau`, `roblox/docs/WAVE-COMPOSER-v1.2.md`.

## Correções nascidas da medição (nesta versão)

1. **`pcall` aninhado contava duas vezes** → `HV_CPU` dava 112,70 % do frame. Guarda de profundidade
   (`prof_hook_enter/leave`); regressão no gate (`cpu_ms <= frame_ms`, `bad=0`).
2. **`stress()` escrevia no slot `pcall`** — tempo sintético virava custo atribuído ao produto no
   relatório seguinte. O stress agora devolve `total_ms`/`per_call_us` sem tocar em slot nenhum.
3. **`hv_dr 0 --compose` morria em "alvo nao encontrado"** antes de compor: `--compose` é resolvido
   antes do PID.

## Limites declarados

1. `HV_CPU` mede o executor (hooks), não o jogo; percentual só vale com `frame_ms` real.
2. O "frame" da bancada é sintético — sem DataModel não há `Heartbeat` (o Ace diz `HUD_MODE=console`).
3. `teleport`/`afk` não foram exercitados com personagem real (cliente no menu): rodam, contam falha e
   não escrevem.
4. Community Hub dá **integridade de transporte** (sha do mesmo host), não autoria verificável.
5. `mo-client.dll` não foi reconstruída (fonte inalterada; header do MinHook ausente na bancada).

## Binários

```
mo-rbx-host.exe  3e525f0afd7400e3931aa2591a221fdcd8b9ddc28d28a998549a1f34206748d3
mo-rbx-ui.exe    def5a5ac11efd8696d734630b4ff3eebbb224f264551717cb8fc1dcdf31281d4
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        23eecba55da8c6a1b01e0b117184fcda97c2d4a8c1ba63c001ec7194acbde221
```

## Arquivos

```
roblox/src/rbx_composer.cpp          (novo)  JSON -> Luau (nucleo puro, sem Lua)
roblox/src/rbx_composer_lua.cpp      (novo)  binding hv1.composer.*
roblox/src/rbx_profiler.cpp          (novo)  QPC por hook + guarda de profundidade + HUD
roblox/include/rbx_composer.h        (novo)  interface sem dependencia de Luau
roblox/src/rbx_debugger.cpp                 hooks medidos + guarda de aninhamento
roblox/src/rbx_market.cpp                   namespace community + MARKET_RESOLVED + require medido
roblox/src/rbx_task.cpp                     tick hook medido (heartbeat)
roblox/src/rbx_modules.cpp                  manifesto: composer, profiler
roblox/src/rbx_core.cpp/.h                  prof_* + compose_json
roblox/tool/probes/hv_dr.cpp                --compose (resolvido antes do PID)
roblox/build/build-host.bat, build-ui.bat, build-hvdr.bat   novos objetos
roblox/tool/hub/community/top_developer/ultimate_afk.luau (+ .sha256)  (novos)
roblox/tool/baits/test_wave_composer.luau   (novo)  Ace v1.2
roblox/tool/verify-composer.sh              (novo)  gate v1.2
scripts/run_tests.sh                        roda as 4 suítes
roblox/docs/WAVE-COMPOSER-v1.2.md           (novo)  laudo
```

## Upgrade

```
bash roblox/tool/verify-composer.sh   # 30/0/0 (sem --no-build)
bash roblox/tool/verify-wave.sh       # 39/0/1 (skip = mirror sem DataModel)
bash roblox/tool/verify-prod.sh       # 228/0/0
```