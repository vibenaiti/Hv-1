#!/usr/bin/env bash
# launch_client.sh — v1.19: inicializa o cliente SEM o bootstrapper (Fishstrap) quando a rede para o
# clientsettingscdn esta' instavel. Medido nesta maquina: o Fishstrap morre em
#   [Deployment::GetInfo] SocketException 10060 (clientsettingscdn.roblox.com:443)
#   -> [Bootstrapper::HandleConnectionError] InvalidOperationException (bug proprio: reenvia o mesmo
#      HttpRequestMessage e o .NET recusa "The request message was already sent")
# e o cliente nunca sobe. Como a versao JA esta' instalada, da' para subir direto o executavel.
#
# Uso:
#   bash roblox/tool/launch_client.sh                 # abre o cliente (menu)
#   bash roblox/tool/launch_client.sh <placeId>       # entra num jogo por place id
#   bash roblox/tool/launch_client.sh roblox-player://1+launchmode:play+gameinfo:...  (URL completa)
set -u
ROOT="${FISHSTRAP_VERSIONS:-C:/Users/Administrator/AppData/Local/Fishstrap/Versions}"
EXE=$(ls -t "$ROOT"/version-*/RobloxPlayerBeta.exe 2>/dev/null | head -1)
if [ -z "$EXE" ]; then echo "LAUNCH_FAIL: RobloxPlayerBeta.exe nao encontrado em $ROOT"; exit 2; fi
VER=$(basename "$(dirname "$EXE")")
echo "LAUNCH versao_instalada=$VER exe=$EXE"

if [ "$#" -ge 1 ]; then
  ARG="$1"
  case "$ARG" in
    roblox-player://*) URL="$ARG" ;;
    *[!0-9]*)          URL="$ARG" ;;
    *)                 URL="roblox-player:1+launchmode:play+gameinfo:+launchtime:$(date +%s)000+placelauncherurl:https%3A%2F%2Fassetgame.roblox.com%2Fgame%2FPlaceLauncher.ashx%3FplaceId%3D$ARG%26isPlayTogetherGame%3Dfalse" ;;
  esac
  echo "LAUNCH url=$URL"
  MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "$URL" >/dev/null 2>&1
else
  MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "$EXE" --fast >/dev/null 2>&1
fi
RC=$?
for i in 1 2 3 4 5; do
  N=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe 2>/dev/null | grep -ci robloxplayerbeta)
  if [ "${N:-0}" -ge 1 ]; then echo "LAUNCH_OK cliente_rodando=$N (t=$((i*2))s)"; exit 0; fi
  sleep 2
done
echo "LAUNCH_FAIL: nenhum RobloxPlayerBeta apos 10s (rc=$RC)"
exit 1
