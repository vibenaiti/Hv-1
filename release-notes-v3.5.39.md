# v3.5.39 — Otimizador (cache de RVAs e estado), cenários de produção e telemetria

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **45 pass, 0 fail** (3 SKIP: sem cliente vivo).

## Escopo

- **Novo `production_optimizer.{h,cpp}`**: cache de RVAs (`C:\hv\rva_cache.json`) e de estado
  (`C:\hv\gt_cache.json`), **re-validados por leitura** antes de qualquer uso; registro de snippet
  (nome, tamanho, digest).
- **Novo `scenario_handler.{h,cpp}`**: `DM_PRESENT / DM_ABSENT / UNKNOWN_BUILD / UNSTABLE_NETWORK` a
  partir de fatos medidos + sonda de rede no log do próprio cliente (janela relativa ao timestamp da
  última linha; ignora o log do CrashHandler).
- **Novo `telemetry_collector.{h,cpp}`**: bloco único de métricas de performance, confiabilidade e
  diagnóstico.
- **`production_runner`**: estágios novos e JSON `production_optimizer`, `scenario_handler`,
  `telemetry`; `exec_aborted` já existia.
- **`rcm_selftest`**: duas fixtures (16 B do prólogo de `luaD_throw`, 32 B com perfil CallS) para
  exercitar a validação do cache sem cliente Roblox.

## Medido — cache de estado (mesmo processo, alvo de controle)

| | frio | quente |
|---|---|---|
| `gt_reconstruction_ms` | 16 | **0** |
| `dm_polls` | 1 | 0 |
| `chain_ms` | 172 | 157 |
| `total_ms` | 188 | 157 (par A) / 219 (par B) — **não usar como medida de ganho** |
| saída | `chunk retornou numero 1` | idem |

O ganho reproduzível é no estágio eliminado: `gt_reconstruction_ms` 16 → 0 e `dm_polls` 1 → 0. O
`total_ms` variou para mais e para menos em pares diferentes (188→157 e 188→219), porque ABI (78–109 ms)
e execução (156–203 ms) oscilam com o bombeamento de mensagem do alvo. Rejeição de cache de outro
processo medida: `cache de outro processo (pid 25184 vs 18048)`.

## Medido — cache de RVAs (fixtures do alvo)

```
carregado throw=0x374A0 f_call=0x37470 → validado=1 anchor=1 perfil=1
calibração dispensada (calibration_ms=0), f_call_source=rva_cache
exec_aborted=true (fixture é dado, não código) — alvo vivo
adulterado (throw_rva+8) → validado=0 anchor=0 perfil=0 → volta para a calibração
```

## Medido — cenários e rede

`DM_PRESENT` (controle), `DM_ABSENT`/WAIT (antes da espera do DM), `UNKNOWN_BUILD` (sem RVA válida).
Sonda de rede no log real: 432 linhas, 0 erros na janela de 60 s → estável (o arquivo tem 11
`HttpTraceError` no total, fora da janela).

## Pré-compilação de snippets: não implementada, motivo no JSON

Falta a RVA de `luau_load` do cliente (o candidato `0x2691BD0` foi refutado por dump) e, em
bootstrapping, nem `loadstring` existe. O JSON publica `bytecode_available=false` com o motivo e o
digest da fonte (`fnv64-03d2f22c1c889b72-bd891b3b55d1d03e`) — sem ganho fingido.

## Pontos fracos

Ver §7 do doc `roblox/docs/P1.15-optimizer-scenarios-telemetry-2026-11-15.md`: a meta <500 ms vale
para a cadeia **quente** (157–171 ms); o cache de RVAs foi exercitado com fixtures e não com uma build
Roblox real; o digest do snippet é FNV-1a (campo renomeado para `digest`); a sonda de rede pode dar
falso "estável" com log recém-criado; o `state_cache` tem janela entre validação e uso; e
`UNKNOWN_BUILD` só aparece em saída antecipada.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em `release-notes-v3.5.39.sha256`.

## Artefatos

`roblox/tool/probes/production_optimizer.{h,cpp}`, `scenario_handler.{h,cpp}`,
`telemetry_collector.{h,cpp}`, `production_runner.{h,cpp}`, `rcm_selftest.cpp`,
`roblox/tool/verify-prod.sh`, `roblox/docs/P1.15-optimizer-scenarios-telemetry-2026-11-15.md`.