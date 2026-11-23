#!/usr/bin/env bash
# run_tests.sh — comando canonico de verificacao do repo (detector do Hermes: scripts/run_tests.sh).
# Roda as duas suites reais; exit != 0 se qualquer uma falhar.
set -u
cd "$(dirname "$0")/.." || exit 1
PROD_OUT=${PROD_OUT:-C:/hv/run_tests_prod.txt}
ALL_OUT=${ALL_OUT:-C:/hv/run_tests_all.txt}

VERSION=$(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)
NOTES_TPL=$(sed -n 's/.*"notes_template"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)
if [ -z "${VERSION:-}" ] || [ -z "${NOTES_TPL:-}" ]; then
  echo "run_tests: FAIL version.json sem \"version\" ou \"notes_template\""
  exit 1
fi
NOTES_FILE=$(printf "$NOTES_TPL" "$VERSION")
case "$NOTES_FILE" in
  /*|?:*) ;;
  *) NOTES_FILE="$PWD/$NOTES_FILE" ;;
esac
# --no-build: repassa para cada suite (re-verificacao sem rebuild dos binarios).
# O harness de medicao deste repo e' caro em build: com ele a rodada completa passa de 6 min.
NB=""
[ "${1:-}" = "--no-build" ] && NB="--no-build"
# v1.28b: marca a rodada canonica. Os callers que re-executam verify-bridge/master (master, native,
# platform, dedupe) pulam a execucao aninhada: medido ~133 s de duplicacao pura, e a assercao
# correspondente e coberta pelo exit code do topo daqui. Standalone: comportamento igual.
export HV_CANONICAL=1

echo "run_tests: version.json = $VERSION -> NOTAS=$NOTES_FILE"
if [ ! -f "$NOTES_FILE" ]; then
  echo "run_tests: FAIL nota da versao $VERSION ausente ($NOTES_FILE)"
  exit 1
fi

echo "== verify-prod (build + checagens) =="
bash roblox/tool/verify-prod.sh $NB > "$PROD_OUT" 2>&1; PROD=$?
grep -E '^TOTAL' "$PROD_OUT" || tail -3 "$PROD_OUT"

# v1.1: debugger / mirror / hub. Sem esta linha o gate novo existiria e ninguem o executaria.
WAVE_OUT=${WAVE_OUT:-C:/hv/run_tests_wave.txt}
echo "== verify-wave (v1.1: debugger, mirror, hub) =="
bash roblox/tool/verify-wave.sh $NB > "$WAVE_OUT" 2>&1; WAVE=$?
grep -E '^TOTAL|SKIP ' "$WAVE_OUT" || tail -3 "$WAVE_OUT"

# v1.2: composer / profiler / community hub
COMP_OUT=${COMP_OUT:-C:/hv/run_tests_composer.txt}
echo "== verify-composer (v1.2: composer, profiler, community) =="
bash roblox/tool/verify-composer.sh $NB > "$COMP_OUT" 2>&1; COMP=$?
grep -E '^TOTAL' "$COMP_OUT" || tail -3 "$COMP_OUT"

# v1.3: integrity / sandbox / telemetria
SEC_OUT=${SEC_OUT:-C:/hv/run_tests_secure.txt}
echo "== verify-secure (v1.3: integrity, sandbox, telemetry) =="
bash roblox/tool/verify-secure.sh $NB > "$SEC_OUT" 2>&1; SEC=$?
grep -E '^TOTAL' "$SEC_OUT" || tail -3 "$SEC_OUT"

# v1.4: editor / cloud / analytics
DIST_OUT=${DIST_OUT:-C:/hv/run_tests_dist.txt}
echo "== verify-dist (v1.4: editor, cloud, analytics) =="
bash roblox/tool/verify-dist.sh $NB > "$DIST_OUT" 2>&1; DIST=$?
grep -E '^TOTAL' "$DIST_OUT" || tail -3 "$DIST_OUT"

# v1.5: native UI / wave API / marketplace
INT_OUT=${INT_OUT:-C:/hv/run_tests_integ.txt}
echo "== verify-integ (v1.5: native ui, wave api, marketplace) =="
bash roblox/tool/verify-integ.sh $NB > "$INT_OUT" 2>&1; INT=$?
grep -E '^TOTAL' "$INT_OUT" || tail -3 "$INT_OUT"

# v1.6: auto-update / debugger de wave / docs
HARD_OUT=${HARD_OUT:-C:/hv/run_tests_harden.txt}
echo "== verify-harden (v1.6: update, wavedbg, docs) =="
bash roblox/tool/verify-harden.sh $NB > "$HARD_OUT" 2>&1; HARD=$?
grep -E '^TOTAL' "$HARD_OUT" || tail -3 "$HARD_OUT"

# v1.8: adapter universal (pre-processador AST, interceptor, modo parcial)
COMPAT_OUT=${COMPAT_OUT:-C:/hv/run_tests_compat.txt}
echo "== verify-compat (v1.8: adapter, interceptor, partial mode) =="
bash roblox/tool/verify-compat.sh $NB > "$COMPAT_OUT" 2>&1; COMPAT=$?
grep -E '^TOTAL' "$COMPAT_OUT" || tail -3 "$COMPAT_OUT"

# v1.9: ponte in-process (factory, service router, cframe bridge, event bus)
BRIDGE_OUT=${BRIDGE_OUT:-C:/hv/run_tests_bridge.txt}
echo "== verify-bridge (v1.9: factory, service router, cframe bridge, event bus) =="
bash roblox/tool/verify-bridge.sh $NB > "$BRIDGE_OUT" 2>&1; BRIDGE=$?
grep -E '^TOTAL' "$BRIDGE_OUT" || tail -3 "$BRIDGE_OUT"

# v2.0: adaptive pump, parent reconciler, wave orchestrator + message bus
MASTER_OUT=${MASTER_OUT:-C:/hv/run_tests_master.txt}
echo "== verify-master (v2.0: adaptive pump, reconciler, orchestrator) =="
bash roblox/tool/verify-master.sh $NB > "$MASTER_OUT" 2>&1; MASTER=$?
grep -E '^TOTAL' "$MASTER_OUT" || tail -3 "$MASTER_OUT"

# v1.11: cloud (delta sync), analytics (dashboard) e marketplace versionado
PLATFORM_OUT=${PLATFORM_OUT:-C:/hv/run_tests_platform.txt}
echo "== verify-platform (v1.11: cloud, analytics, marketplace) =="
bash roblox/tool/verify-platform.sh $NB > "$PLATFORM_OUT" 2>&1; PLATFORM=$?
grep -E '^TOTAL' "$PLATFORM_OUT" || tail -3 "$PLATFORM_OUT"

# v1.12: injecao nativa (injector + modulo in-process + tick hook)
NATIVE_OUT=${NATIVE_OUT:-C:/hv/run_tests_native.txt}
echo "== verify-native (v1.12: injector, modulo nativo, tick hook) =="
bash roblox/tool/verify-native.sh $NB > "$NATIVE_OUT" 2>&1; NATIVE=$?
grep -E '^TOTAL' "$NATIVE_OUT" || tail -3 "$NATIVE_OUT"

# v1.13: fumaca de execucao minima (UI + estado + persistencia)
SMOKE_OUT=${SMOKE_OUT:-C:/hv/run_tests_smoke.txt}
echo "== verify-smoke (v1.13: smoke de UI + CFrame + persistencia) =="
bash roblox/tool/verify-smoke.sh $NB > "$SMOKE_OUT" 2>&1; SMOKE=$?
grep -E '^TOTAL' "$SMOKE_OUT" || tail -3 "$SMOKE_OUT"

# v1.14: idempotencia de UI (dedupe por lua_State) + lifecycle (reap de orfaos)
DEDUPE_OUT=${DEDUPE_OUT:-C:/hv/run_tests_dedupe.txt}
echo "== verify-dedupe (v1.14: dedupe de UI + reap de orfaos) =="
bash roblox/tool/verify-dedupe.sh $NB > "$DEDUPE_OUT" 2>&1; DEDUPE=$?
grep -E '^TOTAL' "$DEDUPE_OUT" || tail -3 "$DEDUPE_OUT"

# v1.55: gate do servidor MCP (D1..D8) — ledger de rejeicao, prova fresca, doctor, place_run, ui_delta,
# verify/release, aliases e selftest positivo/negativo por tool.
MCP_OUT=${MCP_OUT:-C:/hv/run_tests_mcp.txt}
echo "== verify-mcp (v1.55: ledger de rejeicao, prova fresca, doctor, place_run, ui_delta, selftest) =="
bash roblox/tool/verify-mcp.sh $NB > "$MCP_OUT" 2>&1; MCP=$?
grep -E '^TOTAL' "$MCP_OUT" || tail -3 "$MCP_OUT"

# v1.70: cobertura da VM in-client (vm-only) no canonico — selftest de instancias 17/17 + smoke de 3
# scripts + protect 0x20 + liveness in_place. Nao-opcional: falha => run_tests falha.
VMONLY_OUT=${VMONLY_OUT:-C:/hv/run_tests_vmonly.txt}
echo "== verify-vmonly (v1.70: VM in-client — selftest 17/17, smoke 3, protect 0x20, liveness) =="
bash roblox/tool/verify-vmonly.sh > "$VMONLY_OUT" 2>&1; VMONLY=$?
grep -E '^TOTAL' "$VMONLY_OUT" || tail -3 "$VMONLY_OUT"

echo "== verify-all (canonica: build, notas, canario, repo) =="
NOTES="$NOTES_FILE" bash roblox/tool/verify-all.sh $NB > "$ALL_OUT" 2>&1; ALL=$?
grep -E '^RESULTADO' "$ALL_OUT" || tail -3 "$ALL_OUT"

echo "run_tests: version=$VERSION prod=$PROD wave=$WAVE composer=$COMP secure=$SEC dist=$DIST integ=$INT harden=$HARD compat=$COMPAT bridge=$BRIDGE master=$MASTER platform=$PLATFORM native=$NATIVE smoke=$SMOKE dedupe=$DEDUPE mcp=$MCP vmonly=$VMONLY all=$ALL notas=$NOTES_FILE"
[ "$PROD" -eq 0 ] && [ "$WAVE" -eq 0 ] && [ "$COMP" -eq 0 ] && [ "$SEC" -eq 0 ] && [ "$DIST" -eq 0 ] && [ "$INT" -eq 0 ] && [ "$HARD" -eq 0 ] && [ "$COMPAT" -eq 0 ] && [ "$BRIDGE" -eq 0 ] && [ "$MASTER" -eq 0 ] && [ "$PLATFORM" -eq 0 ] && [ "$NATIVE" -eq 0 ] && [ "$SMOKE" -eq 0 ] && [ "$DEDUPE" -eq 0 ] && [ "$MCP" -eq 0 ] && [ "$VMONLY" -eq 0 ] && [ "$ALL" -eq 0 ]