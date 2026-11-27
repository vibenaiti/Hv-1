#!/usr/bin/env bash
# bg-run.sh — executor de comando longo com PROPAGACAO DO EXIT CODE REAL.
#
# Defeito medido que isto fecha (E3 #1): o padrao `cmd > log; echo EXIT=$? >> log` faz o PROCESSO DE
# BACKGROUND terminar com status 0 (o $? e' do echo), entao "completed normally" virava falso positivo
# de sucesso mesmo com a suite falhando (medido na v1.60: log dizia EXIT=1 e a notificacao dizia exit 0).
#
# Padrao correto:
#   bash roblox/tool/bg-run.sh <log> -- <comando> [args...]
# Faz: roda o comando com stdout+stderr no log, escreve a linha "EXIT=<rc>" no MESMO log e SAI com rc.
#
# Uso programatico (terminal background): `bash roblox/tool/bg-run.sh C:/hv/log.txt -- bash scripts/run_tests.sh`
# Nunca use `; echo EXIT=$? >> log` sem `exit $rc` depois.
set -u
if [ "$#" -lt 3 ] || [ "$2" != "--" ]; then
  echo "uso: bg-run.sh <log> -- <comando> [args...]" >&2
  exit 2
fi
LOG="$1"; shift 2
mkdir -p "$(dirname "$LOG")" 2>/dev/null || true
: > "$LOG"
"$@" >> "$LOG" 2>&1
RC=$?
printf 'EXIT=%s\n' "$RC" >> "$LOG"
exit "$RC"