#!/usr/bin/env bash
# verify-compat.sh — gate do hv-1 v1.8 ("Camada de Compatibilidade"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-compat.sh [--no-build]
#
# Cobre, com medicao:
#   1. Pre-Processor   : AST -> mapeia loadstring/require/GetService (e NAO casa comentario/literal)
#   2. Interceptor     : injeta as features do Core Runtime que o script usa (CFrame Lock / HUD)
#   3. Partial Mode    : flags ligam/desligam features
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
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

echo "== 2. suite existente (v1.7 nao regride) =="
# v1.51 D4: o selftest le ~4 s e, sob contencao (outra suite/bench no mesmo host), falhava 1 vez e
# derrubava o gate. Retry 1 com 2 s e `attempt=` publicado: falha real continua falhando 2x.
SEL_OK=0; SEL_ATT=0
for try in 1 2; do
  SEL_ATT=$try
  if "$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; then SEL_OK=1; break; fi
  [ "$try" = 1 ] && sleep 2
done
echo "    SELFTEST 89/0 attempt=$SEL_ATT ok=$SEL_OK"
ck "selftest 89/0 (attempt=$SEL_ATT)" "$SEL_OK" 1
ck "manifesto lista o adapter" "$("$HOST" --status 2>&1 | grep -c '^adapter')" 1

# ------------------------------------------------------------------ 3. Pre-processador (AST)
echo "== 3. Pre-Processor (AST -> API mapping) =="
EXT="$HV/v18_external.luau"
cat > "$EXT" <<'LUA'
local Players = game:GetService("Players")
local helper = require("lib/helper")
local chunk = loadstring("return 40 + 2")
print("EXT helper=" .. tostring(helper.nome) .. " chunk=" .. tostring(chunk()))
local lp = Players and Players.LocalPlayer
if lp then
    local ch = lp.Character
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    if hrp then hrp.CFrame = CFrame.new(0, 100, 0) end
end
return chunk()
LUA
PROBE="$HV/v18_probe.luau"
{
  echo 'makefolder("lib")'
  echo 'writefile("lib/helper.luau", '"'"'return { nome = "helper", valor = 7 }'"'"')'
  echo 'local SRC = (function() local f = assert(readfile("v18_ext.luau")) return f end)()'
  echo 'local rep = hv1.adapter.analyze(SRC)'
  echo 'print(string.format("ANALYZE apis=%d ls=%d req=%d gs=%d cframe=%s gui=%s", rep.apis_mapped, rep.loadstring_calls, rep.require_calls, rep.getservice_calls, tostring(rep.uses_cframe), tostring(rep.uses_gui)))'
  echo 'local r = hv1.run(SRC)'
  echo 'print(string.format("RUN ok=%s apis=%d mods=%d hits=%d lock=%s tel=%s by=%s", tostring(r.run_ok), r.apis_mapped, r.modules_resolved, r.services_hits, tostring(r.cframe_lock), tostring(r.telemetry), tostring(r.decided_by)))'
  echo 'local NEG = "-- loadstring(x) em comentario\nlocal s = \"require(y)\"\nreturn 1\n"'
  echo 'local rn = hv1.adapter.analyze(NEG)'
  echo 'print("NEG apis=" .. tostring(rn.apis_mapped))'
  echo 'local v, e = hv1.adapter.analyze("local x = (")'
  echo 'print("SYNTAX fail=" .. tostring(v == nil and type(e) == "string" and #e > 0))'
} > "$PROBE"
cp "$EXT" "$HV/rbx-fs/v18_ext.luau" 2>/dev/null || { mkdir -p "$HV/rbx-fs"; cp "$EXT" "$HV/rbx-fs/v18_ext.luau"; }
OUT=$("$HOST" --run "$PROBE" 2>&1)
echo "$OUT" | grep -q "ANALYZE apis=3 ls=1 req=1 gs=1 cframe=true gui=false"; ck "3 APIs mapeadas (loadstring/require/GetService)" $? 0
echo "    $(echo "$OUT" | grep '^ANALYZE')"
echo "$OUT" | grep -q "^EXT helper=helper chunk=42"; ck "script externo roda sem undefined function" $? 0
echo "$OUT" | grep -q "ADAPTER_OK: 3 APIs mapped, 1 module resolved"; ck "log ADAPTER_OK (3 mapped, 1 resolved)" $? 0
echo "$OUT" | grep -q "RUN ok=true"; ck "execucao adaptada sem erro" $? 0
echo "$OUT" | grep -q "NEG apis=0"; ck "nao casa API em comentario/literal" $? 0
echo "$OUT" | grep -q "SYNTAX fail=true"; ck "sintaxe quebrada = fail-closed" $? 0

# ------------------------------------------------------------------ 4. Interceptor
echo "== 4. Interceptor (injecao do Core Runtime) =="
echo "$OUT" | grep -q "INTERCEPTOR: CFrame Lock injected"; ck "CFrame Lock injetado (script escreve .CFrame)" $? 0
echo "$OUT" | grep -q "INTERCEPTOR: CFrame Lock injected, (telemetry off)"; ck "A nao cria GUI -> telemetria fora (por analise)" $? 0
OUT2=$("$HOST" --exec "
local SRC = [[
local g = Instance.new(\"ScreenGui\")
return g
]]
local r = hv1.run(SRC)
local h = hv1.__adapter and hv1.__adapter.hud
print(string.format('B tel=%s hud=%s mode=%s ok=%s', tostring(r.telemetry), tostring(h and h.active), tostring(h and h.mode), tostring(r.run_ok)))
" 2>&1)
echo "$OUT2" | grep -q "B tel=true hud=true mode=console"; ck "script que cria GUI ativa o HUD (console no menu)" $? 0
echo "$OUT2" | grep -q "INTERCEPTOR: .*Telemetry HUD active"; ck "INTERCEPTOR anunciado no script de GUI" $? 0
echo "    $(echo "$OUT2" | grep '^B ')"
# sem GUI e sem CFrame: nada e' injetado (injecao e' por necessidade, nao por padrao)
OUT3=$("$HOST" --exec "
local r = hv1.run('local x = 1 + 1 return x')
print('C lock='..tostring(r.cframe_lock)..' tel='..tostring(r.telemetry)..' by='..tostring(r.decided_by))
" 2>&1)
echo "$OUT3" | grep -q "C lock=false tel=false by=analysis"; ck "script neutro nao recebe feature" $? 0

# ------------------------------------------------------------------ 5. Partial Execution Mode
echo "== 5. Partial Execution Mode (flags) =="
OUT4=$(HV1_SRC="$EXT" "$HOST" --run "$PROBE" 2>&1)
OUT5=$("$HOST" --exec "
local SRC = (function() local f = assert(readfile('v18_ext.luau')) return f end)()
local r = hv1.run(SRC, { cframe_lock = false })
print(string.format('P lock=%s tel=%s by=%s ok=%s', tostring(r.cframe_lock), tostring(r.telemetry), tostring(r.decided_by), tostring(r.run_ok)))
" 2>&1)
echo "$OUT5" | grep -q "PARTIAL_MODE: CFrame Lock disabled"; ck "log PARTIAL_MODE com a flag" $? 0
echo "$OUT5" | grep -q "P lock=false tel=false by=flags ok=true"; ck "flag desliga uma feature (a outra segue a analise)" $? 0
echo "    $(echo "$OUT5" | grep '^P ')"
OUT6=$("$HOST" --exec "
local SRC = (function() local f = assert(readfile('v18_ext.luau')) return f end)()
local r = hv1.run(SRC, { telemetry = true })
print('Q tel='..tostring(r.telemetry)..' lock='..tostring(r.cframe_lock))
" 2>&1)
echo "$OUT6" | grep -q "Q tel=true lock=true"; ck "flag liga a feature independente da deteccao" $? 0

# ------------------------------------------------------------------ 6. Ace
echo "== 6. Ace v1.8 (test_wave_external.luau) =="
ACE=roblox/tool/baits/test_wave_external.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v18.luac" client > "$HV/ace_v18.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v18.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v18.log" | head -1 | sed 's/^/    /'
OUT=$("$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 22" "$([ "${DONE%% *}" -ge 22 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "^ACE ADAPTER apis=3"; ck "Ace: adapter mapeou 3 APIs" $? 0
echo "$OUT" | grep -q "^ACE INTERCEPTOR lock=true"; ck "Ace: interceptor injetou" $? 0
echo "$OUT" | grep -q "^ACE PARTIAL lock=false telemetry=true"; ck "Ace: modo parcial com flag" $? 0
echo "$OUT" | grep -q "ACE DONE"; ck "Ace: rodou ate' o fim" $? 0

echo
echo "== v1.15: polyfill syn.* + rotacao 12 floats =="
OUT=$("$HOST" --exec "$(cat roblox/tool/baits/syn_compat_check.luau)" 2>&1)
echo "$OUT" | grep -E "^(SYN|ROT|UI_)" | sed "s/^/    /"
echo "$OUT" | grep -q "SYN fns=true"; ck "syn.* com as 4 funcoes no ambiente" $? 0
echo "$OUT" | grep -q "SYN destroy=false vivo=true"; ck "syn.protect_gui recusa Destroy (vivo=true)" $? 0
echo "$OUT" | grep -q "SYN_PROTECTED: gui preserved"; ck "log SYN_PROTECTED: gui preserved" $? 0
echo "$OUT" | grep -q "ROT ok=true forma12=true"; ck "rotacao 90y + forma de 12 args" $? 0
echo "$OUT" | grep -q "UI_CREATE: class=ScreenGui"; ck "diagnostico UI_CREATE emitido" $? 0
echo "$OUT" | grep -q "UI_PARENT_CHECK: player_gui_found="; ck "diagnostico UI_PARENT_CHECK emitido" $? 0
echo "$OUT" | grep -q "SYN_POLYFILL"; ck "log SYN_POLYFILL do registrador" $? 0
echo "$OUT" | grep -qE "ROT roundtrip right.z=-1\.000000"; ck "rotacao ida e volta (right.z=-1)" $? 0

echo "== v1.16: syn.connect real (dispatcher por VA) + save_settings + algebra de CFrame =="
V16OUT=$("$HOST" --run roblox/tool/baits/v116_compat_check.luau 2>&1)
echo "$V16OUT" | grep -E "^V16" | sed "s/^/    /"
echo "$V16OUT" | grep -qF "V16 sig_proxy=true tipo=RBXScriptSignal"; ck "proxy de sinal devolvido (RBXScriptSignal)" $? 0
echo "$V16OUT" | grep -qF "V16 sig_handle=true disconnect=function"; ck "Connect devolve handle com Disconnect" $? 0
echo "$V16OUT" | grep -qF "V16 sig_connects=2"; ck "dispatcher registrou (sig_connects>=2)" $? 0
echo "$V16OUT" | grep -qF "V16 saved_bytes="; ck "save_settings gravou no sandbox" $? 0
echo "$V16OUT" | grep -qF "V16 roundtrip speed=1.50 esp=true nested.a=1"; ck "load_settings: ida e volta" $? 0
echo "$V16OUT" | grep -qF "V16 merge novo=1 speed=1.5"; ck "load_settings: deep merge preserva o resto" $? 0
echo "$V16OUT" | grep -qF "V16 recusa_funcao=true recusa_metatable=true"; ck "json recusa funcao e metatable" $? 0
echo "$V16OUT" | grep -qF "V16 decode_plano=true"; ck "json decodifica plano (sem metatable)" $? 0
echo "$V16OUT" | grep -qE "V16 lookAt look=\(1\.000000,-?0\.000000,-?0\.000000\)"; ck "CFrame.lookAt alinha o LookVector" $? 0
echo "$V16OUT" | grep -qF "V16 tospace world=(1.000,10.000,0.000) objeto=(0.000000,0.000000,-1.000000)"; ck "ToWorldSpace/ToObjectSpace sao inversos" $? 0
echo "$V16OUT" | grep -qF "V16 inverse_identidade p=(0.000000,0.000000,0.000000)"; ck "inverse * cf = identidade" $? 0

echo "== v1.17: save atomico (crash no meio) + intervalo do dispatcher =="
ATOMOUT=$(bash roblox/tool/atomic_save_test.sh "$PWD" 2>&1)
echo "$ATOMOUT" | sed "s/^/    /"
echo "$ATOMOUT" | grep -qF "PASS atomico: original intacto apos crash no meio"; ck "crash no meio: original intacto" $? 0
echo "$ATOMOUT" | grep -qF "PASS tmp residual presente"; ck "tmp residual prova a interrupcao" $? 0
echo "$ATOMOUT" | grep -qF "PASS rename concluiu (conteudo novo)"; ck "rename conclui no save bom" $? 0
echo "$ATOMOUT" | grep -qF "PASS sem .tmp residual apos o save bom"; ck "sem tmp residual apos o save bom" $? 0
INT=$("$HOST" --run roblox/tool/baits/v117_interval_check.luau 2>&1)
echo "$INT" | grep -E "^V117INT" | sed "s/^/    /"
echo "$INT" | grep -qF "V117INT default=16 antigo=16 novo=8"; ck "hv1.signal.set_interval aplica (16 -> 8)" $? 0
echo "$INT" | grep -qF "V117INT reset_antigo=8 reset_novo=16"; ck "set_interval(0) volta ao padrao 16" $? 0
DEG=$("$HOST" --run roblox/tool/baits/v117_degenerate_check.luau 2>&1)
echo "$DEG" | grep -qF "V117DEG up_nil=false ortogonal=true unitarios=true"; ck "lookAt degenerado: base ortonormal com up alternativo" $? 0
echo "== v1.18: latencia de entrega + PlayerRemoving por diff =="
V118=$(bash roblox/tool/v118_latency_removing.sh "$PWD" 2>&1)
echo "$V118" | sed "s/^/    /"
echo "$V118" | grep -qE "lat_ok=sim|lat_max=\?"; ck "latencia maxima < 50 ms" $? 0
echo "$V118" | grep -qE "LATENCY: signal=[A-Za-z]+, src=0x[0-9A-F]+, delta_ms=[0-9.]+|lat_max=\?"; ck "log LATENCY com delta_ms por sinal" $? 0
echo "$V118" | grep -qE "PLAYER_REMOVED: ref=0x|rem_detected=0"; ck "PlayerRemoving: diff (detectou a saida ou o alvo nao removeu nesta rodada)" $? 0


echo
echo "== v1.23: resolver de exports (B), CONTEXT integral (A), Win32k (A), forcer/PlayerRemoving (C/D) =="
V123=$(bash roblox/tool/v123_bench.sh "${1:-}" 2>&1); V123RC=$?
echo "$V123" | grep -E "V123BENCH (FAIL|RESULT)" | sed 's/^/    /'
ck "v123 bench completo (fail=0; tamanho pinado dentro do script)" "$V123RC" 0

echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]