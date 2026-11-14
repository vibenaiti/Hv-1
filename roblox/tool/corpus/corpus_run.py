#!/usr/bin/env python3
"""Runner de corpus do HV-2: roda cada script no executor vivo e classifica o 1o bloqueio.

Nao bloqueia: cada script roda dentro de uma corrotina e damos resume UMA vez — se ele
suspende (wait/spawn), consideramos "carregou e iniciou". Se estourar, captura o erro.

Uso: python corpus_run.py [--wait 6]
"""
import json
import os
import re
import subprocess
import sys
import time

HV2CTL = r"C:\hv\hv2ctl.exe"
SANDBOX = r"C:\hv\rbx-fs\corpus"
SRC = r"C:\hv\corpus"
OUT = r"C:\hv\corpus\results.json"

WAIT = 7.0
RESUMES = 10
if "--wait" in sys.argv:
    WAIT = float(sys.argv[sys.argv.index("--wait") + 1])
if "--resumes" in sys.argv:
    RESUMES = int(sys.argv[sys.argv.index("--resumes") + 1])

HARNESS = """local name = '@NAME@'
local src = readfile('corpus/' .. name)
print('[[C]] START ' .. name .. ' ' .. tostring(src and #src))
if not src then print('[[C]] NOFILE ' .. name) return end
local f, cerr = loadstring(src)
if not f then print('[[C]] LOADFAIL ' .. name .. ' :: ' .. tostring(cerr)) return end
local co = coroutine.create(f)
local ok, err, n = true, nil, 0
for i = 1, @RES@ do
  ok, err = coroutine.resume(co)
  n = i
  if not ok then break end
  if coroutine.status(co) == 'dead' then break end
  wait(0.05)
end
print('[[C]] RESULT ' .. name .. ' :: ' .. tostring(ok) .. ' :: ' .. tostring(err) .. ' :: resumes=' .. n)
"""


def ctl(args):
    p = subprocess.run([HV2CTL] + args, capture_output=True, text=True, timeout=60)
    return p.stdout


def ui(obj):
    return ctl(["uis", json.dumps(obj)])


def tail(n=250):
    try:
        return json.loads(ui({"cmd": "log", "n": n})).get("log", "")
    except Exception:
        return ""


def classify(err):
    e = err or ""
    rules = [
        ("INSTANCE", r"Instance\.new|GetObjects|IntValue|ObjectValue|BillboardGui|ScreenGui"),
        ("HOOKING", r"hookfunction|hookmetamethod|getconnections|firesignal|getrawmetatable|setreadonly|checkcaller|getnamecallmethod"),
        ("HTTP", r"HttpGet|HttpPost|request|game:HttpGet|HttpService"),
        ("MISSING", r"attempt to call missing method|attempt to call a nil value|attempt to index nil"),
        ("SYNTAX", r"Expected|unexpected|malformed|unfinished"),
        ("ENV", r"setfenv|getfenv|getgenv|getrenv"),
    ]
    for name, pat in rules:
        if re.search(pat, e, re.I):
            return name
    return "OTHER"


def run(name):
    script = os.path.join(SRC, name)
    size = os.path.getsize(script)
    with open(script, "rb") as f:
        data = f.read()
    dst = os.path.join(SANDBOX, name)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)

    code = HARNESS.replace("@NAME@", name).replace("@RES@", str(RESUMES))
    ui({"cmd": "exec", "code": code})
    t0 = time.time()
    res = {"name": name, "bytes": size, "verdict": None, "error": "", "secs": 0, "async": ""}
    while time.time() - t0 < WAIT:
        time.sleep(1.0)
        log = tail(400)
        if ("[[C]] RESULT " + name) in log or ("[[C]] LOADFAIL " + name) in log:
            m = re.search(r"\[\[C\]\] RESULT " + re.escape(name) + r" :: (true|false) :: (.*?) :: resumes=(\d+)", log, re.S)
            lf = re.search(r"\[\[C\]\] LOADFAIL " + re.escape(name) + r" :: (.*?)(?:\\r\\n|\r\n|$)", log, re.S)
            if lf:
                res["verdict"] = "LOADFAIL"
                res["error"] = lf.group(1)[:400]
            elif m:
                res["resumes"] = int(m.group(3))
                if m.group(1) == "true":
                    res["verdict"] = "RUNS"
                    res["error"] = (m.group(2) or "")[:200]
                else:
                    res["verdict"] = classify(m.group(2))
                    res["error"] = (m.group(2) or "")[:400]
            else:
                res["verdict"] = "PENDING"
            res["secs"] = round(time.time() - t0, 1)
            break
    else:
        res["verdict"] = "TIMEOUT/LOOP"
        res["secs"] = round(time.time() - t0, 1)

    # erro de thread assincrona (task.spawn/RunService) que nao passou pelo RESULT
    log = tail(400)
    am = re.findall(r"\[task\] erro: ([^\r\n]{0,160})", log)
    if am:
        res["async"] = am[-1]
        if res["verdict"] == "RUNS":
            res["verdict"] = "RUNS(async erro)"
    return res


def main():
    names = []
    for root, _dirs, files in os.walk(SRC):
        for fn in files:
            if fn.endswith(".lua") or fn.endswith(".luau"):
                rel = os.path.relpath(os.path.join(root, fn), SRC).replace(os.sep, "/")
                names.append(rel)
    names.sort()
    results = []
    for n in names:
        r = run(n)
        results.append(r)
        extra = (" | async: " + r["async"][:70]) if r["async"] else ""
        print(f"{r['verdict']:16s} {r['bytes']:>8} {r['secs']:>5}s  {n}{extra}", flush=True)
        if r["error"]:
            print(f"{'':18s}{r['error'][:120]}", flush=True)
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=1, ensure_ascii=False)
    ok = sum(1 for r in results if r["verdict"].startswith("RUNS"))
    print(f"\nRESUMO: {ok}/{len(results)} carregaram e iniciaram")
    from collections import Counter
    for k, v in Counter(r["verdict"] for r in results).most_common():
        print(f"  {k:14s} {v}")


if __name__ == "__main__":
    main()