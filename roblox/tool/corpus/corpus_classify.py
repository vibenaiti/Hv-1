"""corpus_classify.py — D2 da v1.58: classifica os 38 scripts do ledger SEM executar (análise de texto).

Faixas (custo de conserto):
  (i)   BARATO  : só precisa de identidade do engine que o LocalScript não tem (CoreGui nil) -> conserto = shim
  (ii)  CARO    : usa API de EXECUTOR (getgenv, getreg, Drawing, hookfunction, getconnections, getrawmetatable,
                  cloneref, writefile/readfile, request, syn.*, gethui...) -> NÃO emular (proibido pelo dono)
  (iii) MEDIO   : não cai em (i) nem (ii) (sintaxe/contrato/outras APIs) -> precisa executar para saber

Saída: tabela + JSON em C:/hv/corpus_class.json
"""
import json
import os
import re
import subprocess

PY = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
REPO = r"C:/Users/Administrator/work/hv-1"
CORPUS = r"C:/hv/corpus"

EXEC_APIS = ["getgenv", "getreg", "getrenv", "Drawing", "hookfunction", "hookmetamethod",
             "getconnections", "getrawmetatable", "setreadonly", "cloneref", "clonereference",
             "gethui", "getnilinstances", "getinstances", "getscripts", "getloadedmodules",
             "getcustomasset", "writefile", "readfile", "appendfile", "isfile", "listfiles",
             "makefolder", "delfile", "identifyexecutor", "getexecutorname", "setfpscap",
             "setclipboard", "queue_on_teleport", "firetouchinterest", "fireclickdetector",
             "getsenv", "getscriptbytecode", "decompile", "checkcaller", "getthreadidentity",
             "setthreadidentity", "syn.", "newcclosure", "mousemoverel", "is_sirhurt_closure",
             "loadstring", "HttpGet", "request(", "http_request", "syn_request", "setnamecallmethod",
             "getnamecallmethod", "getscriptclosure", "getcallbackvalue", "setpropvisibility"]
ENGINE_KEYS = ["CoreGui", "PlayerGui", "GetService", "Instance.new"]


def rows():
    out = subprocess.run([PY, os.path.join(REPO, "roblox/tool/corpus/verdict.py"), "report", "--json"],
                         capture_output=True, text=True).stdout
    return json.loads(out)["rows"]


def find_file(name):
    p = os.path.join(CORPUS, name.replace("/", os.sep))
    if os.path.isfile(p):
        return p
    base = os.path.basename(name)
    for root, _, files in os.walk(CORPUS):
        if base in files:
            return os.path.join(root, base)
    return None


def main():
    res = []
    for r in rows():
        f = find_file(r["name"])
        rec = {"name": r["name"], "status": r["status"], "bytes": r.get("bytes") or 0,
               "file": f, "found": bool(f)}
        if f:
            src = open(f, "r", encoding="utf-8", errors="replace").read()
            rec["bytes"] = len(src.encode())
            counts = {k: len(re.findall(re.escape(k), src)) for k in EXEC_APIS}
            rec["exec"] = {k: v for k, v in counts.items() if v}
            rec["coregui"] = src.count("CoreGui")
            rec["lc"] = src.count("\n") + 1
            hard = sum(rec["exec"].values())
            if hard > 0:
                rec["faixa"] = "ii"
            elif rec["coregui"] > 0:
                rec["faixa"] = "i"
            else:
                rec["faixa"] = "iii"
            rec["hard_total"] = hard
        else:
            rec["faixa"] = "?"
            rec["exec"] = {}
            rec["hard_total"] = 0
            rec["coregui"] = 0
            rec["lc"] = 0
        res.append(rec)

    res.sort(key=lambda x: (x["faixa"], x["bytes"]))
    counts = {}
    for x in res:
        counts[x["faixa"]] = counts.get(x["faixa"], 0) + 1
    by_size = sorted(res, key=lambda x: x["bytes"])
    small = [x for x in by_size if 0 < x["bytes"] <= 100000]

    print("faixa | n | bytes(med) | exemplos")
    for k in ("i", "ii", "iii", "?"):
        if k not in counts:
            continue
        g = [x for x in res if x["faixa"] == k]
        med = sum(x["bytes"] for x in g) // max(1, len(g))
        print("(%s) %5d | %7d | %s" % (k, len(g), med, ", ".join(x["name"].split("/")[-1][:28] for x in g[:4])))
    print()
    print("<=100KB: %d scripts" % len(small))
    for x in small:
        print("  %-42s %7d B  faixa=%s coregui=%d hard=%d  %s"
              % (x["name"][:42], x["bytes"], x["faixa"], x["coregui"], x["hard_total"],
                 ",".join(sorted(x["exec"])[:4])))
    json.dump({"rows": res, "faixas": counts, "small_n": len(small)},
              open(r"C:/hv/corpus_class.json", "w", encoding="utf-8"), indent=1)
    print("\nJSON: C:/hv/corpus_class.json")


if __name__ == "__main__":
    main()