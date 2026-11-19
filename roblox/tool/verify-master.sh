#!/usr/bin/env bash
# verify-master.sh — gate do hv-1 v2.0 ("The Wave Master"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-master.sh [--no-build]
#
# Cobre, com medicao:
#   1. Adaptive Pumping   : latencia media < 5 ms no modo ATIVO e > 10 ms no INATIVO (QPC)
#   2. Parent Reconciler  : removed=50, active=50, leak=0 no cenario do briefing (100 criados,
#                           50 re-parenteados, 50 destruidos) + caminho da referencia fraca (GC)
#   3. Memoria            : 1000 criacoes/destruicoes sem crescimento de slots e working set estavel
#   4. Wave Orchestrator  : 3 waves simultaneos em estados isolados, Message Bus entregando e
#                           lifecycle pause/resume/stop
#   5. Regressao           : selftest 89/0, gates do v1.8 e do v1.9 seguem verdes
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
HOST="$HV/mo-rbx-host.exe"
ACE=roblox/tool/baits/test_wave_master.luau
OUT_LOG=${OUT_LOG:-C:/hv/master_gate.log}
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }
num_lt() { awk -v a="$1" -v b="$2" 'BEGIN{ exit !(a+0 < b+0) }' && echo sim || echo nao; }
num_gt() { awk -v a="$1" -v b="$2" 'BEGIN{ exit !(a+0 > b+0) }' && echo sim || echo nao; }

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host com o orquestrador) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }

# ------------------------------------------------------------------ 2. regressao
echo "== 2. regressao dos gates anteriores =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
"$HOST" --status 2>&1 | grep -q "^waves";  ck "manifesto lista o waves" $? 0
ck "waves declara 13 funcoes" "$("$HOST" --status 2>&1 | grep -c '^waves.*13 funcs')" 1
ck "bridge declara 17 funcoes" "$("$HOST" --status 2>&1 | grep -c '^bridge.*17 funcs')" 1
ck "manifesto do adapter intacto" "$("$HOST" --status 2>&1 | grep -c '^adapter')" 1
FP=$("$HOST" --exec '
local ok, err = pcall(function() return Instance.new("ScreenGui") end)
print("FAILPORT ok=" .. tostring(ok))
' 2>&1)
echo "$FP" | grep -q "FAILPORT ok=false"; ck "Instance.new segue porta de falha (v1.8)" $? 0
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.9 (ponte) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  B9=$(bash roblox/tool/verify-bridge.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.9 segue verde (verify-bridge)" "$(echo "$B9" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi

# ------------------------------------------------------------------ 3. Ace v2.0
echo "== 3. Ace v2.0 (test_wave_master.luau) =="
"$HOST" --run "$ACE" > "$OUT_LOG" 2>&1
DONE=$(grep -o 'ACE DONE pass=[0-9]* fail=[0-9]*' "$OUT_LOG" | head -1)
ck "ace: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "ace: pass >= 30" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 30 ] 2>/dev/null && echo sim)" sim

echo "-- 3a. Adaptive Pumping --"
grep -q "PUMP_ADAPTIVE: latency=" "$OUT_LOG"; ck "log PUMP_ADAPTIVE presente" $? 0
ACT=$(grep -o 'PUMP_ADAPTIVE: latency=[0-9.]*ms (active)' "$OUT_LOG" | sed -n 's/.*latency=\([0-9.]*\)ms.*/\1/p' | head -1)
IDL=$(grep -o '\-> [0-9.]*ms (inactive)' "$OUT_LOG" | sed -n 's/.*-> \([0-9.]*\)ms.*/\1/p' | head -1)
ck "latencia no ATIVO < 5 ms" "$(num_lt "${ACT:-99}" 5.0)" sim
ck "latencia no INATIVO > 10 ms" "$(num_gt "${IDL:-0}" 10.0)" sim
echo "    ativo=${ACT}ms inativo=${IDL}ms   $(grep -o 'PUMP_ADAPTIVE.*' "$OUT_LOG" | head -1 | cut -c1-80)"

echo "-- 3b. Parent Cache Reconciler --"
grep -q "CACHE_RECONCILED: removed=50, active=50, leak=0" "$OUT_LOG"; ck "log CACHE_RECONCILED removed=50 active=50 leak=0" $? 0
grep -q "reconciler.removed_50" "$OUT_LOG" && grep -q "reconciler.leak_zero" "$OUT_LOG"; ck "ace: checagens do reconciler" $? 0
GC=$(grep -o 'GC_COLLECT: target=host, proxies_collected=[0-9]*' "$OUT_LOG" | sed -n 's/.*collected=\([0-9]*\)/\1/p' | head -1)
ck "gancho de GC coletou proxies (>0)" "$([ "${GC:-0}" -gt 0 ] 2>/dev/null && echo sim)" sim
grep -q "weakref.leak_zero" "$OUT_LOG"; ck "ace: referencia fraca sem vazamento" $? 0
echo "    $(grep -o 'ACE WEAKREF.*' "$OUT_LOG" | head -1)"

echo "-- 3c. Memoria (1000 ciclos) --"
MEM=$(grep -o 'ACE MEM .*' "$OUT_LOG" | head -1)
ck "ace: 1000 ciclos reciclados" "$(echo "$MEM" | grep -c 'reciclados=1000')" 1
WSD=$(echo "$MEM" | sed -n 's/.*delta_kb=\([-0-9.]*\).*/\1/p')
ck "working set estavel (< 8192 KB de delta)" "$(num_lt "${WSD:-99999}" 8192)" sim
echo "    $MEM"

echo "-- 3d. Wave Orchestrator + Message Bus --"
grep -q "ORCHESTRATOR: 3 waves active, namespace_isolation=ok" "$OUT_LOG"; ck "log ORCHESTRATOR 3 waves isolation=ok" $? 0
grep -q "ACE ISO host=nil afk=afk speed=speed ui=ui" "$OUT_LOG"; ck "isolamento: host sem TAG, 3 tags distintas" $? 0
grep -q "ACE BUS" "$OUT_LOG"; ck "ace: laudo do bus" $? 0
BUS=$(grep -o 'ACE BUS .*' "$OUT_LOG" | head -1)
ck "bus: nenhum descarte" "$(echo "$BUS" | grep -c 'dropped=0')" 1
SM=$(echo "$BUS" | sed -n 's/.*speed_mult=\([0-9]*\).*/\1/p')
ck "bus: multiplier do wave Speed subiu (>=2)" "$([ "${SM:-0}" -ge 2 ] 2>/dev/null && echo sim)" sim
grep -q "lifecycle.pause" "$OUT_LOG" && grep -q "lifecycle.resume" "$OUT_LOG" && grep -q "lifecycle.stop" "$OUT_LOG"
ck "ace: lifecycle pause/resume/stop" $? 0
grep -q "ACE HUD text=hv1 v2.0" "$OUT_LOG"; ck "HUD exibe a latencia do pump" $? 0
echo "    $BUS"

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
