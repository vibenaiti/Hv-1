#!/usr/bin/env bash
# verify-dedupe.sh — gate do hv-1 v1.14 ("UI Idempotente + Lifecycle"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-dedupe.sh [--no-build]
#
# Cobre, com medicao:
#   1. Idempotencia de UI (DUP): assinatura (dono, ClassName, Name) -> duas criacoes do mesmo MyHUD
#      devolvem o MESMO slot (tostring identico); sem pai (laco de N) NADA e' deduplicado.
#   2. Lifecycle (orfaos): o finalizador do userdata marca o slot orfao e o reconcile() reapa.
#   3. Idempotencia POR lua_State: dois estados diferentes tem "seus" MyHUD.
#   4. Rebind: preserva os slots de UI e adota no PlayerGui quando ele aparece.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
HOST="$HV/mo-rbx-host.exe"
ACE=roblox/tool/baits/test_wave_ui_dedupe.luau
OUT_LOG=${OUT_LOG:-C:/hv/dedupe_gate.log}
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }

echo "== 2. regressao =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
ck "manifesto do bridge intacto (17 funcs)" "$("$HOST" --status 2>&1 | grep -c '^bridge.*17 funcs')" 1
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.10 (reconciler/orquestrador) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  BM=$(bash roblox/tool/verify-master.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.10 (reconciler/orquestrador) segue verde" "$(echo "$BM" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi
BS=$(bash roblox/tool/verify-smoke.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
ck "gate v1.13 (smoke UI+estado) segue verde" "$(echo "$BS" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0

echo "== 3. Ace de dedupe pelo hv1.run =="
cp "$ACE" "$HV/rbx-fs/dedupe.luau" 2>/dev/null || { mkdir -p "$HV/rbx-fs"; cp "$ACE" "$HV/rbx-fs/dedupe.luau"; }
OUT=$("$HOST" --exec "
local SRC = (function() local f = assert(readfile('dedupe.luau')) return f end)()
local r = hv1.run(SRC)
print('DEDUPE_RUN ok=' .. tostring(r.run_ok))
" 2>&1)
echo "$OUT" > "$OUT_LOG"
DONE=$(grep -o 'DEDUP DONE pass=[0-9]* fail=[0-9]*' "$OUT_LOG" | head -1)
ck "ace: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "ace: pass >= 13" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 13 ] 2>/dev/null && echo sim)" sim
grep -q "DEDUPE_RUN ok=true" "$OUT_LOG"; ck "script padrao roda limpo no hv1.run" $? 0
grep -q "DEDUP PASS b.idempotente_mesmo_slot" "$OUT_LOG"; ck "(c) dois MyHUD = mesmo slot" $? 0
grep -q "UI_DEDUP: merged" "$OUT_LOG"; ck "log UI_DEDUP do merge" $? 0
grep -q "DEDUP PASS d.destroy_ok" "$OUT_LOG"; ck "(d) Destroy() no primeiro" $? 0
grep -q "DEDUP PASS f.va_valida" "$OUT_LOG"; ck "(f) terceiro slot com VA valida" $? 0
grep -q "DEDUP PASS g.exatamente_1_muhud" "$OUT_LOG"; ck "(g) exatamente 1 MyHUD vivo" $? 0
grep -q "SLOT_REAPED: class=ScreenGui name=OrphanProbe" "$OUT_LOG"; ck "reap do orfao (finalizador + reconcile)" $? 0
grep -qE "DEDUP H reap=[1-9][0-9]* leak=0" "$OUT_LOG"; ck "reap sem vazamento" $? 0
grep -qE "DEDUP I slots_ui_preservados=[1-9][0-9]* adotados=[0-9]+" "$OUT_LOG"; ck "rebind preserva os slots de UI" $? 0
echo "    $(grep -E '^DEDUP (C|F|G|H|I)' "$OUT_LOG" | tr '\n' ' ')"

echo "== 4. Idempotencia POR lua_State =="
OUT=$("$HOST" --exec "
local B = hv1.bridge
B.install_factory()
local got = nil
hv1.msg.subscribe('mymy', function(m) got = m.ref end)
hv1.waves.run('ui_wave', [[
hv1.bridge.install_factory()
local sg = Instance.new('ScreenGui')
sg.Name = 'MyHUD'
hv1.msg.publish('mymy', { ref = tostring(sg) })
for i = 1, 20 do wait(0.005) end
]])
local mine = Instance.new('ScreenGui')
mine.Name = 'MyHUD'
B.pump_adaptive(200)
print('STATE host=' .. tostring(mine) .. ' wave=' .. tostring(got))
print('STATE distintos=' .. tostring(got ~= nil and tostring(mine) ~= got))
" 2>&1)
echo "$OUT" | grep -q "STATE distintos=true"; ck "dois estados -> dois MyHUD (por lua_State)" $? 0
echo "    $(echo "$OUT" | grep '^STATE host=')"

echo "== 5. sem pai nao deduplica (cenario do v1.10 preservado) =="
OUT=$("$HOST" --exec "
local B = hv1.bridge
B.install_factory()
local m0 = B.memory().slots_used
for i = 1, 100 do local g = Instance.new('ScreenGui') end
local m1 = B.memory().slots_used
print(string.format('LOOP antes=%d depois=%d delta=%d', m0, m1, m1 - m0))
" 2>&1)
echo "$OUT" | grep -qE "LOOP antes=[0-9]+ depois=[0-9]+ delta=100"; ck "100 ScreenGuis sem pai -> 100 slots (sem dedupe)" $? 0
echo "    $(echo "$OUT" | grep '^LOOP')"

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
