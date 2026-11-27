#!/usr/bin/env bash
# join_retry.sh — v1.70: mantem tentando colocar o cliente no place (protocolo roblox-player via
# Fishstrap) SEM matar o cliente; para quando o place_id aparecer. Uso: join_retry.sh [tentativas] [place]
set -u
TRIES=${1:-25}; PLACE=${2:-70436455086277}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
PROBE="C:/Users/Administrator/work/hv-1/roblox/tool/probes/aob_live.py"
FS="C:/Users/Administrator/AppData/Local/Fishstrap/Fishstrap.exe"
URI="roblox-player:1+launchmode:play+launchtime:$(date +%s)000+placelauncherurl:https%3A%2F%2Fwww.roblox.com%2FGame%2FPlaceLauncher.ashx%3Frequest%3DRequestPlay%26placeId%3D$PLACE"
PID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
if [ -z "${PID:-}" ]; then
  echo "join_retry: SEM CLIENTE — lancando"
  MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "$FS" "-player" "$URI" >/dev/null 2>&1
  sleep 20
  PID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
fi
for t in $(seq 1 "$TRIES"); do
  [ -z "${PID:-}" ] && { echo "join_retry: cliente morto em t=$t"; exit 1; }
  J=$("$PY" "$PROBE" "$PID" dm 2>/dev/null | tail -1)
  PL=$(echo "$J" | sed -n 's/.*"place_id": *\([0-9]*\).*/\1/p')
  if [ -n "${PL:-}" ] && [ "$PL" -gt 0 ] 2>/dev/null; then
    echo "JOIN_OK place_id=$PL pid=$PID (tentativa $t)"; exit 0
  fi
  echo "join_retry t=$t pid=$PID sem place_id — reenviando URI ($(date +%H:%M:%S))"
  MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "$FS" "-player" "$URI" >/dev/null 2>&1
  sleep 45
done
echo "join_retry: esgotado sem place_id"; exit 1
