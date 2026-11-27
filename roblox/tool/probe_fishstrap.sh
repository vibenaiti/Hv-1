#!/usr/bin/env bash
# probe_fishstrap.sh — mede o bootstrapper de forma reproduzivel (para A/B de configuracao de rede).
# Roda N tentativas e, para cada uma, reporta: subiu? base_url ok? GetInfo falhou? cliente subiu?
#
# Uso: bash roblox/tool/probe_fishstrap.sh <label> [tentativas]
set -u
LABEL="${1:-probe}"
N="${2:-2}"
FSDIR="C:/Users/Administrator/AppData/Local/Fishstrap"
LOGDIR="/c/Users/Administrator/AppData/Local/Fishstrap/Logs"
URL="roblox-player:1+launchmode:play"

player() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe 2>/dev/null | grep -ci robloxplayerbeta; }

echo "== PROBE $LABEL (N=$N) =="
for run in $(seq 1 "$N"); do
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM Fishstrap.exe >/dev/null 2>&1
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM RobloxPlayerBeta.exe >/dev/null 2>&1
  sleep 2
  B=$(ls -t "$LOGDIR"/*.log 2>/dev/null | head -1)
  MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "$FSDIR/Fishstrap.exe" "$URL" >/dev/null 2>&1
  L=""; for i in $(seq 1 14); do L=$(ls -t "$LOGDIR"/*.log 2>/dev/null | head -1); [ "$L" != "$B" ] && break; sleep 3; done
  base=0; sock=0; info=0; cli=0
  if [ -n "$L" ] && [ "$L" != "$B" ]; then
    for i in $(seq 1 24); do
      base=$(grep -c "optimal base URL" "$L" 2>/dev/null); sock=$(grep -c "SocketException" "$L" 2>/dev/null)
      info=$(grep -c "Getting deploy info" "$L" 2>/dev/null); cli=$(player)
      [ "$cli" -ge 1 ] && break
      [ "$sock" -ge 1 ] && break
      sleep 2.5
    done
  fi
  echo "  run $run: base_url_ok=$base getinfo_called=$info getinfo_socket_err=$sock cliente=$cli log=$(basename "${L:-<nenhum>}")"
  sleep 2
done
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM RobloxPlayerBeta.exe >/dev/null 2>&1
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM Fishstrap.exe >/dev/null 2>&1
echo "== fim do probe $LABEL =="