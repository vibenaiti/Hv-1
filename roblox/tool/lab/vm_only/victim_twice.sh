#!/usr/bin/env bash
# victim_twice.sh — v1.70: injeta 2x (fresh + reuse) no victim.exe descartavel e reporta.
set -u
cd C:/hv || exit 1
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM victim.exe >/dev/null 2>&1
cmd.exe /c "start /b C:\\hv\\victim.exe spinw > C:\\hv\\hv2out\\victim_out.log 2>&1" >/dev/null 2>&1
sleep 2
VPID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq victim.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
echo "victim pid=$VPID"
printf '6' > vm_stage.txt
cp C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/selftest_instance.lua vm_in.lua
rm -f hv_load-reg.txt vm-proof.log
echo "== RUN1 (fresh) =="
./hv_load.exe "$VPID" C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after > vt1.log 2>&1
grep -E "^(REG|REUSE|TICKS|minhook|protect pos|SEM-HIT)" vt1.log
sleep 1
grep -E "^(run_id|load_ret|pcall_ret|lua_num|vm_closed)" vm-proof.log 2>/dev/null | head -6
echo "== RUN2 (reuse) =="
rm -f vm-proof.log
./hv_load.exe "$VPID" C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after > vt2.log 2>&1
grep -E "^(REG|REUSE|TICKS|minhook|protect pos|SEM-HIT)" vt2.log
sleep 1
grep -E "^(run_id|load_ret|pcall_ret|lua_num|vm_closed)" vm-proof.log 2>/dev/null | head -6
echo "== RUN3 (reuse 2a vez) =="
rm -f vm-proof.log
./hv_load.exe "$VPID" C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after > vt3.log 2>&1
grep -E "^(REG|REUSE|TICKS|minhook|protect pos|SEM-HIT)" vt3.log
echo "== victim vivo? =="
MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $VPID" /FO CSV /NH | head -1
