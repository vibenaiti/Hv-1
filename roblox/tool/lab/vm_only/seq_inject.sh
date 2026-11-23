#!/usr/bin/env bash
# seq_inject.sh — v1.70 PARTE 2.3: cenario "N injecoes consecutivas" (o que matava o cliente ~#10).
#
# Uso: bash seq_inject.sh <N> <loader.exe> <tag> [dll] [sleep_s]
#   Ex.: bash seq_inject.sh 14 C:/hv/hv_load.exe      v170_after
#        bash seq_inject.sh 14 C:/hv/hv_load_v169.exe v170_before
#
# Replay da ordem do corpus (list.txt, 1..N). Por injecao: deleta vm-proof.log (freshness),
# copia o script para vm_in.lua, roda o loader, espera, le o proof (pid/load_ret/pcall_ret) e
# checa liveness. Log: C:/hv/hv2out/<tag>.log (+ <tag>.json no fim).
set -u
N=${1:?N}; LOADER=${2:?loader}; TAG=${3:?tag}
DLL=${4:-C:/hv/vm-only.dll}
SLP=${5:-4}
HV=C:/hv
OUT="$HV/hv2out/$TAG.log"
JOUT="$HV/hv2out/$TAG.json"
mkdir -p "$HV/hv2out"
PID=${HV_SEQ_PID:-}
if [ -z "$PID" ]; then
  PID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH 2>/dev/null | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
fi
if [ -z "${PID:-}" ]; then echo "SEM CLIENTE"; exit 2; fi
printf '6' > "$HV/vm_stage.txt"

alive() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $1" /FO CSV /NH 2>/dev/null | grep -qi RobloxPlayerBeta; }
mem_k() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $1" /FO CSV /NH 2>/dev/null | sed -n '1s/.*","\([0-9,]*\) K.*/\1/p' | tr -d ','; }
dumps() { ls "$HV/crash" 2>/dev/null | wc -l; }

g() { sed -n "s/^$1=//p" "$HV/vm-proof.log" 2>/dev/null | head -1 | tr -d '\r'; }

echo "seq_inject tag=$TAG N=$N loader=$LOADER dll=$DLL pid=$PID sleep=$SLP inicio=$(date +%H:%M:%S)" | tee "$OUT"
D0=$(dumps); M0=$(mem_k "$PID"); MORTES=0; RUNS=0; ERR=0; FALHOU=0; NFEITO=0
I=0
while IFS= read -r NAME; do
  I=$((I+1))
  NAME="${NAME%$'\r'}"
  [ "$I" -gt "$N" ] && break
  SRC="$HV/corpus/$NAME"
  if [ ! -f "$SRC" ]; then echo "i=$I AUSENTE $NAME" | tee -a "$OUT"; continue; fi
  rm -f "$HV/vm-proof.log"
  cp "$SRC" "$HV/vm_in.lua"
  T0=$(date +%s)
  "$LOADER" "$PID" "$DLL" "user32.dll!PeekMessageW" --stage 3 --prot-after > "$HV/vm_load_$TAG-$I.log" 2>&1
  RC=$?
  sleep "$SLP"
  P_PID=$(g pid); LOAD=$(g load_ret); PCALL=$(g pcall_ret); PRINTS=$(g prints)
  PROT=$(sed -n 's/.*protect pos-load: .*final=\(0x[0-9A-Fa-f]*\).*/\1/p' "$HV/vm_load_$TAG-$I.log" | head -1)
  REUSE=$(sed -n 's/^REUSE=//p' "$HV/vm_load_$TAG-$I.log" | head -1 | tr -d '\r')
  A=nao; alive "$PID" && A=sim
  if [ "$A" = nao ]; then V=MORTO; MORTES=$((MORTES+1)); elif [ "$RC" != 0 ] || [ "$P_PID" != "$PID" ] || [ -z "$LOAD" ]; then V=INJECT_FALHOU; FALHOU=$((FALHOU+1)); elif [ "$PCALL" != 0 ]; then V=PCALL_ERR; ERR=$((ERR+1)); else V=RUNS; RUNS=$((RUNS+1)); fi
  M=$(mem_k "$PID"); T1=$(date +%s)
  echo "i=$I $NAME v=$V rc=$RC proof_pid=$P_PID load=$LOAD pcall=$PCALL prints=$PRINTS prot=$PROT reuse=${REUSE:-n/a} mem_k=$M secs=$((T1-T0)) alive=$A" | tee -a "$OUT"
  NFEITO=$I
  if [ "$A" = nao ]; then echo "CLIENTE MORTO na injecao #$I ($NAME) — abortando" | tee -a "$OUT"; break; fi
done < <(sed -n 's/^[0-9]*[[:space:]]*//p' "$HV/corpus/list.txt")
M1=$(mem_k "$PID"); D1=$(dumps); CV=nao; alive "$PID" && CV=sim
echo "FIM tag=$TAG injecoes=$NFEITO runs=$RUNS pcall_err=$ERR inject_falhou=$FALHOU mortes=$MORTES mem_k_antes=$M0 mem_k_depois=$M1 delta_mem_k=$((M1-M0)) dumps_antes=$D0 dumps_depois=$D1 cliente_vivo=$CV fim=$(date +%H:%M:%S)" | tee -a "$OUT"
printf '{"tag":"%s","n_alvo":%s,"injecoes":%s,"runs":%s,"pcall_err":%s,"inject_falhou":%s,"mortes":%s,"mem_k_antes":%s,"mem_k_depois":%s,"delta_mem_k":%s,"dumps_antes":%s,"dumps_depois":%s,"loader":"%s","dll":"%s","pid":%s}\n' \
  "$TAG" "$N" "$NFEITO" "$RUNS" "$ERR" "$FALHOU" "$MORTES" "$M0" "$M1" "$((M1-M0))" "$D0" "$D1" "$LOADER" "$DLL" "$PID" > "$JOUT"
echo "WROTE $JOUT"
exit 0
