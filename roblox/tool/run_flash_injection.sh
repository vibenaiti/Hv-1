#!/usr/bin/env bash
# run_flash_injection.sh - P1.2b: dispara a injecao flash e colhe o veredito do luau_load.
#
# Ordem (cada passo com pre-condicao MEDIDA, nao presumida):
#   0. (opcional) sobe o cliente com -place:<id> e espera o pid existir;
#   1. findstate.py -> lua_State do jogo (T1..T5; a ponte e' por processo, nunca reaproveitada);
#   2. probe_wait.py em laco de 50 ms -> janela em que as 4 ancoras de codigo estao legiveis;
#   3. hv_b1.exe --inject-flash (detour em cascata: estagio 0 = chunk invalido, estagio 1 = chunk W);
#   4. espera o flash_result.json e imprime o resumo.
#
# Uso: bash roblox/tool/run_flash_injection.sh [--pid N] [--launch] [--chunk F] [--out F]
#                                                [--shm NOME] [--timeout-ms N] [--period-ms N]
# Exit: 0 = cenario A (eax==0), 3 = cenario B, 4 = cenario C/timeout, 2 = pre-condicao falhou.
set -u
cd "$(dirname "$0")/../.." || exit 2

PY="${PY:-C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe}"
HV="${HV:-C:/hv}"
CLIENT="${CLIENT:-C:/Users/Administrator/AppData/Local/Fishstrap/Versions/version-4ea8e85481e34f46/RobloxPlayerBeta.exe}"
PLACE="${PLACE:-137629355240872}"
CHUNK="${CHUNK:-$HV/canary_aux.w.luac}"
OUT="${OUT:-$HV/flash_result.json}"
SHM="${SHM:-Global\\hv1_result}"
TMO=5000
PERIOD=50
PID=0
LAUNCH=0

while [ $# -gt 0 ]; do
  case "$1" in
    --pid)        PID="$2"; shift 2;;
    --launch)     LAUNCH=1; shift;;
    --chunk)      CHUNK="$2"; shift 2;;
    --out)        OUT="$2"; shift 2;;
    --shm)        SHM="$2"; shift 2;;
    --timeout-ms) TMO="$2"; shift 2;;
    --period-ms)  PERIOD="$2"; shift 2;;
    *) echo "arg desconhecido: $1" >&2; exit 2;;
  esac
done

say() { echo "[flash] $*"; }

# ---- 0. cliente: pid existente ou partida explicita
if [ "$PID" = "0" ]; then
  PID=$(tasklist 2>/dev/null | grep -i '^RobloxPlayerBeta.exe' | awk '{print $2}' | head -1)
fi
if [ "$PID" = "0" ] || [ -z "$PID" ]; then
  if [ "$LAUNCH" = "1" ]; then
    say "nenhum cliente vivo; subindo $CLIENT -place:$PLACE"
    ( "$CLIENT" -place:"$PLACE" >/dev/null 2>&1 & )
    for _ in $(seq 1 120); do
      sleep 0.5
      PID=$(tasklist 2>/dev/null | grep -i '^RobloxPlayerBeta.exe' | awk '{print $2}' | head -1)
      [ -n "${PID:-}" ] && [ "$PID" != "0" ] && break
    done
  fi
fi
if [ -z "${PID:-}" ] || [ "$PID" = "0" ]; then
  say "PRECONDICAO FALHOU: sem cliente e --launch nao pedido"
  exit 2
fi
say "pid=$PID"

if [ ! -f "$CHUNK" ]; then
  say "PRECONDICAO FALHOU: chunk '$CHUNK' ausente (gere com gen_canary.py)"
  exit 2
fi
say "chunk=$CHUNK bytes=$(wc -c < "$CHUNK")"

# ---- 1. lua_State do jogo (por processo; medido agora, nunca herdado)
STATE_JSON=$("$PY" roblox/tool/probes/findstate.py "$PID" 2>/dev/null)
STATE=$("$PY" -c "
import json,sys
try: d=json.loads(sys.argv[1])
except Exception: print(0); sys.exit(0)
sv=[s for s in d.get('survivors',[]) if s.get('t4_game_vm')] or d.get('survivors',[])
print(sv[0]['state_va'] if sv else 0)
" "$STATE_JSON")
if [ "$STATE" = "0" ] || [ -z "$STATE" ]; then
  say "PRECONDICAO FALHOU: findstate nao devolveu lua_State (cliente sem VM de jogo?)"
  echo "$STATE_JSON" | head -3
  exit 2
fi
say "state_va=$(printf '0x%X' "$STATE")"

# ---- 2. janela de legibilidade (laco interno de $PERIOD ms)
say "esperando 4/4 ancoras legiveis a cada ${PERIOD}ms (timeout ${TMO}ms)"
"$PY" roblox/tool/probes/probe_wait.py "$PID" --period-ms "$PERIOD" --timeout-ms "$TMO" --quiet > /tmp/hv_probe_wait.json 2>&1
PW=$?
tail -1 /tmp/hv_probe_wait.json
if [ $PW -ne 0 ]; then
  say "PRECONDICAO FALHOU: ancoras nao legiveis (probe_wait rc=$PW)"
  exit 2
fi

# ---- 3. injecao flash
rm -f "$OUT"
say "injetando (shm=$SHM out=$OUT timeout=${TMO}ms)"
"$HV/hv_b1.exe" "$PID" --inject-flash --state "0x$(printf '%X' "$STATE")" \
  --chunk "$CHUNK" --shm "$SHM" --out "$OUT" --timeout-ms "$TMO"
RC=$?

# ---- 4. resultado
for _ in $(seq 1 40); do
  [ -f "$OUT" ] && break
  sleep 0.1
done
if [ ! -f "$OUT" ]; then
  say "SEM JSON: cenario C (nenhum resultado publicado)"
  exit 4
fi
say "resultado:"
sed -n '1,200p' "$OUT"

CEN=$("$PY" -c "
import json,sys
d=json.load(open(sys.argv[1]))
print(d.get('cenario','C'))
" "$OUT")
case "$CEN" in
  A) exit 0;;
  B) exit 3;;
  *) exit 4;;
esac