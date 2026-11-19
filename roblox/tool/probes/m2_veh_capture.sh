#!/usr/bin/env bash
# v1.32 M2: 3 rodadas de crash PROVOCADO com o VEH do injetor. Criterio: 1 linha por crash com os
# 4 campos (EXC_CODE, RIP, RSP, TID) em 3/3.
cd /c/Users/Administrator/work/hv-1 || exit 2
PASS=0; FAIL=0
for run in 1 2 3; do
  L="$TMPDIR/m2_$run.log"; I="$TMPDIR/m2inj_$run.log"
  : > "$L"
  /c/hv/win32k_bench.exe --crash-after 4000 > "$L" 2>&1 &
  BGPID=$!
  for i in $(seq 1 40); do grep -q CRASH_ARMED "$L" 2>/dev/null && break; sleep 0.05; done
  BP=$(grep -o 'pid=[0-9]*' "$L" | head -1 | cut -d= -f2)
  /c/hv/injector_apc.exe --pid "$BP" --mode veh-control > "$I" 2>&1
  RC=$?
  LINE=$(grep -oE "VEH_CRASH code=0x[0-9A-F]+ rip=0x[0-9A-F]+ rsp=0x[0-9A-F]+ tid=[0-9]+" "$I" | head -1)
  if [ -z "$LINE" ]; then
    # formato alternativo: aceita a linha do handler com os 4 campos
    LINE=$(grep -oE "code=0x[0-9A-F]+.*rip=0x[0-9A-F]+.*rsp=0x[0-9A-F]+.*tid=[0-9]+" "$I" | head -1)
  fi
  if [ -n "$LINE" ]; then PASS=$((PASS+1)); echo "RUN $run OK   rc=$RC $LINE"; else FAIL=$((FAIL+1)); echo "RUN $run FAIL rc=$RC bench=$BP $(grep -E 'VEH_INSTALLED|VEH_CTRL|VEH_LOG|SEH_FAIL' "$I" | tail -2 | tr '\n' ' ')"; fi
  kill $BGPID 2>/dev/null
  MSYS2_ARG_CONV_EXCL='*' taskkill /F /IM win32k_bench.exe >/dev/null 2>&1
done
echo "M2 RESULT capture=$PASS/3 fail=$FAIL"
[ "$FAIL" -eq 0 ]