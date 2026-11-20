#!/usr/bin/env bash
# client_ready.sh - v1.28 (Gate 0): o cliente esta' vivo E LEGIVEL?
#
#   bash roblox/tool/probes/client_ready.sh [TENTATIVAS=4] [INTERVALO_S=15]
#
# Criterio (ordem do dono): RobloxPlayerBeta.exe rodando E aob_live.py <pid> dm -> ok:true com
# place_id != 0. Menu/loading (dm=0) nao mede nada -> o probe diz MENU e sai != 0.
# A espera e' um POLL de condicao (para no primeiro sucesso), nao um sleep cego.
set -u
cd "$(dirname "$0")/../../.." || exit 2
INNER=${1:-4}
GAP=${2:-15}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"

pid=$(tasklist /fi "imagename eq ${HV_CLIENT_IMAGE:-RobloxPlayerBeta.exe}" /fo csv /nh 2>/dev/null \
      | awk -F'","' '{print $2}' | tr -d '"' | head -1)
if [ -z "${pid:-}" ]; then echo "CLIENT_READY pid=NENHUM (${HV_CLIENT_IMAGE:-RobloxPlayerBeta.exe} nao esta' rodando)"; exit 2; fi

# ---------------------------------------------------------------------------
# v1.38 D1/D2: caminho NOVO (régua consertada). O placeId E o universeId vem do LOG do proprio cliente
# (fonte independente de memoria) e a memoria apenas CONFIRMA, via dm_resolve.py:
#   [dm+0x1A0]==placeId  E  [dm+0x198]==universeId  E  [dm+0x168] tem nome "Workspace"
# Contraprova de nao-vacuidade: HV_FAKE_UNIVERSE=<n> troca o universeId esperado e o gate TEM de reprovar.
lognew=$(ls -t /c/Users/Administrator/AppData/Local/Roblox/logs/*_Player_*_last.log 2>/dev/null | head -1)
if [ -n "${lognew:-}" ]; then
  joinline=$(grep -a "GameJoinLoadTime" "$lognew" 2>/dev/null | tail -1)
  lplace=$(echo "$joinline" | grep -aoE "placeid:[0-9]+" | head -1 | cut -d: -f2)
  luni=$(echo "$joinline" | grep -aoE "universeid:[0-9]+" | head -1 | cut -d: -f2)
  [ -n "${HV_FAKE_UNIVERSE:-}" ] && luni="$HV_FAKE_UNIVERSE"
  if [ -n "${lplace:-}" ] && [ -n "${luni:-}" ]; then
    d=$("$PY" roblox/tool/probes/dm_resolve.py "$pid" "$lplace" "$luni" 900 2>/dev/null | tail -3)
    if echo "$d" | grep -q "VERDICT DM_OK"; then
      echo "CLIENT_READY tentativa=1 pid=$pid log_place=$lplace log_universe=$luni"
      echo "CLIENT_READY D1 $(echo "$d" | grep 'DM_OK dm=' | head -1)"
      echo "CLIENT_READY VERDICT jogando (pid=$pid; decidiu por D1: log do cliente + memoria validada)"
      exit 0
    fi
    echo "CLIENT_READY D1 sem DM (place=$lplace universe=$luni) -> caindo para a cadeia antiga (aob_live)"
  fi
fi
# ---------------------------------------------------------------------------

i=1
while [ "$i" -le "$INNER" ]; do
  r=$("$PY" roblox/tool/probes/aob_live.py "$pid" dm 2>/dev/null)
  line=$("$PY" -c "
import json,sys
try:
    d = json.loads(sys.argv[1])
except Exception:
    d = {}
print('ok=%s place_id=%s datamodel=%s regions=%s readable=%s' % (
    d.get('ok'), d.get('place_id'), d.get('datamodel'), d.get('regions'), d.get('readable_bytes')))
" "$r")
  echo "CLIENT_READY tentativa=$i pid=$pid $line"
  case "$line" in
    ok=True\ place_id=*) case "$line" in *place_id=0\ *) ;; *) echo "CLIENT_READY VERDICT jogando (pid=$pid)"; exit 0;; esac ;;
  esac
  if [ "$i" -lt "$INNER" ]; then
    # espera limitada, sem forkar processo e sem queimar CPU: read -t num fluxo que NAO da' EOF
    # (/dev/null retorna na hora, medido: duracao_s=0 com GAP=3) — /dev/zero mantem o read bloqueado ate'
    # o timeout vencer.
    read -t "$GAP" -r _ < /dev/zero 2>/dev/null || true
  fi
  i=$((i+1))
done
echo "CLIENT_READY VERDICT MENU_OU_LOADING (pid=$pid dm=0) -> a rodada nao mede; abrir um place/jogo e repetir"
exit 1