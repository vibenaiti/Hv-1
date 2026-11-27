#!/usr/bin/env bash
# watch_client.sh <pid> <segundos_max> — watcher do exit code do cliente (hv_watch em background).
set -u
PID=${1:?pid}; MAX=${2:-1800}
mkdir -p C:/hv/hv2out
C:/hv/hv_watch.exe "$PID" --max-sec "$MAX" > "C:/hv/hv2out/watch_$PID.log" 2>&1
echo "watch_$PID done rc=$?" >> "C:/hv/hv2out/watch_$PID.log"
