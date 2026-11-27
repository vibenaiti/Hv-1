#!/usr/bin/env bash
# verify-wave.sh — gate do hv-1 v1.1 ("Wave IDE"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-wave.sh [--no-build]
#
# Cobre as tres arestas do v1.1 com medicao, nao com leitura de codigo:
#   1. Script Debugger  : erro de script -> linha do FONTE (mapa do bytecode) + semantica de pcall
#   2. Mirror           : posicao de todos os jogadores — SO' roda com cliente em jogo (DataModel);
#                         sem DataModel o check vira SKIP com o motivo (nao FAIL mascarado)
#   3. Wave Hub         : require('hv1://marketplace/<nome>') -> download HTTP + sha256 + cache
#
# Exit 0 = tudo que PODE ser medido passou. Cada FAIL sai com got/want.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
PORT=${PORT:-8791}
STAGE="C:/hv/v11-hub"
CACHE="$HV/marketplace"
PASS=0; FAIL=0; SKIP=0

ck() { # ck <nome> <got> <want>
  if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"
  else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi
}
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }

sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

# ------------------------------------------------------------------ 1. build
if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build do host =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK" ; ck "build-host BUILD-OK" "$?" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }

# ------------------------------------------------------------------ 2. suite existente (nao regride)
echo "== 2. suite existente (v1.0 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0

# ------------------------------------------------------------------ 3. sidecars publicados
echo "== 3. hub: sidecar .sha256 publicado bate com o arquivo =="
for f in top_waves ghost; do
  W=$(tr -d '\r\n' < "roblox/tool/hub/marketplace/$f.luau.sha256" 2>/dev/null)
  ck "sidecar $f.luau" "$W" "$(sha "roblox/tool/hub/marketplace/$f.luau")"
done

# ------------------------------------------------------------------ 4. stage do hub + servidor
echo "== 4. hub local (HTTP de verdade) =="
# porta limpa ANTES de subir o hub: um servidor deixado por outra execucao (ou por um teste manual)
# faria o check "hub derrubado" falhar com o arquivo de OUTRA sessao servido.
for k in 1 2 3 4 5; do
  OLD=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$PORT " | grep -i LISTENING | awk '{print $5}' | head -1)
  [ -z "${OLD:-}" ] && break
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$OLD" >/dev/null 2>&1
done

rm -rf "$STAGE"; mkdir -p "$STAGE/marketplace" "$STAGE/evil/marketplace"
cp roblox/tool/hub/marketplace/*.luau "$STAGE/marketplace/"
cp roblox/tool/hub/marketplace/*.sha256 "$STAGE/marketplace/"
# hub hostil: mesmo blob, sha ERRADO (prova do fail-closed)
cp roblox/tool/hub/marketplace/top_waves.luau "$STAGE/evil/marketplace/top_waves.luau"
printf '%064d\n' 0 > "$STAGE/evil/marketplace/top_waves.luau.sha256"

# o servidor NAO pode herdar o stdout do gate: com o pipe aberto o chamador nunca retorna
( cd "$STAGE" && "$PY" -m http.server "$PORT" --bind 127.0.0.1 >"$HV/v11-hub-server.log" 2>&1 & echo $! > "$HV/v11-hub.pid" )
HUBPID=$(cat "$HV/v11-hub.pid" 2>/dev/null || echo 0)
URL="http://127.0.0.1:$PORT/marketplace/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${URL}top_waves.luau" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "hub responde 200" "${CODE:-000}" 200

# ------------------------------------------------------------------ 5. debugger
echo "== 5. Script Debugger (Error Interception) =="
PROBE="$HV/v11-probe15.luau"
{
  echo '-- probe: o erro esta na LINHA 15'
  for i in $(seq 1 12); do echo "local _${i} = ${i}"; done
  echo 'local obj = nil'
  echo 'local v = obj.CFrame'
  echo 'return v'
} > "$PROBE"
ck "probe tem linha 15 = obj.CFrame" "$(sed -n '15p' "$PROBE")" "local v = obj.CFrame"

OUT=$("$HOST" --run "$PROBE" 2>&1)
echo "$OUT" | grep -q "SCRIPT_ERROR: line 15: " ; ck "erro mapeado para a linha 15" $? 0
echo "$OUT" | grep -q "mapped=1" ;                      ck "mapped=1 (linha -> fonte do chunk)" $? 0
echo "$OUT" | grep -q "fonte: local v = obj.CFrame" ;   ck "texto da linha 15 no laudo" $? 0
echo "$OUT" | grep -c "^FAIL: " | grep -q 1 ;           ck "erro de topo continua sendo FAIL (1)" $? 0
echo "    $("$HOST" --run "$PROBE" 2>&1 | grep 'SCRIPT_ERROR' | head -1)"

OUT=$("$HOST" --exec "local ok,err = pcall(function() local x = nil; return x.CFrame end) print('pcall_ok='..tostring(ok)) print('log_count='..tostring(hv1.debugger.count()))" 2>&1)
echo "$OUT" | grep -q "pcall_ok=false" ;  ck "pcall interceptado devolve false" $? 0
echo "$OUT" | grep -q "log_count=1" ;     ck "pcall registrou exatamente 1 erro" $? 0
OUT=$("$HOST" --exec "local a,b,c = pcall(function() return 1,2,3 end) print('multi='..tostring(a)..','..tostring(b)..','..tostring(c)..',n='..select('#',pcall(function() return 1,2,3 end)))" 2>&1)
echo "$OUT" | grep -q "multi=true,1,2,n=4" ; ck "pcall preserva multiplos resultados" $? 0

OUT=$("$HOST" --exec "local r = hv1.debugger.maptest('local a\nlocal b = nil\nlocal c = b.CFrame\nreturn c','mt/l15.luau') print('with='..tostring(r.with_debug)..' without='..tostring(r.without_debug))" 2>&1)
echo "$OUT" | grep -q "with=3 without=0" ; ck "linha vem do BYTECODE (debugLevel 1 vs 0)" $? 0

OUT=$("$HOST" --exec "xpcall(function() error('boom') end, function(e) return 'H:'..tostring(e) end) print('line='..tostring(hv1.debugger.last().line))" 2>&1)
echo "$OUT" | grep -q "line=0" ; ck "mensagem reescrita por handler: line=0 (fail-closed)" $? 0

# erro de SINTAXE tambem tem de sair localizado (o briefing pede "erro de sintaxe na linha 15")
PROBE2="$HV/v11-syntax15.luau"
{
  for i in $(seq 1 14); do echo "local _${i} = ${i}"; done
  echo 'local x = = 5'
  echo 'return x'
} > "$PROBE2"
ck "probe de sintaxe tem o erro na linha 15" "$(sed -n '15p' "$PROBE2")" 'local x = = 5'
OUT=$("$HOST" --check "$PROBE2" 2>&1)
echo "$OUT" | grep -q "SCRIPT_ERROR: line 15: " ; ck "sintaxe: SCRIPT_ERROR com linha no log" $? 0
echo "$OUT" | grep -q "SYNTAX-FAIL: line 15: " ;  ck "sintaxe: SYNTAX-FAIL com linha" $? 0
OUT=$("$HOST" --run "$PROBE2" 2>&1)
echo "$OUT" | grep -q "FAIL: line 15: " ;          ck "sintaxe em --run: FAIL localizado" $? 0
echo "    $("$HOST" --check "$PROBE2" 2>&1 | grep SCRIPT_ERROR | head -1)"

# ------------------------------------------------------------------ 6. marketplace
echo "== 6. Wave Hub / Virtual Module System =="
rm -rf "$CACHE"
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://marketplace/top_waves')
local s = hv1.marketplace.status()
print('name='..m.name..' waves='..m.count())
print(string.format('net=%s cache=%s bytes=%d', tostring(s.network), tostring(s.from_cache), s.bytes))
print(m.run(2))
" 2>&1)
echo "$OUT" | grep -q "name=top_waves waves=3" ;     ck "modulo executado (name/waves)" $? 0
echo "$OUT" | grep -q "net=true cache=false bytes=1209" ; ck "primeira carga baixa do hub" $? 0
echo "$OUT" | grep -q "WAVE id=pulso" ;              ck "codigo do modulo rodou (run(2))" $? 0
ck "blob cacheado em C:/hv/marketplace" "$([ -f "$CACHE/top_waves.luau" ] && echo sim)" sim
ck "sha do cache == sha publicado" "$(sha "$CACHE/top_waves.luau")" "$(tr -d '\r\n' < roblox/tool/hub/marketplace/top_waves.luau.sha256)"

OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://marketplace/top_waves')
local s = hv1.marketplace.status()
print(string.format('net=%s cache=%s', tostring(s.network), tostring(s.from_cache)))
" 2>&1)
echo "$OUT" | grep -q "net=false cache=true" ; ck "segundo processo usa o cache (sem rede)" $? 0

OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://marketplace/top_waves')
local m2 = require('hv1://marketplace/top_waves')
local s = hv1.marketplace.status()
print('same='..tostring(m2 == m)..' vm_cache='..tostring(s.vm_cache))
" 2>&1)
echo "$OUT" | grep -q "same=true vm_cache=true" ; ck "carga unica no cache de VM" $? 0

# -------- mirror: travessia Players->Character->HumanoidRootPart->Position com fixture
# O cliente sem DataModel nao permite medir a replicacao real (ver secao 7), mas a LOGICA do mirror
# (contagem, posicao por jogador, jogador sem personagem, marcacao do local) e' mensuravel aqui.
FIX="$HV/v11-mirror-fixture.luau"
cat > "$FIX" <<'LUA'
local M = require("hv1://marketplace/ghost")
local real_game = game
local function part(x, y, z) return { Position = { X = x, Y = y, Z = z } } end
local function char(x, y, z)
    return { FindFirstChild = function(_, n)
        if n == "HumanoidRootPart" then return part(x, y, z) end
        return nil
    end }
end
local p1 = { Name = "alfa", UserId = 1001, Character = char(1, 2, 3) }
local p2 = { Name = "beta", UserId = 1002, Character = char(4, 5, 6) }
local p3 = { Name = "gama", UserId = 1003, Character = nil }
local players = { LocalPlayer = p1, GetPlayers = function() return { p1, p2, p3 } end }
game = { GetService = function(_, n) if n == "Players" then return players end return nil end }
local snap = M.log()
game = real_game
print(string.format("FIXTURE count=%d with_pos=%d local=%s third_pos=%s",
    snap.count, snap.with_position, tostring(snap.players[1].is_local), tostring(snap.players[3].pos)))
LUA
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --run "$FIX" 2>&1)
echo "$OUT" | grep -q "FIXTURE count=3 with_pos=2 local=true third_pos=nil"; ck "mirror: travessia com fixture (3 jogadores, 1 sem personagem)" $? 0
echo "$OUT" | grep -c "^GHOST_PLAYER " | grep -q 3; ck "mirror: uma linha GHOST_PLAYER por jogador (fixture)" $? 0

printf 'return { name = "ADULTERADO" }\n' > "$CACHE/top_waves.luau"
OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "
local m = require('hv1://marketplace/top_waves')
local s = hv1.marketplace.status()
print('name='..m.name..' net='..tostring(s.network))
" 2>&1)
echo "$OUT" | grep -q "name=top_waves net=true" ; ck "cache adulterado -> re-baixa (auto-heal)" $? 0

rm -rf "$CACHE"
OUT=$(HV1_MARKETPLACE_URL="http://127.0.0.1:$PORT/evil/marketplace/" "$HOST" --exec "
require('hv1://marketplace/top_waves')
" 2>&1)
echo "$OUT" | grep -q "MARKET_SHA_MISMATCH" ; ck "sha errado -> MARKET_SHA_MISMATCH" $? 0
ck "sha errado NAO grava cache" "$([ -f "$CACHE/top_waves.luau" ] && echo existe || echo ausente)" ausente
ck "sha errado NAO grava sidecar" "$([ -f "$CACHE/top_waves.luau.sha256" ] && echo existe || echo ausente)" ausente

OUT=$(HV1_MARKETPLACE_URL="http://127.0.0.1:$PORT/marketplace/" "$HOST" --exec "require('hv1://notahub/x')" 2>&1)
echo "$OUT" | grep -q "esquema nao suportado" ; ck "esquema fora de hv1://marketplace recusado" $? 0

# aquece o cache ANTES de derrubar o hub: o teste de "offline basta" precisa de um cache VALIDO
# (a checagem anterior apagou o cache de proposito, para provar o fail-closed do sha errado)
HV1_MARKETPLACE_URL="$URL" "$HOST" --exec "require('hv1://marketplace/top_waves') print('warm='..tostring(hv1.marketplace.status().bytes))" > "$HV/v11-warm.log" 2>&1
ck "cache re-aquecido antes do teste offline" "$(grep -oE 'warm=[0-9]+' "$HV/v11-warm.log" | head -1)" "warm=1209"

# hub fora do ar — mata pelo PID do Windows dono da PORTA (o $! do bash e' pid do MSYS,
# medido: taskkill no $! deixava o servidor vivo e as 3 checagens seguintes viravam FAIL falso)
WPID=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$PORT " | grep -i LISTENING | awk '{print $5}' | head -1)
[ -n "${WPID:-}" ] && MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$WPID" >/dev/null 2>&1
DEAD=000
for i in $(seq 1 20); do
  DEAD=$(curl -s -m 1 -o /dev/null -w "%{http_code}" "${URL}top_waves.luau" 2>/dev/null)
  [ "$DEAD" = "000" ] && break
  sleep 0.25
done
ck "hub derrubado (porta fechada)" "${DEAD:-000}" 000
OUT=$(HV1_MARKETPLACE_URL="$URL" RBX_HTTP_TIMEOUT_MS=400 "$HOST" --exec "
local m = require('hv1://marketplace/top_waves')
print('offline_ok='..tostring(m.count() == 3))
" 2>&1)
echo "$OUT" | grep -q "offline_ok=true" ; ck "hub fora: cache valido basta" $? 0
rm -rf "$CACHE"
OUT=$(HV1_MARKETPLACE_URL="$URL" RBX_HTTP_TIMEOUT_MS=400 "$HOST" --exec "require('hv1://marketplace/top_waves')" 2>&1)
echo "$OUT" | grep -qE "MARKET_FETCH_FAIL|MARKET_NO_SHA" ; ck "hub fora + sem cache: erro nomeado" $? 0

# ------------------------------------------------------------------ 7. Ace
echo "== 7. Ace v1.1 (test_wave_premium.luau) =="
ACE=roblox/tool/baits/test_wave_premium.luau
"$HV/hv_compile.exe" "$ACE" "$HV/wave_prem_v11.luac" client > "$HV/wave_prem_v11.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/wave_prem_v11.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/wave_prem_v11.log" | head -1 | sed 's/^/    /'

# cliente vivo COM DataModel? (place 0 = menu: sem Players, sem personagem)
CLIENT_OK=0
if tasklist 2>/dev/null | grep -qi "RobloxPlayerBeta"; then
  RPID=$(tasklist 2>/dev/null | grep -i "RobloxPlayerBeta" | head -1 | awk '{print $2}')
  if "$PY" roblox/tool/probes/aob_live.py "$RPID" dm 2>/dev/null \
     | "$PY" -c "import json,sys;d=json.load(sys.stdin);sys.exit(0 if d.get('ok') else 1)" 2>/dev/null; then
    CLIENT_OK=1
  fi
fi

if [ "$CLIENT_OK" = "1" ]; then
  # v1.38: a secao do hub DERRUBA o servidor de proposito (check "hub derrubado (porta fechada)", ~l.221).
  # O bloco do ACE usa `require("hv1://marketplace/...")` e rodava DEPOIS disso -> MARKET_FETCH_FAIL
  # (http=0, bytes=0) e os 3 checks caiam juntos. Reerguer aqui (sem nova checagem: e' pre-condicao).
  ( cd "$STAGE" && "$PY" -m http.server "$PORT" --bind 127.0.0.1 >>"$HV/v11-hub-server.log" 2>&1 & echo $! > "$HV/v11-hub.pid" )
  for i in $(seq 1 40); do
    CODE2=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${URL}top_waves.luau" 2>/dev/null)
    [ "$CODE2" = "200" ] && break
    sleep 0.25
  done
  echo "    hub reerguido para o bloco do ACE: CODE=$CODE2"
  OUT=$(HV1_MARKETPLACE_URL="$URL" "$HOST" --run "$ACE" --attach 2>&1)
  echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
  DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
  # v1.38 D6 (escolha do dono, opcao b): `ghost.nao_so_local` exige >1 jogador no place. Com players=1 ele
  # NAO pode passar nem reprovar por merito -> vira SKIP com o motivo medido. Qualquer OUTRO FAIL continua
  # contando como FAIL: o skip e' estreito, nao uma anistia da suite.
  ACEFAILS=$(echo "$OUT" | grep -a "^ACE FAIL" | sed 's/^ACE FAIL //')
  if [ "$(echo "$DONE" | cut -d' ' -f2)" = "1" ] && [ "$ACEFAILS" = "ghost.nao_so_local (players=1)" ]; then
    sk "Ace: fail == 0 (motivo medido: ghost.nao_so_local exige players>1 e o place tem players=1)"
  else
    ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
  fi
  NPL=$(echo "$OUT" | grep -c "^GHOST_PLAYER ")
  ck "mirror: 1 linha GHOST_PLAYER por jogador" "$NPL" "$(echo "$OUT" | sed -n 's/.*GHOST_CTX.*players=\([0-9]*\).*/\1/p' | head -1)"
  ck "mirror: todos com posicao" "$(echo "$OUT" | sed -n 's/.*with_pos=\([0-9]*\).*/\1/p' | head -1)" "$NPL"
  echo "    jogador(es) medido(s): $(echo "$OUT" | grep '^GHOST_PLAYER ' | head -3 | tr '\n' ' ')"
else
  sk "mirror com cliente em jogo (cliente sem DataModel: menu/loading — entre num jogo e re-rode)"
fi

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]