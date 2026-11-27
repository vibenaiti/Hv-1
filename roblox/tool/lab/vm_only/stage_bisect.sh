#!/usr/bin/env bash
# stage_bisect.sh — v1.70: bisseccao por stage do payload no cliente vivo (reuso a cada rodada).
# Le o estado ANTES de qualquer nova injecao (o proximo load libera page/state).
set -u
cd C:/hv || exit 1
PID=${1:?pid}
G_RAN=0x1EA8D375980
# st muda se o loader realocar em outro endereco; le do stdout do load
cp C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only/selftest_instance.lua vm_in.lua
for ST in 2 3 4 5 6; do
  printf '%s' "$ST" > vm_stage.txt
  rm -f vm-proof.log
  ./hv_load.exe "$PID" C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after > xs$ST.log 2>&1
  SPLINE=$(grep -E "^REG salvo" xs$ST.log | tail -1)
  ST_V=$(echo "$SPLINE" | sed -n 's/.*state=\(0x[0-9A-Fa-f]*\).*/\1/p')
  sleep 2
  RC=$(grep -oE "minhook_rc=[0-9]+" xs$ST.log | tail -1)
  GR=$(./hv_mem.exe read "$PID" $G_RAN 4 2>/dev/null | sed 's/.*"hex":"//;s/".*//')
  CTR=""; FLAG=""; SRCC=""
  if [ -n "$ST_V" ]; then
    CTR=$(./hv_mem.exe read "$PID" "$ST_V" 8 2>/dev/null | sed 's/.*"hex":"//;s/".*//')
    FLAG=$(./hv_mem.exe read "$PID" $(printf '0x%X' $((ST_V+8))) 8 2>/dev/null | sed 's/.*"hex":"//;s/".*//')
  fi
  PR=$(sed -n 's/^pcall_ret=//p' vm-proof.log 2>/dev/null | head -1 | tr -d '\r')
  STOP=$(grep -oE "stop_no_[a-z]+" vm-proof.log 2>/dev/null | head -1)
  echo "stage=$ST rc=$RC g_ran_hex=$GR ctr=$CTR flag=$FLAG pcall=$PR stop=$STOP alive=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $PID" /FO CSV /NH | grep -ci Roblox)"
done
