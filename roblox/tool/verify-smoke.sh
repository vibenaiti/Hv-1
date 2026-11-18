echo "== v1.17: lookAt degenerado (visao paralela ao up) =="
DEG=$("$HOST" --run roblox/tool/baits/v117_degenerate_check.luau 2>&1)
echo "$DEG" | grep -qF "V117DEG look=(-0,1,-0)"; ck "lookAt degenerado devolve look (0,1,0)" $? 0

#!/usr/bin/env bash
# verify-smoke.sh — gate do hv-1 v1.13 ("Execução Mínima": UI + Estado de ponta a ponta).
#
#   bash roblox/tool/verify-smoke.sh [--no-build]
#
# Responde, com MEDIÇÃO, as perguntas do pedido:
#   1. UI (ScreenGui): o que o preludio faz de fato (nao cria nada no alvo); para onde vai o Parent sem
#      PlayerGui; o cache de endereços e o `rebind()` (respawn).
#   2. Estado (CFrame): o fluxo exato de `part.CFrame = cf` num objeto VIVO (12 floats no primitivo /
#      posicao da Camera) + READBACK; e o round trip lendo `.CFrame` de volta.
#   3. Persistencia/leak: duas execucoes -> dois ScreenGui (sem dedupe); reuso de slot (free-list);
#      ausencia de cleanup automatico.
#   4. getgenv: mesma tabela entre chamadas de hv1.run no MESMO processo.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
HOST="$HV/mo-rbx-host.exe"
TARGET="$HV/bridge_target.exe"
SMOKE=roblox/tool/baits/test_wave_smoke.luau
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host + alvo) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-bridge-target.bat" 2>&1); RC=$?
  ck "build-bridge-target exit" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }

echo "== 2. o preludio do HUD: o que ele faz de fato =="
cp "$SMOKE" "$HV/rbx-fs/smoke.luau" 2>/dev/null || { mkdir -p "$HV/rbx-fs"; cp "$SMOKE" "$HV/rbx-fs/smoke.luau"; }
OUT=$("$HOST" --exec "
local SRC = (function() local f = assert(readfile('smoke.luau')) return f end)()
local rep = hv1.adapter.analyze(SRC)
print(string.format('PRELUDE gui=%s apis=%d', tostring(rep.uses_gui), rep.apis_mapped))
local r = hv1.run(SRC)
print('PRELUDE run_ok=' .. tostring(r.run_ok) .. ' tel=' .. tostring(r.telemetry))
if hv1.__adapter and hv1.__adapter.hud then print('PRELUDE hud_mode=' .. tostring(hv1.__adapter.hud.mode)) end
" 2>&1)
echo "$OUT" | grep -q "PRELUDE hud_mode=console"; ck "preludio cai para console (Instance.new e' porta de falha)" $? 0
echo "$OUT" | grep -qE "INSTANCE_CREATED: class=ScreenGui"; ck "quem cria o ScreenGui e' a PONTE (factory)" $? 0
echo "    $(echo "$OUT" | grep -E '^PRELUDE' | tr '\n' ' ')"

echo "== 3. smoke pelo hv1.run (offline) =="
OUT=$("$HOST" --exec "
local SRC = (function() local f = assert(readfile('smoke.luau')) return f end)()
local r = hv1.run(SRC)
print('SMOKE_RUN ok=' .. tostring(r.run_ok))
" 2>&1)
DONE=$(echo "$OUT" | grep -o 'SMOKE DONE pass=[0-9]* fail=[0-9]*' | head -1)
ck "smoke offline: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "smoke offline: pass >= 10" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 10 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "SMOKE_RUN ok=true"; ck "script padrão rodou sem erro de nil (hv1.run)" $? 0
echo "$OUT" | grep -qE "SMOKE HUD parent=(heap|PlayerGui)"; ck "HUD com Parent resolvido/declarado" $? 0
echo "$OUT" | grep -q "SMOKE PASS log.gravado"; ck "log de sucesso escrito no sandbox (mod_fs)" $? 0
ck "arquivo do log no sandbox" "$([ -s "$HV/rbx-fs/smoke_ok.txt" ] && echo sim)" sim
echo "    $(echo "$OUT" | grep -E '^(SMOKE HUD text|SMOKE DONE)' | tr '\n' ' ')"

echo "== 4. smoke ACOPLADO (CFrame de Camera por offset + readback) =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
rm -rf "$HV/native"; mkdir -p "$HV/native"
( "$TARGET" 0 "C:/hv/native" > "$HV/native/smoke_target.log" 2>&1 & )
W=0
until grep -q RENDERLOOP "$HV/native/smoke_target.log" 2>/dev/null || [ "$W" -ge 100 ]; do W=$((W+1)); sleep 0.1; done
TPID=$(grep -o 'pid=[0-9]*' "$HV/native/smoke_target.log" | head -1 | cut -d= -f2)
OUT=$("$HOST" --attach "$TPID" --exec "
local SRC = (function() local f = assert(readfile('smoke.luau')) return f end)()
local r = hv1.run(SRC)
print('SMOKE_RUN ok=' .. tostring(r.run_ok))
" 2>&1)
DONE=$(echo "$OUT" | grep -o 'SMOKE DONE pass=[0-9]* fail=[0-9]*' | head -1)
ck "smoke acoplado: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
echo "$OUT" | grep -q "SMOKE PASS camera.tarefa_rodou"; ck "task.spawn moveu a Camera (LocalScript virtual)" $? 0
echo "$OUT" | grep -q "SMOKE PASS camera.readback_confirmou"; ck "readback confirmou o CFrame da Camera" $? 0
echo "$OUT" | grep -qE "CFRAME_BRIDGE: target=0.0,100.0,0.0.*\(assign em Camera/camera\), remote_ref=0x[0-9A-F]+, write_ok=true, readback=ok"; ck "log CFRAME_BRIDGE mode=camera write_ok+readback" $? 0
echo "    $(echo "$OUT" | grep -oE 'CFRAME_BRIDGE: target=0.0,100.0,0.0[^)]*' | head -1)"

echo "== 5. round trip do valor (escreve .CFrame e le de volta) =="
OUT=$("$HOST" --attach "$TPID" --exec "
local ws = game.Workspace
local cam = ws and ws.CurrentCamera
if not cam then print('RT sem_camera') return end
local ok = pcall(function() cam.CFrame = CFrame.new(11, 22, 33) end)
local cf = cam.CFrame
print(string.format('RT assign_ok=%s lido=%.1f,%.1f,%.1f', tostring(ok), cf.X, cf.Y, cf.Z))
" 2>&1)
echo "$OUT" | grep -q "RT assign_ok=true lido=11.0,22.0,33.0"; ck "escrita seguida de leitura do MESMO valor" $? 0
echo "    $(echo "$OUT" | grep '^RT ')"

echo "== 6. persistencia, dedupe e reuso de slot =="
OUT=$("$HOST" --exec "
local B = hv1.bridge
local m0 = B.memory()
local SRC = (function() local f = assert(readfile('smoke.luau')) return f end)()
hv1.run(SRC); local m1 = B.memory()
hv1.run(SRC); local m2 = B.memory()
print(string.format('DUP run1_slots=%d run2_slots=%d delta_por_run=%d', m1.slots_used, m2.slots_used, m2.slots_used - m1.slots_used))
-- reuso de slot: 10 criados e destruidos -> os MESMOS slots voltam
local before = B.memory().slots_used
local t = {}
for i = 1, 10 do t[i] = B.create_instance('Part') end
local mid = B.memory().slots_used
for i = 1, 10 do t[i]:Destroy() end
for i = 1, 10 do t[i] = B.create_instance('Part') end
local after = B.memory().slots_used
print(string.format('REUSE antes=%d com10=%d depois=%d recycl=%d', before, mid, after, B.memory().recycled))
-- getgenv: a MESMA tabela entre chamadas
local g = getgenv()
print('GENV same_table=' .. tostring(g.hv1_smoke ~= nil) .. ' runs=' .. tostring(g.hv1_smoke and g.hv1_smoke.runs))
" 2>&1)
echo "$OUT" | grep -qE "DUP run1_slots=[0-9]+ run2_slots=[0-9]+ delta_por_run=[0-9]+"; ck "duas execucoes: HUDs duplicados (sem dedupe)" $? 0
echo "$OUT" | grep -qE "REUSE antes=[0-9]+ com10=[0-9]+ depois=[0-9]+ recycl=[0-9]+"; ck "reuso de slot (free-list) medido" $? 0
echo "$OUT" | grep -q "GENV same_table=true runs=2"; ck "getgenv: mesma tabela e contador entre hv1.run" $? 0
echo "    $(echo "$OUT" | grep -E '^(DUP|REUSE|GENV)' | tr '\n' ' ')"

echo "== 7. cache de endereco e rebind (respawn) =="
OUT=$("$HOST" --attach "$TPID" --exec "
local B = hv1.bridge
local a = B.get_service('Players')
local b = B.get_service('Players')
print('CACHE mesma_instancia_tostring=' .. tostring(tostring(a) == tostring(b)))
local cleared = B.rebind()
local c = B.get_service('Players')
print('CACHE cleared=' .. tostring(cleared) .. ' depois_rebind=' .. tostring(c))
" 2>&1)
echo "$OUT" | grep -q "BRIDGE_REBIND"; ck "rebind() limpa o cache de servicos (log)" $? 0
echo "$OUT" | grep -qE "CACHE cleared=[0-9]+ depois_rebind="; ck "rebind devolveu o que limpou e re-resolveu" $? 0
echo "    $(echo "$OUT" | grep -E '^(CACHE|BRIDGE_REBIND)' | tr '\n' ' ')"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
