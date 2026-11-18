#!/usr/bin/env bash
# verify-dist.sh — gate do hv-1 v1.4 ("Polimento e Distribuição"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-dist.sh [--no-build]
#
# Cobre, com medicao:
#   1. Wave Editor  : grafo -> JSON -> composer -> wave executavel (CLI e API Luau, ciclo recusado)
#   2. Wave Cloud   : delta sync contra um origin HTTP (sobe o que diverge, 2a passada = 0, B baixa)
#   3. Wave Analytics: agregacao de eventos publicados + dashboard servido por URL
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
CPORT=${CPORT:-8797}
APORT=${APORT:-8795}
PASS=0; FAIL=0; SKIP=0

ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }
killport() {
  for k in 1 2 3 4 5; do
    P=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$1 " | grep -i LISTENING | awk '{print $5}' | head -1)
    [ -z "${P:-}" ] && break
    MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$P" >/dev/null 2>&1
  done
}

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host + hv_dr) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-hvdr.bat" 2>&1); RC=$?
  ck "build-hvdr exit (editor/cloud/analytics)" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$HVDR" ] || { echo "FATAL: $HVDR ausente"; exit 2; }

echo "== 2. suite existente (v1.3 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0

# ------------------------------------------------------------------ 3. editor
echo "== 3. Wave Editor (nodes -> JSON -> wave) =="
rm -f "$HV/editor_wave.json" "$HV/editor_wave.json.composer.json"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --editor --out "$HV/editor_wave.json" 2>&1)
echo "$OUT" | grep -q "^EDITOR_OK: 3 nodes loaded -> "; ck "EDITOR_OK com 3 nodes" $? 0
echo "$OUT" | grep -q "\[1\] teleport"; ck "render mostra o node teleport" $? 0
echo "$OUT" | grep -q "|-> \[2\]"; ck "render mostra a aresta 1->2" $? 0
ck "documento do editor gravado" "$([ -f "$HV/editor_wave.json" ] && echo sim)" sim
ck "JSON do composer gravado" "$([ -f "$HV/editor_wave.json.composer.json" ] && echo sim)" sim
echo "    $(echo "$OUT" | grep EDITOR_OK)"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/editor_wave.json.composer.json" --out "$HV/editor_wave.luau" > "$HV/editor_compose.log" 2>&1
ck "composer consome o JSON do editor" "$(grep -c 'COMPOSE_OK' "$HV/editor_compose.log")" 1
"$HV/hv_compile.exe" "$HV/editor_wave.luau" "$HV/editor_wave.luac" client > "$HV/editor_compile.log" 2>&1
ck "JSON do editor vira wave executavel (compila)" "$(grep -c 'COMPILE=OK' "$HV/editor_compile.log")" 1
OUT=$("$HOST" --exec "
hv1.telemetry.reset()
local js = hv1.editor.to_composer_json()
local core, err = hv1.composer.load(js, 'editor_wave')
print('nodes='..#hv1.editor.nodes()..' prims='..tostring(core and #core.primitives)..' err='..tostring(err))
" 2>&1)
echo "$OUT" | grep -q "nodes=3 prims=3 err=nil"; ck "wave do editor executa no VM" $? 0
OUT=$("$HOST" --exec "
hv1.editor.reset()
local id = hv1.editor.add_node('teleport', 700, 80)
hv1.editor.connect(3, id)
local ok, err = hv1.editor.connect(id, 1)
print('ciclo='..tostring(ok)..' err='..tostring(err))
local ok2, err2 = hv1.editor.add_node('flying', 0, 0)
print('kind='..tostring(ok2)..' err='..tostring(err2))
" 2>&1)
echo "$OUT" | grep -q "E_CYCLE"; ck "ciclo recusado (E_CYCLE)" $? 0
echo "$OUT" | grep -q "E_UNKNOWN_KIND"; ck "kind desconhecido recusado" $? 0

# ------------------------------------------------------------------ 4. cloud
echo "== 4. Wave Cloud (delta sync) =="
killport "$CPORT"
rm -rf "$HV/cloud-origin"; mkdir -p "$HV/cloud-origin"
( "$PY" roblox/tool/cloud_server.py "$CPORT" "$HV/cloud-origin" >"$HV/v14-cloud.log" 2>&1 & )
ORIGIN="http://127.0.0.1:$CPORT/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${ORIGIN}manifest.json" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "origin HTTP no ar" "${CODE:-000}" 200

A="$HV/v14_machine_a"; B="$HV/v14_machine_b"
rm -rf "$A" "$B"; mkdir -p "$A"
printf '{"name":"w_alpha","primitives":[{"kind":"afk","interval":2,"action":"jump"}]}' > "$HV/v14_w1.json"
printf '{"name":"w_beta","primitives":[{"kind":"mirror","players":true,"hud":true}]}' > "$HV/v14_w2.json"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v14_w1.json" --out "$A/w_alpha.luau" >/dev/null 2>&1
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v14_w2.json" --out "$A/w_beta.luau" >/dev/null 2>&1
ck "maquina A tem 2 waves" "$(ls "$A"/*.luau 2>/dev/null | wc -l | tr -d ' ')" 2

OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "$A" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded"; ck "A envia 2 waves" $? 0
echo "    $(echo "$OUT" | head -1)"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "$A" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 0 waves uploaded, 0 wave downloaded, integrity=OK (unchanged=2"; ck "2a passada: delta 0 (nada reenviado)" $? 0
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "$B" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 0 waves uploaded, 2 wave downloaded"; ck "maquina B baixa as 2" $? 0
ck "B tem os mesmos arquivos" "$(ls "$B"/*.luau 2>/dev/null | wc -l | tr -d ' ')" 2
# delta de verdade: altera UMA wave em A -> so' 1 sobe
printf '{"name":"w_alpha","primitives":[{"kind":"afk","interval":9,"action":"move"}]}' > "$HV/v14_w1b.json"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v14_w1b.json" --out "$A/w_alpha.luau" >/dev/null 2>&1
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "$A" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 1 waves uploaded, 0 wave downloaded"; ck "so' a wave alterada sobe (1)" $? 0

# ------------------------------------------------------------------ 5. analytics
echo "== 5. Wave Analytics (agregacao + dashboard) =="
EV="$HV/v14_events"
rm -rf "$EV" "$HV/analytics"; mkdir -p "$EV"
for U in m1 m2 m3; do
  "$HOST" --exec "
hv1.telemetry.reset(); hv1.profiler.reset()
local js = '{\"name\":\"w_${U}\",\"primitives\":[{\"kind\":\"teleport\",\"target\":[0,100,0]},{\"kind\":\"afk\",\"interval\":1,\"action\":\"jump\"}]}'
local c = hv1.composer.load(js, 'w_${U}')
for f = 1, 5 do hv1.profiler.frame(); for i = 1, 10 do c:tick(0.016) end end
hv1.profiler.frame()
hv1.telemetry.publish('$EV/$U.json', '$U')
" >/dev/null 2>&1
done
ck "3 eventos publicados" "$(ls "$EV"/*.json 2>/dev/null | wc -l | tr -d ' ')" 3
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --once --events "$EV" 2>&1)
echo "$OUT" | grep -q "^ANALYTICS_OK: 3 users, 3 waves, avg_cpu="; ck "ANALYTICS_OK com os 3 usuarios" $? 0
echo "    $(echo "$OUT" | head -1)"
"$PY" -c "
import json,sys
d=json.load(open(r'$HV/analytics/analytics.json'))
print(d['users'], d['waves'], d['primitives'].get('teleport',0), d['primitives'].get('afk',0), len(d['top_waves']))
" > "$HV/v14_an_check.txt" 2>&1
ck "JSON agregado coerente (3 users, 3 waves, teleport/afk contados)" "$(cat "$HV/v14_an_check.txt")" "3 3 150 150 3"

killport "$APORT"
( MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --events "$EV" --serve "$APORT" >"$HV/v14-analytics-serve.log" 2>&1 & )
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "http://127.0.0.1:$APORT/" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "dashboard responde 200 na URL" "${CODE:-000}" 200
ck "dashboard tem titulo" "$(curl -s -m 3 "http://127.0.0.1:$APORT/" | grep -c 'HV-1 Wave Analytics')" 1
ck "/analytics.json serve os numeros" "$(curl -s -m 3 "http://127.0.0.1:$APORT/analytics.json" | grep -c '"users": 3')" 1
killport "$APORT"

# `hv_dr --analytics` (SEM flags de serve) tem de deixar o dashboard acessivel por URL
killport 8795
( MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --events "$EV" >"$HV/v17_analytics_default.log" 2>&1 & )
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "http://127.0.0.1:8795/" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "--analytics puro publica o dashboard (URL 200)" "${CODE:-000}" 200
ck "dashboard servido tem titulo" "$(curl -s -m 3 "http://127.0.0.1:8795/" | grep -c 'HV-1 Wave Analytics')" 1
ck "/analytics.json na URL traz a agregacao" "$(curl -s -m 3 "http://127.0.0.1:8795/analytics.json" | grep -c '\"users\": 3')" 1
killport 8795

# botao [Executar wave] do painel: salva E executa o wave (telemetria prova a execucao)
OUT=$("$HOST" --exec "
hv1.telemetry.reset()
local r = hv1.panel.script()
print('run='..tostring(r.run_clicked)..'/'..tostring(r.ran))
print(r.run_result)
" 2>&1)
echo "$OUT" | grep -q "PANEL_RUN: wave executado na VM"; ck "painel: botao Executar roda o wave" $? 0
echo "$OUT" | grep -q "TELEMETRY: teleport=1, afk=1, mirror=1"; ck "painel: execucao contou as 3 primitivas" $? 0
echo "$OUT" | grep -q "^run=true/true"; ck "painel: clique registrado + execucao confirmada" $? 0
echo "    $(echo "$OUT" | grep '^PANEL_RUN')"

# ------------------------------------------------------------------ 6. Ace
echo "== 6. Ace v1.4 (test_wave_distributed.luau) =="
ACE=roblox/tool/baits/test_wave_distributed.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v14.luac" client > "$HV/ace_v14.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v14.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v14.log" | head -1 | sed 's/^/    /'
# a maquina A do Ace precisa estar populada; o origin segue no ar
MA="$HV/ace_cloud_a"; MB="$HV/ace_cloud_b"
rm -rf "$MA" "$MB"; mkdir -p "$MA"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v14_w1.json" --out "$MA/ace_w1.luau" >/dev/null 2>&1
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v14_w2.json" --out "$MA/ace_w2.luau" >/dev/null 2>&1
OUT=$(HV1_CLOUD_ORIGIN="$ORIGIN" HV1_ANALYTICS_EVENTS="$EV" "$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 14" "$([ "${DONE%% *}" -ge 14 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "^ACE CLOUD CLOUD_SYNC: 2 waves uploaded"; ck "Ace: publicou as 2 waves" $? 0
echo "$OUT" | grep -q "^HUD ANALYTICS: users=3 waves=3"; ck "Ace: HUD com analytics" $? 0

WPID=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$CPORT " | grep -i LISTENING | awk '{print $5}' | head -1)
[ -n "${WPID:-}" ] && MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$WPID" >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]