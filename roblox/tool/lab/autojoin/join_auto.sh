#!/usr/bin/env bash
# join_auto.sh — ponte fina: garante cliente vivo e chama o auto-join por software; ecoa a ultima linha.
set -u
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
PID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"RobloxPlayerBeta.exe","\([0-9]*\)".*/\1/p')
if [ -z "${PID:-}" ]; then echo "SEM CLIENTE"; exit 2; fi
"$PY" C:/hv/lab/hv2_autojoin.py --pid "$PID" 2>&1 | tee -a C:/hv/hv2out/join_auto_20261125.log | tail -3
RC=${PIPESTATUS[0]}
if [ "$RC" = "0" ]; then echo "JOIN_OK pid=$PID (autojoin)"; else echo "JOIN_FALHOU rc=$RC pid=$PID"; fi
exit "$RC"
