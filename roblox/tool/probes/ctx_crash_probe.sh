#!/usr/bin/env bash
# ctx_crash_probe.sh — v1.23: mede se o CONTEXT MALFORMADO (padrao v1.18..v1.21) derruba o alvo e se o
# CONTEXT INTEGRAL nao derruba. O alvo (win32k_bench) termina SOZINHO (sem taskkill), entao o exit code
# e' do processo, nao do matador:
#   exit 0   = completou o pump e imprimiu "WB DONE"
#   exit != 0 = morreu antes (crash/kill)
#
#   bash roblox/tool/probes/ctx_crash_probe.sh [N=3]
set -u
cd "$(dirname "$0")/../../.." || exit 2
HV=${HV:-C:/hv}
INJ="$HV/injector_apc.exe"
BENCH="$HV/win32k_bench.exe"
N=${1:-3}
LOG="${TMPDIR:-/tmp}/hv123_crashprobe"
mkdir -p "$LOG" 2>/dev/null

one_run() { # $1 = rotulo  $2 = args extras do injetor
  local label=$1; shift
  local f="$LOG/${label}_$$_$RANDOM.log"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  : > "$f"
  ( "$BENCH" 4000 > "$f" 2>&1 & echo $! > "$f.pid" )
  local i
  for i in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$f" && break; sleep 0.3; done
  local pid
  pid=$(grep -o "pid=[0-9]*" "$f" | head -1 | cut -d= -f2)
  if [ -z "${pid:-}" ]; then echo "$label SEM_ALVO"; return; fi
  local out
  out=$("$INJ" --pid "$pid" --mode ctx "$@" 2>&1 | grep -E "V123 CTX(A|B|F|VERDICT)" | tr '\n' ' ')
  # espera o alvo terminar sozinho (4 s de pump + folga)
  local w=0
  while [ "$w" -lt 60 ]; do
    tasklist.exe /fi "pid eq $pid" /fo csv /nh 2>/dev/null | grep -q "$pid" || break
    sleep 0.2; w=$((w+1))
  done
  local done_mark=0
  grep -q "WB DONE" "$f" && done_mark=1
  local alive=0
  tasklist.exe /fi "pid eq $pid" /fo csv /nh 2>/dev/null | grep -q "$pid" && alive=1
  echo "$label pid=$pid vivo_no_fim=$alive WB_DONE=$done_mark | $out"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
}

echo "== braco INTEGRAL (CONTEXT_ALL), $N execucoes =="
for i in $(seq 1 "$N"); do one_run "integral$i"; done
echo "== braco MALFORMADO (--arm-b: CONTROL + Rip, campos zerados), $N execucoes =="
for i in $(seq 1 "$N"); do one_run "malformado$i" --arm-b; done
one_run_legacy() { # padrao v1.18..v1.21: CONTROL+zero, sem restaurar (esperado: o alvo morre)
  local f="$LOG/legacy_$$_$RANDOM.log"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  : > "$f"
  ( "$BENCH" 6000 > "$f" 2>&1 & )
  local i
  for i in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$f" && break; sleep 0.3; done
  local pid
  pid=$(grep -o "pid=[0-9]*" "$f" | head -1 | cut -d= -f2)
  if [ -z "${pid:-}" ]; then echo "legacy SEM_ALVO"; return; fi
  local out
  out=$("$INJ" --pid "$pid" --mode legacy 2>&1 | grep -E "V123 LEGACY" | tr '\n' ' ')
  local w=0
  while [ "$w" -lt 60 ]; do
    tasklist.exe /fi "pid eq $pid" /fo csv /nh 2>/dev/null | grep -q "$pid" || break
    sleep 0.2; w=$((w+1))
  done
  local alive=0
  tasklist.exe /fi "pid eq $pid" /fo csv /nh 2>/dev/null | grep -q "$pid" && alive=1
  local d=0
  grep -q "WB DONE" "$f" && d=1
  echo "legacy$1 pid=$pid vivo_no_fim=$alive WB_DONE=$d | $out"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
}

echo "== braco LEGACY (padrao v1.18..v1.21: CONTROL+zero, sem restaurar), $N execucoes =="
for i in $(seq 1 "$N"); do one_run_legacy "$i"; done
echo "== fim (logs em $LOG) =="