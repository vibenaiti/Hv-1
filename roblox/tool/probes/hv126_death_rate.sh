#!/usr/bin/env bash
# hv126_death_rate.sh - v1.26b: mede QUANTAS VEZES a bancada morre depois de executar o DllMain da
# hv1_native.dll mapeada a mao. Janela de observacao de 60 s, amostragem a cada 2 s.
#
#   bash roblox/tool/probes/hv126_death_rate.sh [N=3] [JANELA=60]
#
# Saida por rodada: HV126 RATE run=<i> morreu_em=<Ns|vivo> PID=<pid>
# Saida final:      HV126 RATE total=<N> mortas=<M> vivas=<V> janela=<J>s
set -u
cd "$(dirname "$0")/../../.." || exit 2
HV=${HV:-C:/hv}
INJ="$HV/injector_apc.exe"
BENCH="$HV/win32k_bench.exe"
DLL="$HV/hv1_native.dll"
N=${1:-3}
JANELA=${2:-60}
LOG="${TMPDIR:-/tmp}/hv126_rate"
mkdir -p "$LOG" 2>/dev/null

mortas=0; vivas=0; sem_alvo=0
for i in $(seq 1 "$N"); do
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  f="$LOG/run$i.log"; : > "$f"
  ( "$BENCH" 900000 > "$f" 2>&1 & )
  for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$f" && break; sleep 0.4; done
  pid=$(grep -o "pid=[0-9]*" "$f" | head -1 | cut -d= -f2)
  if [ -z "${pid:-}" ]; then echo "HV126 RATE run=$i SEM_ALVO"; sem_alvo=$((sem_alvo+1)); continue; fi
  "$INJ" --pid "$pid" --mode map --dll "$DLL" --peb-register > "$LOG/run$i.map" 2>&1
  dmap=$(grep -oE "dllmain_retornou=[01]" "$LOG/run$i.map" | head -1)
  morreu="vivo"
  t=0
  while [ "$t" -lt "$JANELA" ]; do
    sleep 2
    t=$((t+2))
    if ! tasklist.exe /fi "pid eq $pid" /fo csv /nh 2>/dev/null | grep -q "$pid"; then
      morreu="${t}s"
      break
    fi
  done
  if [ "$morreu" = "vivo" ]; then vivas=$((vivas+1)); else mortas=$((mortas+1)); fi
  echo "HV126 RATE run=$i pid=$pid $dmap morreu_em=$morreu"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
done

echo "HV126 RATE total=$N mortas=$mortas vivas=$vivas sem_alvo=$sem_alvo janela=${JANELA}s"
if [ "$sem_alvo" -gt 0 ]; then
  echo "HV126 RATE FAIL: $sem_alvo de $N rodadas nao mediram (alvo nao subiu)"
  exit 2
fi
if [ "$mortas" -gt 0 ]; then echo "HV126 RATE VERDICT morreu em $mortas/$N"; else echo "HV126 RATE VERDICT nao morreu em $N/$N"; fi