#!/usr/bin/env python
"""pre_llm_call hook: injeta a skill hv2mcp-basics em tarefas hv-1.

Payload (stdin, JSON): {"hook_event_name","session_id","cwd","profile",
                        "extra":{"user_message", "conversation_history", ...}}
Saida (stdout, JSON): {"context": "<texto>"} ou {}

Regras:
- detecta Roblox/hv-1/hv2mcp/hv_*/DataModel/DM/memoria/crash/place/bench/needle/oracle/offset;
- injeta o texto COMPLETO na primeira mensagem hv-1 da sessao e um LEMBRETE compacto depois;
- `#HV1_NOSKILL` no inicio da mensagem desliga (usado no A/B de orientacao);
- fail-open: qualquer erro devolve {}; nunca derruba o turno;
- mede ms/chars e grava C:/hv/hv2out/hv1_skill_hook.jsonl.
"""
import json
import os
import re
import sys
import time
from pathlib import Path

HV_ROOT = os.environ.get("HV_ROOT", r"C:\hv")
REPO = os.environ.get("HV_REPO", r"C:\Users\Administrator\work\hv-1")
SKILL = Path(os.environ.get("HV1_SKILL_FILE", str(Path(REPO) / "roblox" / "mcp" / "skills" / "hv2mcp-basics.md")))
STATE_DIR = Path(HV_ROOT) / "hv2out" / "hv1-skill-state"
LOG = Path(HV_ROOT) / "hv2out" / "hv1_skill_hook.jsonl"

MARK_START = "===== HV2MCP BASICS (project skill) ====="
MARK_END = "===== fim HV2MCP BASICS ====="
COMPACT = (
    "HV2MCP-BASICS ativo (lembrete): estado antes de acao (hv_client status -> hv_where -> hv_target); "
    "leitura hv_read/hv_needle(oracle,start/end); escrita so com dry_run + target_id/prova + backup/undo, "
    "NUNCA va:dm; crash hv_crash->hv_crash_analyze->hv_doctor; validar hv_selftest/verify-mcp/verify-all/run_tests. "
    "Armadilhas: bench permite mutacao, dry_run nao escreve, session_age_s != cache_age_ms, join do cliente e manual (403)."
)

# v1.68 (#0.5): 'roblox' solto nao e' mais gatilho FORTE (disparava FULL em mensagem de arte do
# ActionMMO). 'robloxplayerbeta'/'fishstrap' seguem fortes; sem termo forte, exige 2+ contextuais.
STRONG = re.compile(
    r"\b(?:hv-?1|hv2mcp|hv2\b|hv_[a-z0-9_]+|robloxplayerbeta|fishstrap|datamodel|data\s*model|place_id|verify-mcp|hv_selftest)\b",
    re.IGNORECASE,
)
CTX = re.compile(
    r"\b(?:dm|crash|mem[oó]ria|mcp|cliente|place|bench|needle|oracle|offset|selftest|manifest|prova|target_id)\b",
    re.IGNORECASE,
)


def user_message(payload):
    extra = payload.get("extra") or {}
    for key in ("user_message", "message", "prompt"):
        v = extra.get(key)
        if isinstance(v, str) and v.strip():
            return v
    hist = extra.get("conversation_history")
    if isinstance(hist, list):
        for m in reversed(hist):
            if isinstance(m, dict) and m.get("role") == "user" and isinstance(m.get("content"), str):
                return m["content"]
    return ""


def matched(msg):
    text = (msg or "")[:6000]
    strong = sorted(set(x.lower() for x in STRONG.findall(text)))
    ctx = sorted(set(x.lower() for x in CTX.findall(text)))
    return (len(strong) > 0 or len(ctx) >= 2), strong, ctx


def state_file(payload):
    sid = str(payload.get("session_id") or "nosession")
    sid = re.sub(r"[^A-Za-z0-9_.-]+", "_", sid)[:120]
    return STATE_DIR / (sid + ".json")


def main():
    t0 = time.time()
    payload = {}
    try:
        raw = sys.stdin.read()
        payload = json.loads(raw) if raw.strip() else {}
    except Exception:
        payload = {}
    msg = user_message(payload)
    hit, strong, ctx = matched(msg)
    mode = "skipped"
    out = None
    try:
        if os.environ.get("HV1_SKILL_DISABLE") == "1":
            mode = "skipped_env"
        elif msg.strip().startswith("#HV1_NOSKILL"):
            mode = "skipped_marker"
        elif hit:
            SF = state_file(payload)
            seen = False
            try:
                seen = json.loads(SF.read_text(encoding="utf-8")).get("full") is True
            except Exception:
                seen = False
            if not seen:
                text = SKILL.read_text(encoding="utf-8", errors="replace").strip()
                if text:
                    out = {"context": MARK_START + "\n" + text + "\n" + MARK_END}
                    mode = "full"
                    try:
                        STATE_DIR.mkdir(parents=True, exist_ok=True)
                        SF.write_text(json.dumps({"full": True, "ts": int(time.time())}), encoding="utf-8")
                    except Exception:
                        pass
            if out is None:
                out = {"context": MARK_START + "\n" + COMPACT + "\n" + MARK_END}
                mode = "compact"
    except Exception:
        out = None
        mode = "error"
    ms = round((time.time() - t0) * 1000.0, 2)
    chars = len(out["context"]) if out else 0
    try:
        LOG.parent.mkdir(parents=True, exist_ok=True)
        with LOG.open("a", encoding="utf-8") as f:
            f.write(json.dumps({"ts": int(time.time() * 1000), "session": payload.get("session_id"),
                                "mode": mode, "chars": chars, "ms": ms, "strong": strong, "ctx": ctx,
                                "msg_len": len(msg)}, ensure_ascii=False) + "\n")
    except Exception:
        pass
    sys.stdout.write(json.dumps(out if out else {}, ensure_ascii=True))
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()