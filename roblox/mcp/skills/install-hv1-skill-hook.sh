#!/usr/bin/env bash
# install-hv1-skill-hook.sh — acopla a skill hv2mcp-basics ao fluxo do Hermes.
# Idempotente: copia o hook, garante a entrada na allowlist e registra o hook em pre_llm_call.
set -u
H="${HERMES_HOME:-C:/Users/Administrator/AppData/Local/hermes}"
H="${H//\\//}"
SRC="$(cd "$(dirname "$0")" && pwd)/hv1_skill_hook.py"
SRC="${SRC//\\//}"
DST="$H/agent-hooks/hv1_skill.py"
NOSTOP="$H/agent-hooks/nostop_llm.py"
[ -f "$SRC" ] || { echo "FAIL hook source ausente: $SRC"; exit 1; }
mkdir -p "$H/agent-hooks"
cp -f "$SRC" "$DST"
chmod +x "$DST" 2>/dev/null || true
echo "hook: $DST"

# allowlist: string exata do comando (o Hermes exige consentimento por comando)
PY_BIN="${HVPY:-C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe}"
[ -x "$PY_BIN" ] || PY_BIN="python"
ALLOW="$H/shell-hooks-allowlist.json"
"$PY_BIN" - "$ALLOW" "$NOSTOP" "$DST" <<'PY'
import json, sys
p, nostop, skill = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    d = json.load(open(p, encoding='utf-8'))
except Exception:
    d = {"approvals": []}
a = d.setdefault("approvals", [])
for cmd in (nostop, skill):
    if not any(x.get("event") == "pre_llm_call" and x.get("command") == cmd for x in a):
        a.append({"event": "pre_llm_call", "command": cmd})
json.dump(d, open(p, 'w', encoding='utf-8'), indent=2)
print("allowlist: ok (%d approvals)" % len(a))
PY

# registra os DOIS hooks; caminhos com '/' para o JSON do config nao virar escape
hermes config set hooks.pre_llm_call "[{\"command\":\"$NOSTOP\",\"timeout\":15},{\"command\":\"$DST\",\"timeout\":10}]"
hermes hooks doctor 2>&1 | tail -12
hermes hooks list 2>&1 | sed -n '/pre_llm_call/,+4p'