#!/usr/bin/env bash
# start_fishstrap.sh — v1.19: sobe o cliente PELO Fishstrap com retentativa, porque a rota ate os CDNs
# da Roblox perde de ~1/3 a 3/3 dos TCP/443 e o Fishstrap NAO retenta (ele reenvia o mesmo
# HttpRequestMessage e morre com InvalidOperationException — bug proprio, medido no log).
#
# Estrategia: cada execucao do Fishstrap tem ~2/3 de chance de passar (medido por IP com curl --resolve);
# 3 tentativas levam a ~96%. O script detecta o SUCESSO pela subida do RobloxPlayerBeta e o FRACASSO pela
# linha SocketException/InvalidOperationException no log novo.
#
# Uso:
#   bash roblox/tool/start_fishstrap.sh                      # menu do Fishstrap (usuario escolhe o jogo)
#   bash roblox/tool/start_fishstrap.sh "roblox-player:1+launchmode:play+gameinfo:..." [tentativas]
set -u
FS="/c/Users/Administrator/AppData/Local/Fishstrap/Fishstrap.exe"
LOGDIR="/c/Users/Administrator/AppData/Local/Fishstrap/Logs"
ARG="${1:-}"
TRIES="${2:-3}"
[ -x "$FS" ] || { echo "FISHSTRAP_FAIL: $FS ausente"; exit 2; }

player() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe 2>/dev/null | grep -ci robloxplayerbeta; }

for t in $(seq 1 "$TRIES"); do
  B=$(ls -t "$LOGDIR"/*.log 2>/dev/null | head -1)
  if [ -n "$ARG" ]; then
    MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "C:/Users/Administrator/AppData/Local/Fishstrap/Fishstrap.exe" "$ARG" >/dev/null 2>&1
  else
    MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" "C:/Users/Administrator/AppData/Local/Fishstrap/Fishstrap.exe" >/dev/null 2>&1
  fi
  echo "ATTEMPT $t: fishstrap iniciado $(date +%H:%M:%S)"
  ok=0; why="timeout"
  for i in $(seq 1 20); do            # ate' ~50 s: GetInfo expira em ~21 s, o cliente sobe depois
    sleep 2.5
    if [ "$(player)" -ge 1 ]; then ok=1; why="cliente_rodando"; break; fi
    L=$(ls -t "$LOGDIR"/*.log 2>/dev/null | head -1)
    if [ -n "$L" ] && [ "$L" != "$B" ] && grep -qE "SocketException|InvalidOperationException" "$L"; then
      why="falha_de_rede_no_log"; break
    fi
  done
  echo "ATTEMPT $t: $([ "$ok" = 1 ] && echo SUCESSO || echo FALHA) ($why, t~$((i*2))s)"
  if [ "$ok" = 1 ]; then
    echo "FISHSTRAP_OK: cliente rodando apos $t tentativa(s)"
    exit 0
  fi
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM Fishstrap.exe >/dev/null 2>&1
  sleep 2
done
echo "FISHSTRAP_FAIL: $TRIES tentativas sem subir o cliente."
echo "  causa medida: TCP/443 para os CDNs Roblox caindo (upstream) + Fishstrap sem retentativa propria."
echo "  caminho sem rede: bash roblox/tool/launch_client.sh (medido: cliente em 2 s)"
echo "  conferir/regravar os IPs: bash roblox/tool/fix_bootstrap_network.sh"
exit 1
