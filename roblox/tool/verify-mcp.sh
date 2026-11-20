#!/usr/bin/env bash
# verify-mcp.sh — v1.55: gate do SERVIDOR MCP (hv2mcp) dentro do canonico.
#
# Roda roblox/mcp/mcpgate.js: cada criterio de aceite da ordem v1.55 (D1..D8) e' um check com numero
# medido. O gate tambem confere que o servidor IMPLANTADO (C:\hv\hv2mcp) e' o do repo — antes disto o
# MCP vivo e o repo podiam divergir sem nenhuma checagem (medido: repo v2.3.0 x implantado v2.4.0).
#
# Uso: bash roblox/tool/verify-mcp.sh [--no-build]
set -u
cd "$(dirname "$0")/../.." || exit 2
PASS=0; FAIL=0; SKIP=0
OUT=${HV_MCP_GATE_LOG:-C:/hv/verify_mcp_gate.txt}
# O log do gate NAO pode ser o mesmo arquivo do stdout da suite: run_tests.sh redireciona a saida da suite
# para MCP_OUT, e com o mesmo caminho o gate era truncado ("gate nao publicou RESULTADO-MCP (exit 0)").
NODE=${NODE:-node}
SRV=${HV2MCP_SERVER:-C:/hv/hv2mcp/server.js}
GATE=roblox/mcp/mcpgate.js

echo "== premissa: node + gate + servidor =="
if ! command -v "$NODE" >/dev/null 2>&1; then
  echo "verify-mcp: FAIL node ausente no PATH"; exit 1
fi
for f in "$GATE" roblox/mcp/ledger.js roblox/mcp/studio.js roblox/mcp/doctor.js roblox/mcp/selftest.js; do
  if [ ! -f "$f" ]; then echo "verify-mcp: FAIL artefato ausente: $f"; exit 1; fi
done
if [ ! -f "$SRV" ]; then echo "verify-mcp: FAIL servidor implantado ausente: $SRV"; exit 1; fi

echo "== gate (D1..D8) =="
"$NODE" "$GATE" --server "$SRV" > "$OUT" 2>&1
RC=$?
cat "$OUT" | grep -E '^(PASS|FAIL|SKIP|==)' || true
REAL=$(grep -E '^RESULTADO-MCP: ' "$OUT" | tail -1)
if [ -z "$REAL" ]; then
  echo "verify-mcp: FAIL gate nao publicou RESULTADO-MCP (exit $RC)"
  tail -20 "$OUT"
  exit 1
fi
PASS=$(echo "$REAL" | sed -n 's/.*: \([0-9]*\) PASS.*/\1/p')
FAIL=$(echo "$REAL" | sed -n 's/.*PASS \/ \([0-9]*\) FAIL.*/\1/p')
SKIP=$(echo "$REAL" | sed -n 's/.*FAIL \/ \([0-9]*\) SKIP.*/\1/p')
echo "    $REAL"
echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "${FAIL:-1}" -eq 0 ] && [ "$RC" -eq 0 ]