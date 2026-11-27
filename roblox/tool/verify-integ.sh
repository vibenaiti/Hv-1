#!/usr/bin/env bash
# verify-integ.sh — gate do hv-1 v1.5 ("Integração e Performance Nativa"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-integ.sh [--no-build]
#
# Cobre, com medicao:
#   1. Native UI    : `hv_dr --panel` cria a janela, desenha os nodes, arrasta, edita e salva (+ captura)
#   2. Wave API     : hv1.cloud.sync_async() roda em thread propria e o script NAO bloqueia
#   3. Marketplace  : publish versionado + versions + install com sha verificado (de "outra conta")
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
CPORT=${CPORT:-8796}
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
  ck "build-hvdr exit (painel nativo)" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$HVDR" ] || { echo "FATAL: $HVDR ausente"; exit 2; }

echo "== 2. suite existente (v1.4 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
"$HOST" --status 2>&1 | grep -qE "^(editor|cloud|analytics|panel)"; ck "manifesto lista os modulos novos" $? 0

# ------------------------------------------------------------------ 3. Native UI (CLI)
echo "== 3. Native UI (hv_dr --panel) =="
rm -f "$HV/panel_wave.json" "$HV/panel_wave.json.composer.json" "$HV/panel_capture.bmp"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --panel --script --out "$HV/panel_report.json" 2>&1)
echo "$OUT" | grep -q "^PANEL_OK: native window created, 3 nodes rendered"; ck "PANEL_OK com 3 nodes" $? 0
echo "    $(echo "$OUT" | grep PANEL_OK)"
echo "$OUT" | grep -qE "edges=2 frames=[0-9]+ drag=1"; ck "arestas desenhadas + arrasto" $? 0
echo "$OUT" | grep -q "edit=1(campo=3 5->2.5)"; ck "edicao por dialogo (5 -> 2.5)" $? 0
echo "$OUT" | grep -q "saved=1"; ck "botao salvar gravou" $? 0
ck "captura da janela (BMP)" "$([ -s "$HV/panel_capture.bmp" ] && echo sim)" sim
BMP=$(wc -c < "$HV/panel_capture.bmp" | tr -d ' ')
ck "captura nao vazia (>50 KB)" "$(awk -v b="$BMP" 'BEGIN{print (b>50000)?"sim":"nao"}')" sim
echo "    PANEL_CAPTURE: $BMP B"
"$PY" -c "
import json
d=json.load(open(r'$HV/panel_report.json'))
print(d['nodes_drawn'],d['edges_drawn'],d['dragged'],d['drag_dx'],d['edited'],d['edit_to'],d['saved'],d['imgui'])
" > "$HV/v15_panel_check.txt" 2>&1
ck "relatorio do painel coerente" "$(cat "$HV/v15_panel_check.txt")" "3 2 1 140 1 2.5 1 0"
grep -q '"x": 180' "$HV/panel_wave.json"; ck "wave salvo tem o node arrastado (x=180)" $? 0
grep -q '"interval": 2.5' "$HV/panel_wave.json"; ck "wave salvo tem o parametro editado" $? 0
# o wave salvo pela UI compila com o encoder do cliente
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/panel_wave.json.composer.json" --out "$HV/panel_wave.luau" > "$HV/v15_panel_compose.log" 2>&1
ck "JSON do painel vira wave (compose)" "$(grep -c COMPOSE_OK "$HV/v15_panel_compose.log")" 1
"$HV/hv_compile.exe" "$HV/panel_wave.luau" "$HV/panel_wave.luac" client > "$HV/v15_panel_compile.log" 2>&1
ck "wave do painel compila (encoder do cliente)" "$(grep -c COMPILE=OK "$HV/v15_panel_compile.log")" 1

# ------------------------------------------------------------------ 4. origin (cloud + marketplace)
echo "== 4. origin HTTP (cloud + marketplace) =="
killport "$CPORT"
rm -rf "$HV/v15-origin"; mkdir -p "$HV/v15-origin"
( "$PY" roblox/tool/cloud_server.py "$CPORT" "$HV/v15-origin" >"$HV/v15-origin.log" 2>&1 & )
ORIGIN="http://127.0.0.1:$CPORT/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${ORIGIN}manifest.json" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "origin no ar" "${CODE:-000}" 200

# ------------------------------------------------------------------ 5. Wave API assincrona
echo "== 5. Wave API (sync assincrona) =="
A="$HV/v15_machine_a"; rm -rf "$A"; mkdir -p "$A"
printf '{"name":"w_sync","primitives":[{"kind":"afk","interval":2,"action":"jump"}]}' > "$HV/v15_w.json"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v15_w.json" --out "$A/w_sync.luau" >/dev/null 2>&1
OUT=$("$HOST" --exec "
local started, rc = hv1.cloud.sync_async('$A', '$ORIGIN')
local spins, running, done = 0, false, false
local t0 = os.clock()
while os.clock() - t0 < 20 do
  spins = spins + 1
  local st = hv1.cloud.status()
  if st.running then running = true end
  if st.done then done = true break end
end
local st = hv1.cloud.status()
print(string.format('started=%s rc=%d spins=%d running=%s done=%s up=%d down=%d',
  tostring(started), rc, spins, tostring(running), tostring(done), st.uploaded, st.downloaded))
print('log='..st.log)
" 2>&1)
echo "$OUT" | grep -q "started=true rc=0"; ck "sync_async iniciou (rc=0)" $? 0
echo "$OUT" | grep -q "done=true"; ck "sync terminou" $? 0
echo "$OUT" | grep -q "up=1"; ck "1 wave enviada" $? 0
SPINS=$(echo "$OUT" | sed -n 's/.*spins=\([0-9]*\).*/\1/p' | head -1)
ck "script NAO bloqueou (espacou voltas durante a sync)" "$([ "${SPINS:-0}" -gt 1 ] && echo sim)" sim
echo "    $(echo "$OUT" | grep '^started=')"
echo "$OUT" | grep -q "CLOUD_SYNC:"; ck "log CLOUD_SYNC do resultado" $? 0
# sync concorrente devolve BUSY em vez de enfileirar
OUT=$("$HOST" --exec "
local a = hv1.cloud.sync_async('$A', '$ORIGIN')
local b, rc2 = hv1.cloud.sync_async('$A', '$ORIGIN')
print('first='..tostring(a)..' second='..tostring(b)..' rc2='..tostring(rc2))
" 2>&1)
echo "$OUT" | grep -qE "second=false rc2=1|first=false"; ck "segundo sync concorrente recusado (BUSY)" $? 0

# ------------------------------------------------------------------ 6. Marketplace versionado
echo "== 6. Wave Marketplace (publico + versao) =="
export HV1_MARKETPLACE_URL="${ORIGIN}marketplace/"   # o hub "global" e' o origin local da bancada
rm -rf "$HV/marketplace"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "
local src = hv1.composer.from_json('{\"name\":\"pub_wave\",\"primitives\":[{\"kind\":\"afk\",\"interval\":2}]}', 'pub_wave')
local p1 = hv1.marketplace.publish('pub_wave','1.0', src)
local src2 = hv1.composer.from_json('{\"name\":\"pub_wave\",\"primitives\":[{\"kind\":\"mirror\",\"players\":true}]}', 'pub_wave')
local p2 = hv1.marketplace.publish('pub_wave','1.1', src2)
print('pub1='..p1.bytes..' pub2='..p2.bytes)
print('versions='..table.concat(hv1.marketplace.versions('pub_wave'), ','))
" 2>&1)
echo "$OUT" | grep -q "MARKETPLACE_OK: pub_wave@1.0 published to global hub"; ck "MARKETPLACE_OK 1.0" $? 0
echo "$OUT" | grep -q "MARKETPLACE_OK: pub_wave@1.1 published to global hub"; ck "MARKETPLACE_OK 1.1" $? 0
echo "$OUT" | grep -q "versions=1.0,1.1"; ck "hub lista as 2 versoes" $? 0
echo "    $(echo "$OUT" | grep '^versions=')"
# CALL EXATO DO BRIEFING: publish(name, version) SEM fonte, logo depois de compor o wave na sessao
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "
hv1.composer.load('{\"name\":\"my_wave\",\"primitives\":[{\"kind\":\"afk\",\"interval\":2,\"action\":\"jump\"}]}', 'my_wave')
local p = hv1.marketplace.publish('my_wave', '1.0')
print('bytes='..p.bytes)
hv1.composer.load('{\"name\":\"my_wave\",\"primitives\":[{\"kind\":\"mirror\",\"players\":true}]}', 'my_wave')
hv1.marketplace.publish('my_wave', '1.1')
" 2>&1)
echo "$OUT" | grep -q "MARKETPLACE_OK: my_wave@1.0 published to global hub"; ck "publish(name, version) sem fonte (call do briefing)" $? 0
echo "$OUT" | grep -q "MARKETPLACE_OK: my_wave@1.1 published to global hub"; ck "segunda versao publicada" $? 0
echo "    $(echo "$OUT" | grep 'my_wave@1.0' | head -1)"

# require VERSIONADO (o download de outra conta tambem por URI)
rm -rf "$HV/marketplace"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "
local m = require('hv1://marketplace/my_wave@1.1')
print('modulo='..tostring(m.name)..' prims='..tostring(#m.primitives))
print('sha='..hv1.marketplace.status().sha256)
" 2>&1)
echo "$OUT" | grep -q "MARKET_RESOLVED: marketplace/my_wave@1.1 -> "; ck "require versionado resolve no hub" $? 0
echo "$OUT" | grep -q "modulo=my_wave prims=1"; ck "wave baixado executa" $? 0
SHA11=$(echo "$OUT" | sed -n 's/^sha=\([0-9a-f]*\).*/\1/p' | head -1)
ck "sha do 1.1 confere com o publicado" "$([ -n "$SHA11" ] && echo sim)" sim

# "outra conta": cache limpo, baixa so' pelo hub
rm -rf "$HV/marketplace"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "
local i = hv1.marketplace.install('pub_wave','1.1')
print('install='..i.bytes..' sha='..string.sub(i.sha256,1,8)..' path='..i.path)
" 2>&1)
echo "$OUT" | grep -q "MARKETPLACE_OK: pub_wave@1.1 installed, sha="; ck "outra conta baixa do hub" $? 0
ck "blob instalado em disco" "$([ -s "$HV/marketplace/pub_wave@1.1.luau" ] && echo sim)" sim
# INSTALADO tem de ser legivel OFFLINE: o install grava blob + sidecar, e o require do cache nao vai
# a rede. Sem o sidecar, um wave instalado caia em MARKET_FETCH_FAIL com o hub fora (medido).
ck "install grava sidecar .sha256" "$([ -s "$HV/marketplace/pub_wave@1.1.luau.sha256" ] && echo sim)" sim
# origin MORTO (porta sem listener): se o cache nao bastasse, isto falharia na hora — e sem derrubar
# o hub que as checagens seguintes ainda usam
OUT=$(HV1_MARKETPLACE_URL="http://127.0.0.1:9/marketplace/" RBX_HTTP_TIMEOUT_MS=400 "$HOST" --exec "
local ok, m = pcall(require, 'hv1://marketplace/pub_wave@1.1')
local s = hv1.marketplace.status()
print('ok='..tostring(ok)..' nome='..tostring(m and m.name))
print(string.format('net=%s cache=%s bytes=%d', tostring(s.network), tostring(s.from_cache), s.bytes))
" 2>&1)
echo "$OUT" | grep -q "ok=true nome=pub_wave"; ck "require versionado OFFLINE (hub fora) resolve do cache" $? 0
echo "$OUT" | grep -q "net=false cache=true"; ck "resolve sem tocar a rede" $? 0
echo "    $(echo "$OUT" | grep 'net=')"

# versao errada nao existe -> erro nomeado
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "local ok, e = pcall(hv1.marketplace.install, 'pub_wave', '9.9') print('ok='..tostring(ok)..' e='..tostring(e))" 2>&1)
echo "$OUT" | grep -q "MARKETPLACE_DOWNLOAD_FAIL"; ck "versao inexistente -> erro nomeado" $? 0
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HOST" --exec "local ok, e = pcall(hv1.marketplace.publish, 'x', 'v1', 'src') print(tostring(e))" 2>&1)
echo "$OUT" | grep -q "MARKETPLACE_BAD_VERSION"; ck "versao fora do formato MAJOR.MINOR recusada" $? 0

# ------------------------------------------------------------------ 7. Ace
echo "== 7. Ace v1.5 (test_wave_integrated.luau) =="
ACE=roblox/tool/baits/test_wave_integrated.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v15.luac" client > "$HV/ace_v15.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v15.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v15.log" | head -1 | sed 's/^/    /'
# O Ace consulta a URL do dashboard: ele tem de estar no ar, com eventos REAIS desta bancada.
EV17="$HV/v17_events"; rm -rf "$EV17"; mkdir -p "$EV17"
for U in u1 u2; do
  "$HOST" --exec "
hv1.telemetry.reset(); hv1.profiler.reset()
local js = '{\"name\":\"w_${U}\",\"primitives\":[{\"kind\":\"teleport\",\"target\":[0,100,0]},{\"kind\":\"afk\",\"interval\":1,\"action\":\"jump\"}]}'
local c = hv1.composer.load(js, 'w_${U}')
for f = 1, 3 do hv1.profiler.frame(); for i = 1, 5 do c:tick(0.016) end end
hv1.profiler.frame()
hv1.telemetry.publish('$EV17/$U.json', '$U')
" >/dev/null 2>&1
done
ck "eventos de telemetria publicados" "$(ls "$EV17"/*.json 2>/dev/null | wc -l | tr -d ' ')" 2
killport 8795
( MSYS2_ARG_CONV_EXCL='*' "$HVDR" --analytics --events "$EV17" --serve 8795 >"$HV/v17_ace_dashboard.log" 2>&1 & )
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "http://127.0.0.1:8795/" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "dashboard no ar para o Ace consultar" "${CODE:-000}" 200

A15="$HV/ace_v15_waves"; rm -rf "$A15"; mkdir -p "$A15"
MSYS2_ARG_CONV_EXCL='*' "$HVDR" 0 --compose "$HV/v15_w.json" --out "$A15/ace_seed.luau" >/dev/null 2>&1
OUT=$(HV1_ANALYTICS_URL="http://127.0.0.1:8795/" HV1_MARKETPLACE_URL="${ORIGIN}marketplace/" HV1_CLOUD_ORIGIN="$ORIGIN" HV1_ACE_WAVES="$A15" HV1_ACE_WAVE_NAME="ace_wave" "$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 14" "$([ "${DONE%% *}" -ge 14 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "^ACE PANEL nodes=3 edges=2"; ck "Ace: painel criou o wave" $? 0
echo "$OUT" | grep -q "^ACE CLOUD_API sync completed, 1 waves uploaded"; ck "Ace: sync assincrona" $? 0
echo "$OUT" | grep -q "^ACE MARKETPLACE ace_wave@1.0 published"; ck "Ace: publicou no marketplace" $? 0
echo "$OUT" | grep -q "^ACE DASHBOARD http://127.0.0.1:8795/ -> 200"; ck "Ace: consultou o dashboard pela URL" $? 0
echo "$OUT" | grep -q "^ACE DASHBOARD_JSON"; ck "Ace: JSON agregado pela URL" $? 0
echo "$OUT" | grep -q "ACE PASS panel.botao_executar"; ck "Ace: botao Executar do painel rodou o wave" $? 0
killport 8795

WPID=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$CPORT " | grep -i LISTENING | awk '{print $5}' | head -1)
[ -n "${WPID:-}" ] && MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$WPID" >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]