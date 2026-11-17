#!/usr/bin/env bash
# verify-secure.sh — gate do hv-1 v1.3 ("Resiliência e Segurança"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-secure.sh [--no-build]
#
# Cobre, com medicao:
#   1. Integrity Verifier : baseline da build, binario intacto passa, binario com 1 byte trocado RECUSA
#   2. Wave Sandbox       : os.execute / writefile bloqueados com erro nomeado; laco infinito morto
#                           por processo filho (o host sobrevive)
#   3. Wave Telemetry     : uso por primitiva (50 teleport / 20 afk / 0 mirror) e HUD no contrato
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
BASE="$HV/hv1_baseline.json"
TAMPER_DIR="$HV/v13_tamper"
TAMPER="$TAMPER_DIR/mo-rbx-host.exe"   # MESMO nome, outro diretorio: e o cenario do briefing
PASS=0; FAIL=0; SKIP=0

ck() {
  if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"
  else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi
}
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }
sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

# ------------------------------------------------------------------ 1. build + baseline
if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (grava o baseline) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK";             ck "build-host BUILD-OK" $? 0
  echo "$O" | grep -q "BASELINE_WRITTEN";     ck "build gravou o baseline" $? 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -f "$BASE" ] || { echo "FATAL: baseline ausente ($BASE) — rode sem --no-build"; exit 2; }

echo "== 2. suite existente (v1.2 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0

# ------------------------------------------------------------------ 3. integrity
echo "== 3. Integrity Verifier =="
OUT=$("$HOST" --integrity 2>&1); RC=$?
ck "binario intacto: exit 0" "$RC" 0
echo "$OUT" | grep -q "^SECURITY_OK: INTEGRITY_VERIFIED"; ck "veredito SECURITY_OK" $? 0
BASHA=$(grep '"binary":"mo-rbx-host.exe"' "$BASE" | sed -n 's/.*"sha256":"\([0-9a-f]*\)".*/\1/p' | head -1)
ck "baseline.sha256 == sha do binario" "${BASHA:-x}" "$(sha "$HOST")"
echo "    $OUT"

# copia adulterada com o MESMO nome (mo-rbx-host.exe) em outro diretorio: o cenario e' "o binario do
# hv-1 foi modificado", nao "um executavel novo apareceu". 1 byte trocado no meio do arquivo.
mkdir -p "$TAMPER_DIR"
cp "$HOST" "$TAMPER"
"$PY" - "$TAMPER" <<'PYEOF'
import sys
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
off = len(d) // 2
d[off] ^= 0x5A
open(p, 'wb').write(bytes(d))
print("MEASURE tamper: 1 byte no offset %d" % off)
PYEOF
ck "copia adulterada tem hash diferente" "$([ "$(sha "$TAMPER")" != "$(sha "$HOST")" ] && echo sim)" sim
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$TAMPER" --exec "print('NAO_DEVERIA_RODAR')" 2>&1); RC=$?
ck "adulterado: exit != 0" "$([ "$RC" != "0" ] && echo sim)" sim
ck "adulterado: exit 9" "$RC" 9
echo "$OUT" | grep -q "SECURITY_VIOLATION: INTEGRITY_CHECK_FAILED (baseline mismatch"; ck "mensagem do contrato" $? 0
ck "adulterado: script NAO executou" "$(echo "$OUT" | grep -c 'NAO_DEVERIA_RODAR')" 0
echo "$OUT" | grep -q "REFUSED:"; ck "adulterado: recusa explicita" $? 0
echo "    $(echo "$OUT" | head -1)"
# nem o modo filho do sandbox roda num binario adulterado
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$TAMPER" --sandbox-child "nada.lua" "nada.out" 100 2>&1); RC=$?
ck "adulterado: sandbox-child tambem recusado" "$RC" 9
# fail-closed tambem vale para binario SEM entrada no baseline (nome desconhecido)
cp "$HOST" "$HV/v13_bin_desconhecido.exe"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HV/v13_bin_desconhecido.exe" --exec "print('X')" 2>&1); RC=$?
ck "binario sem entrada no baseline: recusado" "$RC" 9
echo "$OUT" | grep -q "INTEGRITY_NO_BASELINE"; ck "binario sem entrada: erro nomeado" $? 0
rm -f "$HV/v13_bin_desconhecido.exe"
# o binario bom continua intacto
ck "binario bom segue verificando" "$("$HOST" --integrity 2>&1 | grep -c SECURITY_OK)" 1
rm -rf "$TAMPER_DIR"

# ------------------------------------------------------------------ 4. sandbox
echo "== 4. Wave Sandbox =="
OUT=$("$HOST" --exec "
local r, e = hv1.sandbox.run('os.execute(\"dir\")', 'hostil')
print('status='..tostring(r.status)..' ok='..tostring(r.ok))
print('err='..tostring(e))
local r2, e2 = hv1.sandbox.run('writefile(\"x\", \"y\")', 'hostil2')
print('fs='..tostring(e2))
local r3 = hv1.sandbox.run('print(\"ola\") return 6*7', 'bom')
print('bom ok='..tostring(r3.ok)..' logs='..tostring(r3.logs[1]))
local r4 = hv1.sandbox.run('return getfenv', 'hostil3')
print('getfenv='..tostring(select(2, hv1.sandbox.run('getfenv()', 'h4'))))
" 2>&1)
echo "$OUT" | grep -q "SANDBOX_VIOLATION: os.execute is not allowed in the Wave Sandbox"; ck "os.execute -> SANDBOX_VIOLATION" $? 0
echo "$OUT" | grep -q "status=2"; ck "violacao classificada (status 2)" $? 0
echo "$OUT" | grep -q "SANDBOX_VIOLATION: writefile is not allowed"; ck "writefile (fs do executor) bloqueado" $? 0
echo "$OUT" | grep -q "bom ok=true logs=ola"; ck "wave bom roda e loga" $? 0
echo "$OUT" | grep -q "SANDBOX_VIOLATION: getfenv is not allowed"; ck "getfenv (escape classico) bloqueado" $? 0

# teto duro por processo: laco infinito morto, host sobrevive
OUT=$("$HOST" --exec "
local t0 = os.clock()
local r, e = hv1.sandbox.run_guarded('while true do end', 150)
print(string.format('killed=%s status=%d ms=%.0f', tostring(r.killed), r.status, r.ms))
print('err='..tostring(e))
print('vivo='..tostring(hv1.integrity.verify()))
" 2>&1)
echo "$OUT" | grep -q "killed=true status=3"; ck "laco infinito morto por timeout" $? 0
echo "$OUT" | grep -q "SANDBOX_TIMEOUT"; ck "timeout com erro nomeado" $? 0
echo "$OUT" | grep -q "vivo=true"; ck "host sobrevive ao kill do filho" $? 0
echo "    $(echo "$OUT" | grep '^killed=')"
MS=$(echo "$OUT" | sed -n 's/.*ms=\([0-9]*\).*/\1/p' | head -1)
ck "kill dentro do orcamento + folga (< 3000 ms)" "$(awk -v m="${MS:-99999}" 'BEGIN{print (m<3000)?"sim":"nao"}')" sim

# ------------------------------------------------------------------ 5. telemetria
echo "== 5. Wave Telemetry =="
OUT=$("$HOST" --exec "
hv1.telemetry.reset()
local ct = hv1.composer.load('{\"name\":\"t\",\"primitives\":[{\"kind\":\"teleport\",\"target\":[0,100,0],\"lock\":true}]}', 't50')
local ca = hv1.composer.load('{\"name\":\"a\",\"primitives\":[{\"kind\":\"afk\",\"interval\":1,\"action\":\"jump\"}]}', 'a20')
for _ = 1, 50 do ct:tick(0.016) end
for _ = 1, 20 do ca:tick(0.016) end
local rep = hv1.telemetry.report()
print(string.format('teleport=%d afk=%d mirror=%d total=%d', rep.teleport, rep.afk, rep.mirror or 0, rep.total))
print(hv1.telemetry.hud())
local t = hv1.telemetry.top(3)
print('top='..t[1].kind..'='..t[1].count..','..t[2].kind..'='..t[2].count)
" 2>&1)
echo "$OUT" | grep -q "teleport=50 afk=20 mirror=0 total=70"; ck "contagem 50/20/0 (total 70)" $? 0
echo "$OUT" | grep -q "^TELEMETRY: teleport=50, afk=20, mirror=0$"; ck "HUD no formato do contrato" $? 0
echo "$OUT" | grep -q "top=teleport=50,afk=20"; ck "top-3 ordenado" $? 0
# contagem e' no PONTO DE EXECUCAO: declarar sem rodar nao conta
OUT=$("$HOST" --exec "
hv1.telemetry.reset()
local c = hv1.composer.load('{\"name\":\"x\",\"primitives\":[{\"kind\":\"mirror\",\"players\":true}]}', 'x')
print('sem_tick='..tostring(hv1.telemetry.report().mirror or 0))
" 2>&1)
echo "$OUT" | grep -q "sem_tick=0"; ck "declarar primitiva nao conta como uso" $? 0

# ------------------------------------------------------------------ 6. Ace
echo "== 6. Ace v1.3 (test_wave_resilient_v13.luau) =="
ACE=roblox/tool/baits/test_wave_resilient_v13.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v13.luac" client > "$HV/ace_v13.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v13.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v13.log" | head -1 | sed 's/^/    /'
OUT=$("$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 18" "$([ "${DONE%% *}" -ge 18 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "^HUD TELEMETRY: teleport=50, afk=20, mirror=0$"; ck "Ace: HUD com a telemetria" $? 0
# o Ace da v1.0 continua no lugar (verify-prod depende dele)
ck "test_wave_resilient.luau (v1.0) preservado" "$(git status --porcelain roblox/tool/baits/test_wave_resilient.luau | wc -l)" 0

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]