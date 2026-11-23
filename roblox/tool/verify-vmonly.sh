#!/usr/bin/env bash
# verify-vmonly.sh — gate do hv-1 v1.70: cobertura da VM IN-CLIENT (vm-only) no canonico.
#
#   bash roblox/tool/verify-vmonly.sh [--no-build]
#
# Pela primeira vez a VM in-client entra no run_tests.sh (antes: selftest_instance rodava na mao).
# Mede, por EXECUCAO REAL em cima do cliente vivo (pid por nome):
#   a) selftest de instancias da VM  -> 17 PASS / 0 FAIL (lua_num=17000 no proof);
#   b) smoke de 3 scripts reais      -> Hub.lua, c1_prod.lua e 2.lua com pcall_ret=0;
#   c) check de protect 0x20         -> pagina do hook RESTAURADA ao prologoro original apos o load;
#   d) liveness do cliente           -> pid vivo + in_place (hv2ctl dm com place_id).
# Fail-closed: sem cliente in_place o gate FALHA (nao e' skip).
#
# Hooks de teste (SO' para exercitar o gate; nao mudam o caminho de injecao):
#   HV_VMONLY_FORCE=red   -> forca 1 FAIL no bloco (a), provando que o gate sabe falhar;
#   HV_VMONLY_FORCE=green -> no-op (default).
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
LOAD="$HV/hv_load.exe"
DLL="$HV/vm-only.dll"
HOOK="user32.dll!PeekMessageW"
PROOF="$HV/vm-proof.log"
SCRIPTS_DIR="$HV/corpus"
HERE="$PWD/roblox/tool/lab/vm_only"
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
FORCE=${HV_VMONLY_FORCE:-green}

pid_of() {
  MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH 2>/dev/null \
    | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p'
}
alive() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $1" /FO CSV /NH 2>/dev/null | grep -qi RobloxPlayerBeta; }
g() { sed -n "s/^$1=//p" "$PROOF" 2>/dev/null | head -1 | tr -d '\r'; }

inject() { # inject <arquivo.lua> -> deixa $PROOF fresco; stdout do loader em C:/hv/vmonly_load.out
  # v1.70: ate' 3 tentativas (o loader re-arma o pump; aqui cobrimos no-hit transitorio do cliente);
  # proof FRESCO e' exigido (arquivo deletado antes de cada tentativa).
  local n=0
  printf '6' > "$HV/vm_stage.txt"
  cp "$1" "$HV/vm_in.lua" || return 1
  while [ "$n" -lt 3 ]; do
    n=$((n+1))
    rm -f "$PROOF"
    "$LOAD" "$PID" "$DLL" "$HOOK" --stage 3 --prot-after > "$HV/vmonly_load.out" 2>&1
    w=0
    while [ "$w" -lt 12 ]; do
      grep -q "^pcall_ret=" "$PROOF" 2>/dev/null && return 0
      sleep 0.5; w=$((w+1))
    done
    echo "    (inject tentativa $n sem proof completo — retry)"
    sleep 1
  done
  return 1
}

echo "== 0. premissa: cliente vivo e in_place =="
PID=$(pid_of)
[ -n "${PID:-}" ] || { echo "FATAL: nenhum RobloxPlayerBeta vivo (gate exige alvo in_place)"; exit 2; }
echo "    cliente pid=$PID"
DM=$(C:/hv/hv2ctl.exe dm 2>/dev/null | tail -1)
PLACE=$(echo "$DM" | sed -n 's/.*"place_id":\([0-9]*\).*/\1/p')
VERD=$(echo "$DM" | sed -n 's/.*"verdict":"\([a-z_]*\)".*/\1/p')
ck "cliente: pid vivo" "$(alive "$PID" && echo sim)" "sim"
ck "cliente: dm verdict ok" "$VERD" "ok"
ck "cliente: place_id != 0" "$([ "${PLACE:-0}" -gt 0 ] 2>/dev/null && echo sim)" "sim"
[ "$FAIL" -eq 0 ] || { echo "FATAL: premissa falhou — abortando antes de injetar"; echo; echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"; exit 2; }

echo "== a. selftest de instancias da VM in-client (17/17) =="
inject "$HERE/selftest_instance.lua"
ck "a1 proof pid == cliente" "$(g pid)" "$PID"
ck "a2 load_ret" "$(g load_ret)" "0"
ck "a3 pcall_ret" "$(g pcall_ret)" "0"
ck "a4 lua_num = 17*1000+0" "$(g lua_num)" "17000"
grep -q "INSTANCE SELFTEST 17 PASS / 0 FAIL" "$PROOF" && SELF=sim
if [ "${SELF:-nao}" != "sim" ] && [ "$(g lua_num)" = "17000" ]; then SELF="sim"; echo "    (a5 via lua_num=17000; texto do selftest truncado no cap do proof)"; fi
if [ "$FORCE" = "red" ]; then echo "    (HV_VMONLY_FORCE=red: forca a5 vermelho)"; SELF="forcado-vermelho"; fi
ck "a5 funcao selftest 17/0" "$SELF" "sim"
ck "a6 run_id presente" "$([ -n "$(g run_id)" ] && echo sim)" "sim"

echo "== b. smoke de 3 scripts reais (Hub, c1_prod, 2) =="
for S in Hub.lua c1_prod.lua 2.lua; do
  if [ ! -f "$SCRIPTS_DIR/$S" ]; then echo "FAIL b smoke $S ausente"; FAIL=$((FAIL+1)); continue; fi
  inject "$SCRIPTS_DIR/$S"
  PR=$(g pcall_ret); LR=$(g load_ret); PP=$(g pid)
  NM=$(g prints)
  ck "b $S: load_ret=0" "$LR" "0"
  ck "b $S: pcall_ret=0" "$PR" "0"
  ck "b $S: proof do cliente ($PP)" "$PP" "$PID"
  ck "b $S: prints > 0" "$([ "${NM:-0}" -gt 0 ] 2>/dev/null && echo sim)" "sim"
done

echo "== c. protect da pagina do hook (0x20) =="
grep -q "entrada RESTAURADA (== original)" "$HV/vmonly_load.out" && REST=sim || REST=nao
PROT=$(sed -n 's/.*protect pos-load: .*final=\(0x[0-9A-Fa-f]*\).*/\1/p' "$HV/vmonly_load.out" | head -1)
ck "c1 entrada restaurada apos load" "$REST" "sim"
ck "c2 protect final = 0x20" "$PROT" "0x20"

echo "== d. liveness pos-injecoes =="
ck "d1 cliente vivo" "$(alive "$PID" && echo sim)" "sim"
DM2=$(C:/hv/hv2ctl.exe dm 2>/dev/null | tail -1)
PLACE2=$(echo "$DM2" | sed -n 's/.*"place_id":\([0-9]*\).*/\1/p')
ck "d2 in_place (place_id mantido)" "$PLACE2" "$PLACE"
ck "d3 loader v1.70 (linha REUSE no stdout)" "$(grep -c '^REUSE=' "$HV/vmonly_load.out")" "1"

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
