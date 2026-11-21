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

echo "== premissa: node + gate + servidor + MANIFESTO =="
if ! command -v "$NODE" >/dev/null 2>&1; then
  echo "verify-mcp: FAIL node ausente no PATH"; exit 1
fi
# v1.60 E1: a lista fixa de 6 modulos foi substituida pelo MANIFESTO gerado. Nenhum .js pode ficar
# fora da verificacao: se o manifesto nao existir, o gate nao roda (e o motivo e' impresso).
MANIFEST=roblox/mcp/mcp.manifest.json
if [ ! -f "$MANIFEST" ]; then
  echo "verify-mcp: FAIL manifesto ausente: $MANIFEST (node roblox/mcp/manifest.js --write)"; exit 1
fi
for f in "$GATE" roblox/mcp/manifest.js "$MANIFEST"; do
  if [ ! -f "$f" ]; then echo "verify-mcp: FAIL artefato ausente: $f"; exit 1; fi
done
if [ ! -f "$SRV" ]; then echo "verify-mcp: FAIL servidor implantado ausente: $SRV"; exit 1; fi

echo "== manifesto x diretorio x deploy (hash LF; modulo novo nao passa) =="
MAN_OUT=${HV_MCP_MANIFEST_LOG:-C:/hv/verify_mcp_manifest.txt}
"$NODE" roblox/mcp/manifest.js --check --deployed "$(dirname "$SRV")" > "$MAN_OUT" 2>&1
MAN_RC=$?
grep -E '^manifest:|^FAIL |^RESULTADO-MANIFEST' "$MAN_OUT" || true
MAN_LINE=$(grep -E '^RESULTADO-MANIFEST: ' "$MAN_OUT" | tail -1)
if [ -z "$MAN_LINE" ]; then
  echo "verify-mcp: FAIL manifesto nao publicou resultado (exit $MAN_RC)"; tail -10 "$MAN_OUT"; exit 1
fi
if [ "$MAN_RC" -eq 0 ]; then
  PASS=$((PASS+1)); echo "PASS manifesto cobre todos os .js e o deploy (${MAN_LINE#RESULTADO-MANIFEST: })"
else
  FAIL=$((FAIL+1)); echo "FAIL manifesto/deploy: $MAN_LINE (rode: node roblox/mcp/manifest.js --deploy)"
fi

echo "== gate (E1 + D1..D8) =="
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