#!/usr/bin/env python3
"""verdict.py - fonte de verdade do HV-2: script externo rodou + UI apareceu + feature funcionou.

Por que existe: contagem de nomes (UNC/sUNC) mede *presenca de API*, nao resultado. A metrica
que interessa e' executar um script externo de verdade e ter tres fatos medidos/observados:

  1. ran      - o script carregou e executou (evidencia obrigatoria: arquivo de log nao vazio)
  2. ui       - a GUI do script apareceu na tela            (veredito do dono)
  3. feature  - uma feature declarada do script funcionou    (veredito do dono)

"funciona" = ran && ui && feature. Qualquer coisa abaixo disso e' estado nomeado, nao sucesso.
A trava central: record --ran yes exige --evidence apontando para um arquivo existente e nao
vazio. Sem esse arquivo o registro e' recusado (fail closed) - nao existe "acho que rodou".

Uso:
  python verdict.py freeze  [--root C:/hv/corpus] [--ledger C:/hv/verdicts]
  python verdict.py pending [--ledger ...]
  python verdict.py record --name X --ran yes --ui yes --feature yes --evidence C:/hv/logs/x.txt
  python verdict.py report  [--json]
  python verdict.py show --name X

Sem dependencia externa. Neste host: "C:\\...\\Blender 5.3\\5.3\\python\\bin\\python.exe".
"""
import argparse
import datetime
import hashlib
import json
import os
import sys

DEF_ROOT = "C:/hv/corpus"
DEF_LEDGER = "C:/hv/verdicts"
MANIFEST = "corpus.json"
VERDICTS = "verdicts.jsonl"


def now():
    return datetime.datetime.now().astimezone().isoformat(timespec="seconds")


def die(msg, code=2):
    print(json.dumps({"ok": False, "error": msg}, ensure_ascii=False))
    sys.exit(code)


def sha256_file(p, bufsize=1 << 20):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        while True:
            b = f.read(bufsize)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def paths(ledger):
    return (os.path.join(ledger, MANIFEST), os.path.join(ledger, VERDICTS))


def load_manifest(ledger):
    mp, _ = paths(ledger)
    if not os.path.isfile(mp):
        die("manifesto ausente: rode 'freeze' primeiro (%s)" % mp)
    with open(mp, encoding="utf-8") as f:
        return json.load(f)


def load_verdicts(ledger):
    _, vp = paths(ledger)
    out = []
    if os.path.isfile(vp):
        with open(vp, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    out.append(json.loads(line))
    return out


def latest_by_name(verdicts):
    last = {}
    for v in verdicts:
        last[v["name"]] = v  # append-only: o ultimo vence
    return last


def cmd_freeze(a):
    root = os.path.abspath(a.root)
    if not os.path.isdir(root):
        die("corpus inexistente: %s" % root)
    entries = []
    for dirpath, _dirs, files in os.walk(root):
        for fn in sorted(files):
            if not (fn.lower().endswith(".lua") or fn.lower().endswith(".luau")):   # .luau: projetos Wave usam
                continue
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, root).replace("\\", "/")
            entries.append({"name": rel, "bytes": os.path.getsize(full), "sha256": sha256_file(full)})
    entries.sort(key=lambda e: e["name"])
    if not entries:
        die("nenhum .lua/.luau em %s" % root)
    os.makedirs(a.ledger, exist_ok=True)
    mp, _ = paths(a.ledger)
    doc = {"created": now(), "root": root, "count": len(entries),
           "total_bytes": sum(e["bytes"] for e in entries), "scripts": entries}
    with open(mp, "w", encoding="utf-8") as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
    print(json.dumps({"ok": True, "manifest": mp, "count": len(entries),
                      "total_bytes": doc["total_bytes"],
                      "bytes_min": min(e["bytes"] for e in entries),
                      "bytes_max": max(e["bytes"] for e in entries)}, ensure_ascii=False))
    return 0


def cmd_pending(a):
    man = load_manifest(a.ledger)
    last = latest_by_name(load_verdicts(a.ledger))
    names = [e["name"] for e in man["scripts"]]
    pend = [n for n in names if n not in last]
    print(json.dumps({"ok": True, "total": len(names), "com_veredito": len(names) - len(pend),
                      "pendentes": len(pend), "nomes": pend}, ensure_ascii=False, indent=1))
    return 0


def cmd_record(a):
    man = load_manifest(a.ledger)
    names = {e["name"] for e in man["scripts"]}
    if a.name not in names:
        die("script '%s' nao esta no corpus congelado (rode freeze ou use o nome exato)" % a.name)
    tri = (a.ran, a.ui, a.feature)
    for v in tri:
        if v not in ("yes", "no", "na"):
            die("valor invalido '%s' (use yes|no|na)" % v)

    # --- travas de evidencia (fail closed) ---
    ev = None
    if a.evidence:  # a evidencia e' registrada tambem quando ran=no: o log do erro e' prova
        ev = os.path.abspath(a.evidence)
        if not os.path.isfile(ev):
            die("evidencia nao existe: %s" % ev, 3)
        if os.path.getsize(ev) == 0:
            die("evidencia com 0 byte: %s" % ev, 3)
    if a.ran == "yes" and not ev:
        die("ran=yes exige --evidence <arquivo de log da execucao>")
    if a.ui == "yes" and a.ran != "yes":
        die("ui=yes sem ran=yes: UI nao aparece de script que nao executou")
    if a.feature == "yes" and a.ran != "yes":
        die("feature=yes sem ran=yes: feature nao funciona de script que nao executou")
    if a.feature == "yes" and a.ui == "no":
        die("feature=yes com ui=no e' contraditorio para a familia de hub (use --ui na se for headless)")

    rec = {"at": now(), "name": a.name, "ran": a.ran, "ui": a.ui, "feature": a.feature,
           "evidence": ev, "evidence_bytes": os.path.getsize(ev) if ev else None,
           "by": a.by, "note": a.note or ""}
    os.makedirs(a.ledger, exist_ok=True)
    _, vp = paths(a.ledger)
    with open(vp, "a", encoding="utf-8") as f:
        f.write(json.dumps(rec, ensure_ascii=False) + "\n")
    print(json.dumps({"ok": True, "recorded": rec, "funciona": rec["ran"] == "yes" and rec["ui"] == "yes"
                      and rec["feature"] == "yes"}, ensure_ascii=False))
    return 0


def status_of(v):
    if not v:
        return "sem_veredito"
    if v["ran"] == "yes" and v["ui"] == "yes" and v["feature"] == "yes":
        return "FUNCIONA"
    if v["ran"] == "yes":
        return "roda_sem_ui" if v["ui"] == "no" else "roda_sem_feature"
    return "nao_roda"


def cmd_report(a):
    man = load_manifest(a.ledger)
    last = latest_by_name(load_verdicts(a.ledger))
    rows = []
    for e in man["scripts"]:
        v = last.get(e["name"])
        rows.append({"name": e["name"], "bytes": e["bytes"], "sha256": e["sha256"][:16],
                     "status": status_of(v), "ran": (v or {}).get("ran"),
                     "ui": (v or {}).get("ui"), "feature": (v or {}).get("feature"),
                     "at": (v or {}).get("at")})
    agg = {}
    for r in rows:
        agg[r["status"]] = agg.get(r["status"], 0) + 1
    funciona = agg.get("FUNCIONA", 0)
    total = len(rows)
    if a.json:
        print(json.dumps({"ok": True, "total": total, "funciona": funciona,
                          "pct": round(100.0 * funciona / total, 1) if total else 0.0,
                          "por_status": agg, "rows": rows}, ensure_ascii=False, indent=1))
        return 0
    print("corpus: %d scripts | FUNCIONA: %d (%.1f%%)" % (total, funciona,
                                                          100.0 * funciona / total if total else 0))
    for k in sorted(agg):
        print("  %-18s %d" % (k, agg[k]))
    print("\n%-42s %8s  %-14s %s" % ("script", "bytes", "status", "veredito(ran/ui/feature)"))
    for r in rows:
        print("%-42s %8d  %-14s %s" % (r["name"][:42], r["bytes"], r["status"],
                                       "%s/%s/%s" % (r["ran"] or "-", r["ui"] or "-",
                                                     r["feature"] or "-")))
    return 0


def cmd_show(a):
    man = load_manifest(a.ledger)
    ent = next((e for e in man["scripts"] if e["name"] == a.name), None)
    if not ent:
        die("script '%s' nao esta no corpus" % a.name)
    vs = [v for v in load_verdicts(a.ledger) if v["name"] == a.name]
    print(json.dumps({"ok": True, "script": ent, "status": status_of(vs[-1] if vs else None),
                      "verdicts": vs}, ensure_ascii=False, indent=1))
    return 0


def main(argv):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)

    f = sub.add_parser("freeze")
    f.add_argument("--root", default=DEF_ROOT)
    f.add_argument("--ledger", default=DEF_LEDGER)
    f.set_defaults(fn=cmd_freeze)

    p = sub.add_parser("pending")
    p.add_argument("--ledger", default=DEF_LEDGER)
    p.set_defaults(fn=cmd_pending)

    r = sub.add_parser("record")
    r.add_argument("--name", required=True)
    r.add_argument("--ran", required=True, choices=["yes", "no", "na"])
    r.add_argument("--ui", required=True, choices=["yes", "no", "na"])
    r.add_argument("--feature", required=True, choices=["yes", "no", "na"])
    r.add_argument("--evidence", default=None)
    r.add_argument("--by", default="dono")
    r.add_argument("--note", default="")
    r.add_argument("--ledger", default=DEF_LEDGER)
    r.set_defaults(fn=cmd_record)

    rep = sub.add_parser("report")
    rep.add_argument("--json", action="store_true")
    rep.add_argument("--ledger", default=DEF_LEDGER)
    rep.set_defaults(fn=cmd_report)

    s = sub.add_parser("show")
    s.add_argument("--name", required=True)
    s.add_argument("--ledger", default=DEF_LEDGER)
    s.set_defaults(fn=cmd_show)

    a = ap.parse_args(argv)
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))