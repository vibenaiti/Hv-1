#!/usr/bin/env bash
# verify-prod.sh — verificação focada do modo PRODUÇÃO (ProductionRunner) sem cliente Roblox.
#
# Cobre: decodificação (unit), regressão do isolador cego, regressão da execução, fluxo completo
# contra o alvo de controle, os dois caminhos de erro (sem Pfunc / alvo morto), o JSON em cada um
# e a integração no hv_dr (--production e --lua-exec --exec-armed --derive-abi).
set -u
HV=${HV:-C:/hv}
# python real (o do PATH no Windows e' o stub da Microsoft Store)
PY=${PY:-/c/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe}
[ -x "$PY" ] || PY=$(command -v python.exe)
SELFTEST=$HV/rcm_selftest.exe
HVDR=$HV/hv_dr.exe
LOG=${LOG:-C:/hv/victim_verify.log}
PASS=0; FAIL=0
ck() { if [ "$1" = "$2" ]; then echo "PASS  $3"; PASS=$((PASS+1)); else echo "FAIL  $3 (veio [$1], esperado [$2])"; FAIL=$((FAIL+1)); fi; }
json_check() { "$PY" -c "
import json,sys
d=json.load(open(r'$1'))
for expr,want in $2:
    got=eval(expr,{'d':d})
    if str(got)!=str(want):
        print('MISMATCH',expr,got,want); sys.exit(1)
" 2>&1; }
start_victim() {
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
  sleep 1
  ( "$SELFTEST" --vm-victim > "$LOG" 2>&1 & )
  sleep 2
  PID=$(grep -o 'pid=[0-9]*' "$LOG" | cut -d= -f2)
  L=$(grep -o 'L=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  GT=$(grep -o 'gt=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  FC=$(grep -o 'fcall=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  DIE=$(grep -o 'die=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  AFI=0x1380
}

echo "== 1. build =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
sleep 1
OUT=$(cd /c/Users/Administrator/work/hv-1/roblox/build && MSYS2_ARG_CONV_EXCL='*' cmd.exe /c build-hvdr.bat 2>&1)
ck "$(echo "$OUT" | grep -c 'BUILD-OK')" 3 "build-hvdr produz hv_dr.exe + rcm_selftest.exe + state_scanner.exe"

echo "== 2. decodificação (unidade) =="
ck "$("$SELFTEST" --afi-unit | grep -c 'AFI-UNIT=PASS')" 1 "afi-unit: 7 instruções decodificadas"

start_victim
echo "victim pid=$PID L=$L gt=$GT fcall=$FC die=$DIE"

echo "== 3. regressão: isolador por preenchimento (alvo de ABI conhecida) =="
OUT=$("$SELFTEST" --afi-drive "$PID" "$L" "$AFI" 2>&1)
ck "$(echo "$OUT" | grep -c 'AFI=PASS')" 1 "afi-drive converge nos 2 campos (0x18, 0x28)"
ck "$(echo "$OUT" | grep -c 'AFI iterations=3')" 1 "afi-drive em 3 iterações (medido)"
echo "$OUT" | grep -E 'AFI (iterations|fill\[)' | sed 's/^/    /'

echo "== 3b. scanner estrutural acha o lua_State do alvo de controle =="
OUT=$("$HV/state_scanner.exe" "$PID" --scan --module rcm_selftest.exe 2>&1)
ck "$(echo "$OUT" | grep -c '^STATE=0x')" 1 "state_scanner acha o lua_State pela chave \"typeof\""
echo "$OUT" | grep -E 'SCAN (hist1|STRONG|bytes)' | sed 's/^/    /'

echo "== 4. regressão: execução via f_call =="
ck "$("$SELFTEST" --lx-drive "$PID" "$L" "$GT" "$FC" 2>&1 | grep -c 'LX=PASS')" 1 "lx-drive executa o chunk"

echo "== 5. fluxo de produção (caminho feliz) =="
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FC" C:/hv/prod_control.json 2>&1)
echo "$OUT" | grep -E 'MEASURE (afi|prod)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PROD=PASS')" 1 "prod-drive termina em PASS"
J=C:/hv/prod_control.json
ck "$(json_check "$J" "[(\"d['production_run']['status']\",'SUCCESS'),(\"d['abi_derivation']['status']\",'DERIVED'),(\"d['abi_derivation']['offsets_derived']>=1\",True),(\"d['lua_exec_status']\",'SUCCESS'),(\"len(d['test_output'])>0\",True),(\"d['production_run']['target_alive']\",True),(\"d['abi_derivation']['stack_intact']\",True)]")" "" "prod_control.json: schema e valores"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));print(d['callinfo_layout'][0]['offset'])")" "0x00" "layout: offset derivado por falha = 0x00"

echo "== 6. caminho de erro: f_call não resolvido =="
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" 0 C:/hv/prod_nopfunc.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_PFUNC')" 1 "prod sem RVA -> ERROR_NO_PFUNC"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['error'],d['lua_exec_status']=='')")" "ERROR_NO_PFUNC True" "JSON do ERROR_NO_PFUNC consistente"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['target_alive'])")" "True" "alvo continua vivo após o erro"

echo "== 7. caminho de erro: alvo morre durante a derivação =="
start_victim
OUT=$("$SELFTEST" --afi-death "$PID" "$L" "$DIE" 2>&1)
ck "$(echo "$OUT" | grep -c 'AFI-DEATH=PASS')" 1 "afi-death marca target_dead e não inventa offset"
start_victim
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$DIE" C:/hv/prod_death.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_TARGET_DIED')" 1 "prod com alvo que morre -> ERROR_TARGET_DIED"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_death.json'));print(d['abi_derivation']['target_dead'],d['partial_state']['inflight'],d['production_run']['target_alive'])")" "True True False" "JSON parcial: target_dead/inflight/alive"

echo "== 8. integração no hv_dr =="
start_victim
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --production --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_PFUNC')" 1 "hv_dr --production roteia para o runner"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/hvdr_prod.json'));print(d['magic'],d['production_run']['armed'])")" "hv1-production True" "hv_dr escreve JSON de produção"
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --lua-exec --exec-armed --derive-abi --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod2.json 2>&1)
ck "$(echo "$OUT" | grep -c 'modo=producao')" 1 "hv_dr --lua-exec --exec-armed --derive-abi usa o runner"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail"
[ "$FAIL" -eq 0 ] || exit 1