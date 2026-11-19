#!/usr/bin/env bash
# verify-platform.sh — gate do hv-1 v1.11 ("Wave Platform": cloud, analytics, marketplace).
#
#   bash roblox/tool/verify-platform.sh [--no-build]
#
# Cobre, com medicao (bancada: um origin HTTP local faz o papel do hub global):
#   1. Wave Cloud      : delta sync com manifesto sha256; as MESMAS waves em duas maquinas; 2a passada
#                        com delta 0; CLI `hv_dr --cloud-sync` com `integrity=OK`.
#   2. Wave Analytics  : agregacao de eventos de 3 usuarios, `ANALYTICS_OK` na CLI e dashboard WEB
#                        acessivel por URL (HTML + /analytics.json com users_online/active_waves).
#   3. Wave Marketplace: publish versionado, install com sha conferido (`MARKETPLACE_OK ... installed,
#                        sha=`) e UPDATE 1.0 -> 1.1 com `hv1.marketplace.update`.
#   4. Regressao       : selftest 89/0, contrato do v1.8 e os gates do v1.9/v1.10 seguem verdes.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
ACE=roblox/tool/baits/test_wave_platform.luau
CPORT=${CPORT:-8798}
APORT=${APORT:-8794}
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
  ck "build-hvdr exit (cloud/analytics) " "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$HVDR" ] || { echo "FATAL: $HVDR ausente"; exit 2; }

# ------------------------------------------------------------------ 2. regressao
echo "== 2. regressao =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
ck "hv_dr reporta a versao do produto" "$("$HVDR" --version)" "hv_dr $(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)"
"$HOST" --status 2>&1 | grep -q "^marketplace"; ck "manifesto lista o marketplace" $? 0
ck "marketplace declara update" "$("$HOST" --status 2>&1 | grep -c '^marketplace.*9 funcs')" 1
FP=$("$HOST" --exec 'local ok = pcall(function() return Instance.new("ScreenGui") end) print("FAILPORT ok=" .. tostring(ok))' 2>&1)
echo "$FP" | grep -q "FAILPORT ok=false"; ck "Instance.new segue porta de falha (v1.8)" $? 0
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.9 (ponte) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  B9=$(bash roblox/tool/verify-bridge.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.9 segue verde" "$(echo "$B9" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.10 (orquestrador) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  BM=$(bash roblox/tool/verify-master.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.10 segue verde" "$(echo "$BM" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi

# ------------------------------------------------------------------ 3. bancada: origin + maquinas
echo "== 3. bancada (origin HTTP, 2 maquinas, eventos de analytics) =="
killport "$CPORT"
rm -rf "$HV/v111_origin"; mkdir -p "$HV/v111_origin"
( "$PY" roblox/tool/cloud_server.py "$CPORT" "$HV/v111_origin" >"$HV/v111_origin.log" 2>&1 & )
ORIGIN="http://127.0.0.1:$CPORT/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${ORIGIN}manifest.json" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "origin HTTP no ar" "${CODE:-000}" 200

SANDBOX="$HV/rbx-fs/platform"
rm -rf "$HV/rbx-fs/platform" "$HV/marketplace"
mkdir -p "$SANDBOX/a" "$SANDBOX/b"
printf '{"name":"w_alpha","primitives":[{"kind":"afk","interval":2,"action":"jump"}]}' > "$HV/v111_w1.json"
printf '{"name":"w_beta","primitives":[{"kind":"mirror","players":true,"hud":true}]}' > "$HV/v111_w2.json"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v111_w1.json" --out "$SANDBOX/a/w_alpha.luau" >/dev/null 2>&1
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v111_w2.json" --out "$SANDBOX/a/w_beta.luau" >/dev/null 2>&1
ck "maquina A tem 2 waves compostos" "$(ls "$SANDBOX/a"/*.luau 2>/dev/null | wc -l | tr -d ' ')" 2

EV="$HV/v111_events"; rm -rf "$EV"; mkdir -p "$EV"
for U in u1 u2 u3; do
  "$HOST" --exec "
hv1.telemetry.reset(); hv1.profiler.reset()
local js = '{\"name\":\"w_${U}\",\"primitives\":[{\"kind\":\"teleport\",\"target\":[0,100,0]},{\"kind\":\"afk\",\"interval\":1,\"action\":\"jump\"}]}'
local c = hv1.composer.load(js, 'w_${U}')
for f = 1, 5 do hv1.profiler.frame(); for i = 1, 8 do c:tick(0.016) end end
hv1.profiler.frame()
hv1.telemetry.publish('$EV/$U.json', '$U')
" >/dev/null 2>&1
done
ck "3 eventos de usuarios publicados" "$(ls "$EV"/*.json 2>/dev/null | wc -l | tr -d ' ')" 3

# config do ace (sandbox): caminhos + origin da rodada
{
  echo 'return {'
  echo "  origin = '${ORIGIN}',"
  echo "  mkt = '${ORIGIN}marketplace/',"
  echo "  a = 'C:/hv/rbx-fs/platform/a',"
  echo "  b = 'C:/hv/rbx-fs/platform/b',"
  echo "  a_rel = 'platform/a',"
  echo "  b_rel = 'platform/b',"
  echo "  events = 'C:/hv/v111_events',"
  echo '}'
} > "$HV/rbx-fs/platform_cfg.luau"

# ------------------------------------------------------------------ 4. CLI: hv_dr --cloud-sync
echo "== 4. Wave Cloud (CLI hv_dr --cloud-sync) =="
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "C:/hv/rbx-fs/platform/a" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded, integrity=OK"; ck "CLI sobe as 2 com integrity=OK" $? 0
echo "    $(echo "$OUT" | head -1)"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "C:/hv/rbx-fs/platform/b" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "CLOUD_SYNC: 0 waves uploaded, 2 wave downloaded, integrity=OK"; ck "maquina B baixa as 2" $? 0
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --cloud-sync --waves "C:/hv/rbx-fs/platform/b" --origin "$ORIGIN" 2>&1)
echo "$OUT" | grep -q "unchanged=2"; ck "2a passada do B: delta 0" $? 0

# ------------------------------------------------------------------ 5. CLI: hv_dr --analytics + dashboard
echo "== 5. Wave Analytics (CLI + dashboard web) =="
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --once --events "$EV" 2>&1)
echo "$OUT" | grep -qE "^ANALYTICS_OK: 3 users, 3 waves, avg_cpu=[0-9.]+ms/frame"; ck "ANALYTICS_OK (3 users, 3 waves)" $? 0
AVG=$(echo "$OUT" | sed -n 's/.*avg_cpu=\([0-9.]*\)ms.*/\1/p' | head -1)
ck "avg_cpu medido (> 0)" "$(awk -v a="${AVG:-0}" 'BEGIN{exit !(a>0)}' && echo sim)" sim
echo "    $(echo "$OUT" | head -1)"

killport "$APORT"
( MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --events "$EV" --serve "$APORT" >"$HV/v111_analytics.log" 2>&1 & )
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "http://127.0.0.1:$APORT/" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "dashboard responde 200 na URL" "${CODE:-000}" 200
curl -s -m 3 "http://127.0.0.1:$APORT/" > "$HV/v111_dash.html" 2>/dev/null
ck "dashboard tem titulo" "$(grep -c 'HV-1 Wave Analytics' "$HV/v111_dash.html")" 1
ck "dashboard mostra users_online" "$(grep -c 'users_online' "$HV/v111_dash.html")" 1
ck "dashboard mostra active_waves" "$(grep -c 'active_waves' "$HV/v111_dash.html")" 1
curl -s -m 3 "http://127.0.0.1:$APORT/analytics.json" > "$HV/v111_an.json" 2>/dev/null
ck "/analytics.json traz a agregacao (users)" "$(grep -c '"users": 3' "$HV/v111_an.json")" 1
ck "/analytics.json traz users_online" "$(grep -c '"users_online": 3' "$HV/v111_an.json")" 1
ck "/analytics.json traz active_waves" "$(grep -c '"active_waves": 3' "$HV/v111_an.json")" 1
ck "/analytics.json traz avg_cpu_ms" "$(grep -c '"avg_cpu_ms"' "$HV/v111_an.json")" 1
killport "$APORT"

# ------------------------------------------------------------------ 6. Ace v1.11 (cloud+analytics+marketplace)
echo "== 6. Ace v1.11 (test_wave_platform.luau) =="
# o origin e a maquina B voltam ao estado inicial: o sync do ACE tem de ser o que SOBE as 2 (o §4
# ja' subiu uma vez pela CLI, e sem reset o ACE mediria "unchanged=2" em vez de "uploaded=2").
rm -rf "$HV/v111_origin"/* "$SANDBOX/b" "$HV/marketplace"; mkdir -p "$SANDBOX/b"
AOUT="$HV/v111_ace.log"
HV1_MARKETPLACE_URL="${ORIGIN}marketplace/" "$HOST" --run "$ACE" > "$AOUT" 2>&1; ACE_RC=$?
ck "ace: exit 0" "$ACE_RC" 0
if [ "$ACE_RC" != 0 ]; then echo "    ultimas linhas do ace:"; tail -3 "$AOUT" | sed 's/^/      /'; fi
DONE=$(grep -o 'ACE DONE pass=[0-9]* fail=[0-9]*' "$AOUT" | head -1)
ck "ace: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "ace: pass >= 15" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 15 ] 2>/dev/null && echo sim)" sim
grep -q "CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded, integrity=OK" "$AOUT"; ck "ace: cloud subiu 2 com integrity=OK" $? 0
grep -q "ACE PASS cloud.mesmas_waves_nas_2_maquinas" "$AOUT"; ck "ace: mesmas waves nas 2 maquinas" $? 0
grep -q "ACE PASS cloud.delta_zero_na_2a" "$AOUT"; ck "ace: 2a passada com delta 0" $? 0
grep -qE "ACE ANALYTICS ANALYTICS: users=[0-9]+ waves=[0-9]+ avg_cpu=" "$AOUT"; ck "ace: HUD do analytics" $? 0
grep -q "ACE PASS analytics.hud_na_gui" "$AOUT"; ck "ace: HUD do analytics na GUI (heap)" $? 0
grep -qE "MARKETPLACE_OK: top_wave@1.0 installed, sha=[0-9a-f]{64}" "$AOUT"; ck "ace: MARKETPLACE_OK 1.0 installed, sha=" $? 0
grep -qE "MARKETPLACE_UPDATE: top_wave 1.0 -> 1.1" "$AOUT"; ck "ace: UPDATE 1.0 -> 1.1" $? 0
grep -q "ACE PASS mkt.update_sem_novidade" "$AOUT"; ck "ace: update sem novidade nao rebaixa" $? 0
grep -q "ACE PASS mkt.hub_lista_2_versoes" "$AOUT"; ck "ace: hub lista 2 versoes" $? 0
grep -E "^    |^ACE ACE|^ACE CFG" "$AOUT" | head -0
grep -E "^ACE (CLOUD_A|CLOUD_B|ANALYTICS|HUD|UPDATE)" "$AOUT" | sed 's/^/    /'
ck "ace: wave 1.1 instalado em disco" "$([ -s "$HV/marketplace/top_wave@1.1.luau" ] && echo sim)" sim
ck "ace: sidecar sha do instalado" "$([ -s "$HV/marketplace/top_wave@1.1.luau.sha256" ] && echo sim)" sim

killport "$CPORT"
echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
