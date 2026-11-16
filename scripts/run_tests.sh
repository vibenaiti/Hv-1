#!/usr/bin/env bash
# run_tests.sh — comando canonico de verificacao do repo (detector do Hermes: scripts/run_tests.sh).
# Roda as duas suites reais; exit != 0 se qualquer uma falhar.
set -u
cd "$(dirname "$0")/.." || exit 1
PROD_OUT=${PROD_OUT:-C:/hv/run_tests_prod.txt}
ALL_OUT=${ALL_OUT:-C:/hv/run_tests_all.txt}

echo "== verify-prod (build + 113 checagens) =="
bash roblox/tool/verify-prod.sh > "$PROD_OUT" 2>&1; PROD=$?
grep -E '^TOTAL' "$PROD_OUT" || tail -3 "$PROD_OUT"

echo "== verify-all (canonica: build, notas, canario, repo) =="
NOTES=release-notes-v3.5.45.md bash roblox/tool/verify-all.sh > "$ALL_OUT" 2>&1; ALL=$?
grep -E '^RESULTADO' "$ALL_OUT" || tail -3 "$ALL_OUT"

echo "run_tests: verify-prod=$PROD verify-all=$ALL"
[ "$PROD" -eq 0 ] && [ "$ALL" -eq 0 ]