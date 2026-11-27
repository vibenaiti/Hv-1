#!/usr/bin/env bash
# fx_inject.sh — v1.70: injeta e captura o ESTADO (ctr/flag/rc/g_ran/g_pn/g_instn) NA HORA (antes de
# qualquer proxima injecao liberar page/state). Uso: fx_inject.sh <pid> <label> <stage>
set -u
cd C:/hv || exit 1
PID=${1:?pid}; LBL=${2:?label}; ST=${3:-6}; HOOK=${4:-user32.dll!PeekMessageW}
printf '%s' "$ST" > vm_stage.txt
cp C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/selftest_instance.lua vm_in.lua
rm -f vm-proof.log
./hv_load.exe "$PID" C:/hv/vm-only.dll "$HOOK" --stage 3 --prot-after > "fx_$LBL.log" 2>&1
grep -E "^(REG|REUSE|TICKS|minhook|protect pos|SEM-HIT|FAIL)" "fx_$LBL.log" | head -8
sleep 2
BASE=$(sed -n 's/.*base=\(0x[0-9A-Fa-f]*\).*/\1/p' hv_load-reg.txt | head -1)
ST_V=$(sed -n 's/.*state=\(0x[0-9A-Fa-f]*\).*/\1/p' hv_load-reg.txt | head -1)
rd() { ./hv_mem.exe read "$PID" "$1" "${2:-8}" 2>/dev/null | sed 's/.*"hex":"//;s/".*//'; }
if [ -n "${ST_V:-}" ]; then
  CTR=$(rd "$ST_V" 8); FLAG=$(rd "$(printf '0x%X' $((ST_V+8)))" 8); RC=$(rd "$(printf '0x%X' $((ST_V+56)))" 8)
  echo "st=$ST_V ctr=$CTR flag=$FLAG rc=$RC"
fi
if [ -n "${BASE:-}" ]; then
  GR=$(rd "$(printf '0x%X' $((BASE+0x105980)))" 4); GP=$(rd "$(printf '0x%X' $((BASE+0x105984)))" 4); GI=$(rd "$(printf '0x%X' $((BASE+0x1083FC)))" 4)
  echo "g_ran=$GR g_pn=$GP g_instn=$GI"
fi
echo "proof: $(grep -E '^(run_id|load_ret|pcall_ret|lua_num|vm_closed|stop_ok|stop_no)' vm-proof.log 2>/dev/null | tr '\n' ' ')"
echo "alive=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $PID" /FO CSV /NH | grep -ci Roblox)"
