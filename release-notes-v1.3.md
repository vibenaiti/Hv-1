# HV-1 v1.3 — "Wave Platform" (Integrity, Sandbox, Telemetry)

Data: 2026-11-17
Base: v1.2 (228/228 prod + 39/39 wave + 30/30 composer). **Sem regressão:** as três suítes anteriores
seguem verdes; gate novo `verify-secure.sh` **32 pass / 0 fail / 0 skip**.

## O que entra

### 1. Integrity Verifier (Anti-Tamper)
- SHA256 do **próprio binário** em runtime x baseline gravado na build (`C:\hv\hv1_baseline.json`,
  JSON-lines com uma entrada por binário: CLI e painel).
- Checagem **antes do canal e do `luaL_newstate`**: binário adulterado não abre VM nem executa script.
- Medido: cópia com 1 byte trocado no offset 780800 → `SECURITY_VIOLATION: INTEGRITY_CHECK_FAILED
  (baseline mismatch: esperado=047d9737… obtido=7f064663…)`, `exit=9`, script não executado.
- Binário sem entrada no baseline → `INTEGRITY_NO_BASELINE` (fail-closed).
- `build-host.bat` grava a entrada do host; `build-ui.bat` registra o painel via
  `--write-baseline-for` (o painel não tem CLI).

### 2. Wave Sandbox (Safe-Mode)
- Wave roda em `lua_State` **separado** com ambiente por lista de permissão (36 globais negados).
- `os.execute` / `writefile` / `getfenv` → `SANDBOX_VIOLATION: <api> is not allowed in the Wave Sandbox`
  (status 2, erro nomeado — não `nil`).
- **Teto duro por processo**: `hv1.sandbox.run_guarded(src, ms)` roda em
  `mo-rbx-host.exe --sandbox-child` e mata o filho no prazo. Medido: `while true do end` morto em
  **875 ms** (orçamento 150 ms), host continua vivo e verificando.
- Limitação medida e declarada: nesta build do Luau o `callbacks->interrupt` **não dispara** em
  back-edge de laço (200.000 iterações com budget de 1 ms rodam até o fim) — por isso o teto é por
  processo, e `run()` in-process não tem teto.

### 3. Wave Telemetry (Insight)
- Contadores por primitiva no **ponto de execução** (Core Runtime gerado chama
  `hv1.telemetry.record(kind)`), não na declaração do JSON.
- Medido: 50 teleports + 20 afk → `teleport=50 afk=20 mirror=0 total=70` e
  `TELEMETRY: teleport=50, afk=20, mirror=0` (formato do contrato, literal).
- `hv1.telemetry.top(3)` → `teleport=50,afk=20`; HUD passou a compor CPU + telemetria.

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.3 `verify-secure.sh` | **32 pass / 0 fail / 0 skip** (--no-build) / 35 com build |
| Gate v1.2 `verify-composer.sh` | 30 pass / 0 fail |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip (mirror sem DataModel) |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Selftest Luau + encoder | 89 pass / 0 fail |
| Tamper detectado (1 byte, offset 780800) | mismatch + exit 9 + script não executado |
| Kill do wave em laço infinito | 875 ms (orçamento 150 ms) |
| Telemetria 50/20 | `teleport=50, afk=20, mirror=0` (total 70) |
| Ace v1.3 | 20 PASS / 0 FAIL (blob do cliente 5800 B) |

## Ace v1.3

`roblox/tool/baits/test_wave_resilient_v13.luau` — 20 checks. **Desvio de nome declarado:** o briefing
pede `test_wave_resilient.luau`, mas esse caminho é o Ace da v1.0 e está pinado pelo `verify-prod.sh`
§5x; sobrescrever apagaria o artefato histórico. O gate confirma que o arquivo da v1.0 segue intacto.

## Limites declarados

1. Integridade é de **disco**; patch em memória não é coberto por esta camada.
2. O baseline é gravável por quem tem o disco: integridade de transporte, não de origem.
3. `run()` in-process sem teto de tempo (Luau/745 sem safepoint em laço); `run_guarded()` tem, ao custo
   de um spawn (~700 ms de folga).
4. Sandbox é de **ambiente**, não de recursos (sem limite de heap no filho).
5. Telemetria conta **tentativa**, não sucesso; vive na memória do processo.
6. `mo-client.dll` não foi reconstruída (fonte inalterada; header do MinHook ausente na bancada).

## Binários

```
mo-rbx-host.exe  047d97374f73df642bc3eb74ca4816cfb21a2242e8440afb5002909be47532fe
mo-rbx-ui.exe    91432c69201da3564a15dd5161063c9108a59715189b12152d8614de692e1767
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
```

## Arquivos

```
roblox/src/rbx_integrity.cpp        (novo)  SHA256 do proprio binario x baseline (JSON-lines por binario)
roblox/src/rbx_sandbox.cpp          (novo)  lua_State separado + lista de permissao + run_guarded (kill)
roblox/src/rbx_telemetry.cpp        (novo)  contadores por primitiva + HUD do contrato
roblox/src/rbx_composer.cpp                 runtime chama hv1.telemetry.record no ponto de execucao
roblox/src/mo-rbx-host.cpp                  gate de integridade + --integrity/--write-baseline[-for]/--sandbox-child
roblox/src/mo-rbx-ui.cpp                    mesmo gate antes de abrir canal (painel tambem recusa)
roblox/src/rbx_modules.cpp                  manifesto: integrity, sandbox, telemetry
roblox/include/rbx_core.h, rbx_modules.h    declaracoes
roblox/build/build-host.bat                 grava o baseline na build
roblox/build/build-ui.bat                   registra o painel no baseline
roblox/tool/baits/test_wave_resilient_v13.luau   (novo) Ace v1.3
roblox/tool/verify-secure.sh                (novo) gate v1.3
scripts/run_tests.sh                        roda as 5 suites
roblox/docs/WAVE-PLATFORM-v1.3.md           (novo) laudo
```

## Upgrade

```
bash roblox/tool/verify-secure.sh     # 32/0/0 (--no-build) — 35/0/0 com build
bash roblox/tool/verify-composer.sh   # 30/0/0
bash roblox/tool/verify-wave.sh       # 39/0/1
bash roblox/tool/verify-prod.sh       # 228/0/0
```