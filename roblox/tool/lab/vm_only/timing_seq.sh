#!/usr/bin/env bash
# timing_seq.sh <pid> <gap1> <gap2> ... — N loads com os gaps dados (s) entre eles; reporta veredito.
set -u
cd C:/hv || exit 1
PID=${1:?pid}; shift
cp C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/selftest_instance.lua vm_in.lua
printf '6' > vm_stage.txt
I=0
for GAP in "$@"; do
  I=$((I+1))
  echo "--- load #$I (gap_antes=${GAP}s) $(date +%H:%M:%S) ---"
  [ "$GAP" -gt 0 ] && sleep "$GAP"
  rm -f vm-proof.log
  ./hv_load.exe "$PID" C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after > "ts$I.log" 2>&1
  RC=$?
  R=$(sed -n 's/^REUSE=\([01]\).*/\1/p' ts$I.log | head -1)
  MH=$(grep -oE "minhook_rc=[0-9]+" ts$I.log | tail -1)
  V=OK
  grep -q "^INCOMPLETO" ts$I.log && V="INCOMPLETO(exit3)"
  grep -q "^FAIL" ts$I.log && V="FAILLOAD"
  grep -q "^COMPLETO: rc=999" ts$I.log || [ "$V" = "OK" ] && :
  grep -q "^COMPLETO: rc=999" ts$I.log || true
  PG=$(sed -n 's/^pcall_ret=//p' vm-proof.log 2>/dev/null | head -1 | tr -d '\r')
  HOOK=$(grep -c "^HOOK: entrada ENVENENADA" ts$I.log)
  AL=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $PID" /FO CSV /NH | grep -ci Roblox)
  echo "  reuse=${R:-n/a} $MH veredito=$V exit=$RC entrada_envenenada_corrigida=$HOOK proof_pcall=${PG:-<sem>} alive=$AL"
done
