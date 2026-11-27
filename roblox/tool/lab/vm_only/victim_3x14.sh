#!/usr/bin/env bash
# victim_3x14.sh — v1.70: victim NOVO + watcher + 3 series de 14 injecoes (cenario "10+ injecoes").
set -u
cd C:/hv || exit 1
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM victim.exe >/dev/null 2>&1
sleep 2
cmd.exe /c "start /b C:\\hv\\victim.exe spinw > C:\\hv\\hv2out\\victim3_out.log 2>&1" >/dev/null 2>&1
sleep 4
PID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq victim.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
echo "victim pid=$PID $(date +%H:%M:%S)"
bash C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/watch_client.sh "$PID" 1200 >/dev/null 2>&1 &
export HV_SEQ_PID=$PID
for k in 1 2 3; do
  bash C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/seq_inject.sh 14 C:/hv/hv_load.exe v170_vicB$k C:/hv/vm-only.dll 3 2>&1 | tail -2
done
echo "VICTIM-3X14-DONE"
