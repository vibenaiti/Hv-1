#!/usr/bin/env bash
# verify-composer.sh — gate do hv-1 v1.2 ("Automação e Profundidade"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-composer.sh [--no-build]
#
# Cobre, com medicao:
#   1. Wave Composer    : JSON -> Luau autocontido (hv_dr --compose) + compilacao pelo encoder do cliente
#   2. Profiler         : HV_CPU medido no stress, custo por hook, e a regressao da contagem dupla
#   3. Community Hub    : hv1://community/<autor>/<wave> resolvido, verificado e cacheado por autor
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
PORT=${PORT:-8794}
STAGE="C:/hv/v12-hub"
CACHE="$HV/marketplace"
PASS=0; FAIL=0; SKIP=0

ck() {
  if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"
  else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi
}
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }
sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

# ------------------------------------------------------------------ 1. build
if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host + hv_dr) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-hvdr.bat" 2>&1); RC=$?
  ck "build-hvdr exit (hv_dr com --compose)" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$HVDR" ] || { echo "FATAL: $HVDR ausente"; exit 2; }

echo "== 2. suite existente (v1.1 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0

# ------------------------------------------------------------------ 3. composer (CLI)
echo "== 3. Wave Composer (JSON -> Luau) =="
WJSON="$HV/v12_wave.json"
cat > "$WJSON" <<'JSON'
{
  "name": "gate_wave",
  "primitives": [
    { "kind": "teleport", "target": [0, 100, 0], "lock": true },
    { "kind": "afk", "interval": 5, "action": "jump" },
    { "kind": "mirror", "players": true, "hud": true }
  ]
}
JSON
rm -f "$HV/v12_wave.json.luau" "$HV/v12_wave.out.luau"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$WJSON" --out "$HV/v12_wave.out.luau" 2>&1)
echo "$OUT" | grep -q "COMPOSE_OK: 3 primitives -> "; ck "COMPOSE_OK com 3 primitivas" $? 0
BYTES=$(echo "$OUT" | sed -n 's/.*-> \([0-9]*\)B Luau blob.*/\1/p' | head -1)
ck "blob gerado == tamanho do arquivo" "${BYTES:-0}" "$(wc -c < "$HV/v12_wave.out.luau" 2>/dev/null | tr -d ' ')"
echo "    $OUT"
"$HV/hv_compile.exe" "$HV/v12_wave.out.luau" "$HV/v12_wave.luac" client > "$HV/v12_compile.log" 2>&1
ck "blob do composer compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/v12_compile.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/v12_compile.log" | head -1 | sed 's/^/    /'
# sem pid: compor nao pode exigir alvo vivo
ck "compose sem pid nao falha" "$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$WJSON" --out "$HV/v12_wave.out.luau" 2>&1 | grep -c COMPOSE_OK)" 1

# erro de primitiva desconhecida -> nomeado, sem gerar arquivo
BAD="$HV/v12_bad.json"
printf '{"name":"bad","primitives":[{"kind":"flying"},{"kind":"teleport","target":[1,2]}]}' > "$BAD"
rm -f "$HV/v12_bad.json.luau"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$BAD" 2>&1)
echo "$OUT" | grep -q "COMPOSE_FAIL"; ck "primitiva invalida -> COMPOSE_FAIL" $? 0
echo "$OUT" | grep -q "kind\|target";  ck "COMPOSE_FAIL diz QUAL campo" $? 0
ck "primitiva invalida nao grava script" "$([ -f "$HV/v12_bad.json.luau" ] && echo existe || echo ausente)" ausente

# JSON truncado -> fail-closed
printf '{"name":"x","primitives":[{"kind":"afk"' > "$HV/v12_trunc.json"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v12_trunc.json" 2>&1)
echo "$OUT" | grep -q "COMPOSE_FAIL"; ck "JSON truncado -> COMPOSE_FAIL" $? 0

# ------------------------------------------------------------------ 4. hub local
echo "== 4. hub local (marketplace + community) =="
for k in 1 2 3 4 5; do
  OLD=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$PORT " | grep -i LISTENING | awk '{print $5}' | head -1)
  [ -z "${OLD:-}" ] && break
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$OLD" >/dev/null 2>&1
done
rm -rf "$STAGE"; mkdir -p "$STAGE"
cp -r roblox/tool/hub/marketplace "$STAGE/"
cp -r roblox/tool/hub/community "$STAGE/"
( cd "$STAGE" && "$PY" -m http.server "$PORT" --bind 127.0.0.1 >"$HV/v12-hub-server.log" 2>&1 & echo $! > "$HV/v12-hub.pid" )
URL="http://127.0.0.1:$PORT/marketplace/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${URL}top_waves.luau" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "hub responde 200" "${CODE:-000}" 200

# ------------------------------------------------------------------ 5. profiler
echo "== 5. Performance Profiler (HV_CPU) =="
rm -rf "$CACHE"
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
hv1.profiler.reset()
local worst, bad = 0, 0
for f = 1, 30 do
  hv1.profiler.frame()
  for i = 1, 100 do pcall(function() return i end) end
  local r = hv1.profiler.report()
  if r.cpu_ms > r.frame_ms * 1.05 then bad = bad + 1 end
  if r.cpu_ms > worst then worst = r.cpu_ms end
end
local rep = hv1.profiler.report()
print(string.format('cpu=%.3f frame=%.3f max=%.3f frames=%d bad=%d', rep.cpu_ms, rep.frame_ms, rep.cpu_ms_max, rep.frames, bad))
print('pcall_calls='..rep.hooks.pcall.calls)
print('hud='..hv1.profiler.hud())
print('hooks='..tostring(rep.hooks.pcall ~= nil and rep.hooks.xpcall ~= nil and rep.hooks.require ~= nil and rep.hooks.heartbeat ~= nil))
" 2>&1)
echo "$OUT" | grep -q "frames=30" ;                     ck "profiler fecha 30 frames" $? 0
echo "$OUT" | grep -q "pcall_calls=3000" ;              ck "pcall contado (100/frame x 30)" $? 0
echo "$OUT" | grep -q "bad=0" ;                         ck "cpu_ms <= frame_ms (sem contagem dupla)" $? 0
echo "$OUT" | grep -qE "hud=HV_CPU: [0-9]+\.[0-9]{2}ms/frame" ; ck "HUD no formato HV_CPU: X.XXms/frame" $? 0
echo "$OUT" | grep -q "hooks=true" ;                    ck "relatorio traz os 4 hooks" $? 0
echo "    $(echo "$OUT" | grep '^cpu=')"

# ------------------------------------------------------------------ 6. community hub
echo "== 6. Community Hub (hv1://community/<autor>/<wave>) =="
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://community/top_developer/ultimate_afk')
print('name='..m.name..' author='..m.author..' ver='..m.version)
print(m.run(3))
local s = hv1.marketplace.status()
print('net='..tostring(s.network)..' bytes='..s.bytes..' path='..s.path)
" 2>&1)
echo "$OUT" | grep -q "MARKET_RESOLVED: community/top_developer/ultimate_afk -> "; ck "log MARKET_RESOLVED" $? 0
echo "$OUT" | grep -q "name=ultimate_afk author=top_developer"; ck "modulo da comunidade executado" $? 0
echo "$OUT" | grep -q "net=true"; ck "primeira carga baixa do hub da comunidade" $? 0
ck "cache por autor em disco" "$([ -f "$CACHE/community/top_developer/ultimate_afk.luau" ] && echo sim)" sim
ck "sha do cache == publicado" "$(sha "$CACHE/community/top_developer/ultimate_afk.luau")" \
   "$(tr -d '\r\n' < roblox/tool/hub/community/top_developer/ultimate_afk.luau.sha256)"
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://community/top_developer/ultimate_afk')
local m2 = require('hv1://community/top_developer/ultimate_afk')
print('net='..tostring(hv1.marketplace.status().network)..' same='..tostring(m2==m))
" 2>&1)
echo "$OUT" | grep -q "net=false same=true"; ck "segunda carga sem rede (cache de VM)" $? 0
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "require('hv1://community/sem_autor')" 2>&1)
echo "$OUT" | grep -q "MARKET_BAD_SPEC"; ck "community sem autor -> MARKET_BAD_SPEC" $? 0

# ------------------------------------------------------------------ 7. Ace
echo "== 7. Ace v1.2 (test_wave_composer.luau) =="
ACE=roblox/tool/baits/test_wave_composer.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v12.luac" client > "$HV/ace_v12.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v12.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v12.log" | head -1 | sed 's/^/    /'
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 16" "$([ "${DONE%% *}" -ge 16 ] 2>/dev/null && echo sim)" sim
CPU=$(echo "$OUT" | sed -n 's/.*ACE HV_CPU=\([0-9.]*\)ms.*/\1/p' | head -1)
ck "Ace: HV_CPU medido e < 2ms" "$(awk -v c="${CPU:-99}" 'BEGIN{print (c<2.0)?"sim":"nao"}')" sim
echo "    HV_CPU=${CPU:-?}ms/frame"
ck "Ace: 100 operacoes/frame no stress" "$(echo "$OUT" | grep -c 'ACE STRESS n=100')" 1

# ------------------------------------------------------------------ 8. encerra hub
WPID=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$PORT " | grep -i LISTENING | awk '{print $5}' | head -1)
[ -n "${WPID:-}" ] && MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$WPID" >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]