#!/usr/bin/env bash
# r6_full_scan.sh — E2-R6 (v1.35): cobertura de 100% do heap RW privado em passadas de regioes,
# gravando resultado parcial a cada passada (para nao perder progresso em timeout).
#
# Uso: bash roblox/tool/probes/r6_full_scan.sh <pid> [regioes_por_passada]
# Saida: uma linha por passada em $OUT, e o resumo no fim.
set -u
PID=${1:?pid}
STEP=${2:-350}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
OUT=${OUT:-C:/hv/r6_full_scan.txt}
: > "$OUT"
T0=$(date +%s)
FROM=0
TOTAL_LINKS=0
TOTAL_PAGES=0
for pass in $(seq 1 40); do
  TO=$((FROM + STEP))
  LOG=$(bash -c "timeout 300 \"$PY\" roblox/tool/probes/vm_link.py $PID 100000000 $FROM $TO 2>&1" || true)
  PAGES=$(echo "$LOG" | sed -n 's/.*paginas=\([0-9]*\).*/\1/p' | head -1)
  LINKS=$(echo "$LOG" | sed -n 's/.*ligados=\([0-9]*\).*/\1/p' | tail -1)
  IDS=$(echo "$LOG" | sed -n 's/.*ids_\\0Signal\\0=\([0-9]*\).*/\1/p' | head -1)
  [ -z "${PAGES:-}" ] && PAGES=0
  [ -z "${LINKS:-}" ] && LINKS=0
  TOTAL_PAGES=$((TOTAL_PAGES + PAGES))
  TOTAL_LINKS=$((TOTAL_LINKS + LINKS))
  echo "PASS $pass regs=$FROM..$TO paginas=$PAGES ids=$IDS ligados=$LINKS T=$(( $(date +%s) - T0 ))s" | tee -a "$OUT"
  # fim quando a passada nao leu nada (passou do total de regioes)
  [ "$PAGES" -eq 0 ] && break
  FROM=$TO
done
echo "R6 RESUMO paginas_total=$TOTAL_PAGES ligados_total=$TOTAL_LINKS tempo_s=$(( $(date +%s) - T0 ))" | tee -a "$OUT"