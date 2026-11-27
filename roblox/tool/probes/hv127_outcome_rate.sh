#!/usr/bin/env bash
# hv127_outcome_rate.sh - v1.27: mede a TAXA de cada desfecho do map da hv1_native apos o fix de
# alinhamento (o desfecho deixou de ser estavel: medido 3 sabores).
#
#   bash roblox/tool/probes/hv127_outcome_rate.sh [N=3]
#
# Desfechos classificados por rodada:
#   RETORNOU_MORREU  : o DllMain retornou (observado=2) e o host morreu depois (exit != 0)
#   RETORNOU_VIVE    : o DllMain retornou e o host sobreviveu (exit=0)  <- caminho B desejado
#   NAO_COMPLETOU    : o stub nao completou (observado!=2); host vivo ou morto
# Saida final: HV127 OUTCOME total=<N> retornou=<k> vive=<m> nao_completou=<j>
set -u
cd "$(dirname "$0")/../../.." || exit 2
HV=${HV:-C:/hv}
INJ="$HV/injector_apc.exe"
BENCH="$HV/win32k_bench.exe"
DLL="$HV/hv1_native.dll"
N=${1:-3}
LOG="${TMPDIR:-/tmp}/hv127_out"
mkdir -p "$LOG" 2>/dev/null

retornou=0; vive=0; nao_comp=0; sem_alvo=0
for i in $(seq 1 "$N"); do
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  f="$LOG/run$i.log"; : > "$f"
  ( "$BENCH" 300000 > "$f" 2>&1 & )
  for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$f" && break; sleep 0.4; done
  pid=$(grep -o "pid=[0-9]*" "$f" | head -1 | cut -d= -f2)
  if [ -z "${pid:-}" ]; then echo "HV127 OUTCOME run=$i SEM_ALVO"; sem_alvo=$((sem_alvo+1)); continue; fi
  o="$LOG/run$i.map"
  "$INJ" --pid "$pid" --mode map --dll "$DLL" --veh > "$o" 2>&1
  obs=$(grep -oE "observado=[0-9-]+" "$o" | head -1 | cut -d= -f2)
  alive=$(grep -oE "alive_after=[01]" "$o" | head -1 | cut -d= -f2)
  exitc=$(grep -oE "exit=0x[0-9A-Fa-f]+" "$o" | head -1 | cut -d= -f2)
  cls=$(grep -oE "class=\[[A-Z]+\]" "$o" | head -1 | cut -d= -f2)
  rip=$(grep -oE "rip=0x[0-9A-Fa-f]+" "$o" | head -1 | cut -d= -f2)
  caso="NAO_COMPLETOU"
  if [ "${obs:-0}" = "2" ]; then retornou=$((retornou+1)); caso="RETORNOU_MORREU"; fi
  if [ "${obs:-0}" = "2" ] && [ "${alive:-0}" = "1" ]; then vive=$((vive+1)); caso="RETORNOU_VIVE"; fi
  if [ "${obs:-0}" != "2" ]; then nao_comp=$((nao_comp+1)); fi
  echo "HV127 OUTCOME run=$i caso=$caso observado=${obs:-?} host_alive=${alive:-?} exit=${exitc:-?} class=${cls:-?} rip=${rip:-?}"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
done

echo "HV127 OUTCOME total=$N retornou=$retornou vive=$vive nao_completou=$nao_comp sem_alvo=$sem_alvo"
if [ "$sem_alvo" -gt 0 ]; then echo "HV127 OUTCOME FAIL: $sem_alvo de $N rodadas nao mediram (alvo nao subiu)"; exit 2; fi
exit 0