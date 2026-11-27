#!/usr/bin/env python3
"""refuted_scan.py — v1.55 D1: nenhum modulo do repo referencia um offset com estado REFUTED na build VIVA.

Sem isto, a proxima tool que "so' precisa de um offset" volta a consumir uma rota que ja' custou 8 classes.
Le o ledger (C:/hv/hv-ledger.jsonl), pega os REFUTED da build viva (build_hash igual a da sessao, ou '*'),
e varre o fonte do repo. Sai 1 com a lista se algum modulo citar um deles.

Uso: refuted_scan.py [--verbose]
"""
import json
import os
import subprocess
import sys

REPO = os.environ.get("HV_REPO", r"C:\Users\Administrator\work\hv-1")
LEDGER = os.environ.get("HV2_LEDGER", r"C:/hv/hv-ledger.jsonl")
CTL = os.environ.get("HV2CTL", r"C:/hv/hv2ctl.exe")
EXTS = (".js", ".py", ".cpp", ".h", ".lua", ".luau", ".sh")
SKIP_DIRS = {"node_modules", ".git", "__pycache__", "hv2out"}


def live_build():
    try:
        out = subprocess.run([CTL, "smap"], capture_output=True, text=True, timeout=90).stdout
    except Exception:
        return "desconhecida"
    for line in reversed(out.splitlines()):
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except Exception:
            continue
        return (d.get("sess") or {}).get("build") or "desconhecida"
    return "desconhecida"


def refuted(build):
    names = set()
    try:
        with open(LEDGER, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    r = json.loads(line)
                except Exception:
                    continue
                if r.get("kind") == "offset" and r.get("state") == "REFUTED":
                    if r.get("build_hash") in (build, "*", None):
                        names.add(r.get("name"))
    except OSError:
        return set()
    # fixtures do gate (mcpgate.js) usam o namespace OFF_GATE_ e nao sao referencia de modulo
    return {n for n in names if n and not n.startswith("OFF_GATE_")}


def main():
    verbose = "--verbose" in sys.argv
    build = live_build()
    names = refuted(build)
    hits = []
    if names:
        for root, dirs, files in os.walk(REPO):
            dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
            for fn in files:
                if not fn.endswith(EXTS):
                    continue
                p = os.path.join(root, fn)
                try:
                    with open(p, "r", encoding="utf-8", errors="replace") as f:
                        txt = f.read()
                except OSError:
                    continue
                for n in names:
                    if n in txt:
                        hits.append((n, os.path.relpath(p, REPO)))
    print("REFUTED scan build=%s refutados=%d hits=%d" % (build, len(names), len(hits)))
    for n, p in hits[:20]:
        print("  REF %s em %s" % (n, p))
    if verbose:
        for n in sorted(names):
            print("  refutado: %s" % n)
    return 0 if not hits else 1


if __name__ == "__main__":
    sys.exit(main())