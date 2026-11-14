#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
hvcompat.py -- HV-2 SCRIPT COMPATIBILITY HARNESS (prototipo)

Recebe QUALQUER script (URL ou arquivo), mede e classifica:

  lente estatica  (aqui, Python)  : bytes, sha256, sintaxe, tokens de capacidade,
                                    blobs codificados embutidos, assinatura de VM-em-Lua
  lente dinamica  (no executor)   : compila? executa ate onde? ambiente instrumentado
                                    (proxy sobre a tabela REAL de globais) -> misses,
                                    chamadas por nome, erro + traceback

Veredito: A (roda) | B (roda com limitacao nomeada) | C (bloqueado por capacidade),
com `evidence_level` = named | inferred | undetermined (honestidade do diagnostico).

Uso:
  hvcompat.py <url|arquivo> [--runner live|host] [--strict] [--deep]
             [--budget 20] [--out rel.json] [--json]

Sem inventar: se o payload for opaco, o veredito diz "undetermined" e por que.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

HV = r"C:\hv"
HOST = os.path.join(HV, "mo-rbx-host.exe")
CTL = os.path.join(HV, "hv2ctl.exe")
FS = os.path.join(HV, "rbx-fs")
PROTO = os.path.join(HV, "proto")
PROBE_LOCAL = os.path.join(PROTO, "compat_probe.lua")
PROBE_SANDBOX = "compat/compat_probe.lua"

def watch_list():
    """capacidades cuja falha silenciosa (nil/sem retorno) deve ser detectada."""
    return sorted(set(list(TOKEN_TO_MODULE.keys()) +
                      [t.split(".")[0] for t in TOKEN_TO_MODULE] +
                      ["loadstring", "load", "readfile", "loadfile", "dofile"]))


def lua_watch_table():
    return "{" + ",".join('"%s"' % w for w in watch_list()) + "}"


# ---------------------------------------------------------------- capacidades
# modulo -> tokens que pertencem a ele
MODULE_TOKENS = {
    "crypt": ["base64encode", "base64decode", "sha256", "md5", "hash", "generatebytes"],
    "http": ["request", "http_request", "HttpGet", "HttpGetAsync"],
    "task": ["task.spawn", "task.delay", "task.defer", "task.wait", "task.cancel", "tick", "time"],
    "filesystem": ["readfile", "writefile", "appendfile", "isfile", "isfolder", "makefolder",
                   "delfile", "delfolder", "listfiles", "loadfile", "dofile"],
    "console": ["rconsoleprint", "rconsoleinfo", "rconsolewarn", "rconsoleerr",
                "rconsoleclear", "rconsolename"],
    "input": ["keypress", "keyrelease", "mouse1click", "mouse1press", "mouse1release",
              "mousemoveabs", "mousemoverel", "mousemove", "iskeypressed"],
    "drawing": ["Drawing"],
    "instances": ["game", "workspace", "Instance"],
    "environment": ["getgenv", "getrenv", "getreg", "getfenv", "setfenv", "identifyexecutor",
                    "typeof", "checkcaller", "loadstring"],
    "debug": ["debug.info", "debug.getinfo", "getupvalues", "setupvalue", "getconstants"],
    "metatable": ["getrawmetatable", "setreadonly", "isreadonly", "make_writeable"],
    "connections": ["getconnections", "firesignal", "fireclickdetector", "firetouchinterest"],
    "closure": ["hookfunction", "newcclosure", "hookmetamethod"],
    "misc": ["setclipboard", "getclipboard", "messagebox", "setfpscap", "queue_on_teleport"],
    "bit": ["bit.band", "bit.bor", "bit32"],
    "scripts": ["getscripts", "getscriptbytecode", "getrunningscripts", "getinstances",
                "getloadedmodules"],
    "websocket": ["WebSocket"],
    "compiler": ["rbxcc"],
}
TOKEN_TO_MODULE = {}
for _m, _ts in MODULE_TOKENS.items():
    for _t in _ts:
        TOKEN_TO_MODULE[_t] = _m

# capacidades que nenhuma implementacao honesta cobre no desenho externo
IN_PROCESS_ONLY = {
    "hookfunction", "newcclosure", "hookmetamethod", "getrawmetatable", "setreadonly",
    "getconnections", "firesignal", "fireclickdetector", "firetouchinterest", "getgc",
    "getinstances", "cloneref", "getsenv", "getscriptbytecode", "decompile",
    "setthreadidentity", "getthreadidentity", "WebSocket", "getnamecallmethod",
    "setnamecallmethod", "getcallingscript", "getscriptclosure", "getloadedmodules",
    "getnilinstances", "setfflag", "getfflag", "protectgui", "gethui", "getcustomasset",
    "writecustomasset", "saveinstance", "dumpstring", "is_sirhurt_closure", "syn",
    "firetouchinterest", "QueueOnTeleport_live",
}

# tokens que o alvo pode citar mas que sao sintaxe/servico do Roblox, nao do executor
ROBLOX_SERVICE_HINT = ["RemoteEvent", "InvokeServer", "FireServer", "TweenService",
                       "RunService", "UserInputService", "VirtualUser", "GetService"]


def run(cmd, timeout=120, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, **kw)
    return p.returncode, (p.stdout or ""), (p.stderr or "")


def compile_lens(origin, target, data):
    """Lente de compilacao sem executar: --check do host (Luau) sobre um arquivo temporario."""
    tmpdir = os.path.join(PROTO, "tmp")
    os.makedirs(tmpdir, exist_ok=True)
    path = target if origin == "file" else os.path.join(tmpdir, "fetched.luau")
    if origin != "file":
        with open(path, "wb") as f:
            f.write(data)
    rc, out, err = run([HOST, "--check", path], timeout=90)
    out = (out or "").strip()
    if out.startswith("SYNTAX-OK"):
        return {"syntax": "OK"}
    return {"syntax": "FAIL", "syntax_detail": out[:300] or err[:300]}


# ------------------------------------------------------------------ aquisicao
def acquire(target):
    if re.match(r"^https?://", target):
        req = urllib.request.Request(target, headers={"User-Agent": "hv2-compat/1.0"})
        with urllib.request.urlopen(req, timeout=60) as r:
            data = r.read()
        origin = "url"
    else:
        with open(target, "rb") as f:
            data = f.read()
        origin = "file"
    return origin, data


# --------------------------------------------------------------- lente estatica
def entropy(b):
    if not b:
        return 0.0
    from collections import Counter
    import math
    c = Counter(b)
    n = len(b)
    return -sum((v / n) * math.log2(v / n) for v in c.values())


def scan_literals(text):
    """literais de string Lua (aspas simples/duplas, respeitando escape)."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c in "\"'":
            q, j, buf = c, i + 1, []
            while j < n:
                if text[j] == "\\":
                    buf.append(text[j:j + 2]); j += 2; continue
                if text[j] == q:
                    break
                buf.append(text[j]); j += 1
            out.append(("".join(buf), i))
            i = j + 1
        else:
            i += 1
    return out


def classify_blob(lit):
    """base85 (33..117) / base64 / hex / texto."""
    if len(lit) < 4096:
        return None
    o = [ord(ch) for ch in lit]
    if all(33 <= x <= 117 for x in o):
        return "base85"
    if all(ch in "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=\r\n" for ch in lit):
        return "base64"
    if all(ch in "0123456789abcdefABCDEF" for ch in lit):
        return "hex"
    return "opaque-text"


def b85_decode(s):
    import struct
    out = bytearray()
    i = 0
    while i + 5 <= len(s):
        v = 0
        for k in range(5):
            v = v * 85 + (ord(s[i + k]) - 33)
        out += struct.pack(">I", v & 0xFFFFFFFF)
        i += 5
    return bytes(out)


VM_MARKERS = [
    (r"getfenv\s*\(\s*0\s*\)", "resolve env por getfenv(0)"),
    (r"\*\s*85\s*\+", "aritmetica base-85 (decoder proprio)"),
    (r"string\.byte", "loop de bytes (decoder)"),
    (r"function\s*\(\s*\.\.\.\s*\)", "funcoes vararg"),
    (r"\bselect\s*\(\s*['\"]#", "select('#') (vararg preservation)"),
    (r"\[\s*[A-Za-z_]\w*\s*\]\s*=\s*function", "tabela de despacho (opcodes)"),
]


def static_lens(source_text):
    facts = {
        "bytes": len(source_text.encode("utf-8", "replace")),
        "lines": source_text.count("\n") + 1,
        "sha256": hashlib.sha256(source_text.encode("utf-8", "replace")).hexdigest(),
        "max_line": max((len(l) for l in source_text.split("\n")), default=0),
    }
    lits = scan_literals(source_text)
    big = [(len(s), off) for s, off in lits if len(s) >= 4096]
    big.sort(reverse=True)

    blobs = []
    for ln, off in big[:5]:
        txt = next(s for s, o in lits if len(s) == ln and o == off)
        kind = classify_blob(txt)
        info = {"chars": ln, "kind": kind, "offset": off}
        if kind == "base85":
            dec = b85_decode(txt)
            info.update({
                "decoded_bytes": len(dec),
                "decoded_sha256": hashlib.sha256(dec).hexdigest(),
                "decoded_entropy_bits_per_byte": round(entropy(dec), 3),
                "decoded_printable_ratio": round(sum(1 for b in dec if 32 <= b < 127) / max(1, len(dec)), 3),
                "magic": (lambda d: "gzip" if d[:2] == b"\x1f\x8b" else
                          "zlib" if d[:1] == b"\x78" else
                          "lz4" if d[:4] == b"\x04\x22\x4d\x18" else
                          "luau/lua-bytecode" if d[:4] == b"\x1bLua" else "custom/opaque")(dec),
            })
        blobs.append(info)

    # tokens de capacidade (word-ish boundary manual; '.' e':loads)
    tokens = {}
    for tok in TOKEN_TO_MODULE:
        pat = re.escape(tok).replace(r"\.", r"\s*[.:]\s*")
        c = len(re.findall(pat + r"(?![\w])", source_text))
        if c:
            tokens[tok] = c

    vm_signals = []
    for pat, why in VM_MARKERS:
        if re.search(pat, source_text):
            vm_signals.append(why)

    facts.update({
        "blobs": blobs,
        "tokens": tokens,
        "vm_signals": vm_signals,
        "is_minified": facts["max_line"] > 100_000,
        "touches_roblox_services": [t for t in ROBLOX_SERVICE_HINT if t in source_text],
        "fires_remotes": len(re.findall(r":\s*(FireServer|InvokeServer)\s*\(", source_text)),
        "instance_new": len(re.findall(r"Instance\s*\.\s*new", source_text)),
    })
    return facts


# ------------------------------------------------------- manifesto do runner
def runner_manifest(runner):
    """estado real de cada modulo do runner (fonte: --status do produto)."""
    if runner == "host":
        rc, out, _ = run([HOST, "--status"], timeout=60)
        state = {}
        for line in out.splitlines():
            p = line.split()
            if len(p) >= 3 and p[1] in ("full", "partial", "absent"):
                state[p[0]] = p[1]
        return {"runner": "host", "modules": state, "has_game": False}
    # live: o painel nao expoe manifesto por pipe; assume a matriz da 2.3.1 medida
    return {"runner": "live", "modules": {
        "crypt": "full", "http": "full", "task": "full", "filesystem": "full",
        "console": "full", "input": "full", "compiler": "full", "bit": "full",
        "drawing": "partial", "instances": "partial", "scripts": "partial",
        "debug": "partial", "environment": "partial", "misc": "partial",
        "metatable": "absent", "connections": "absent", "closure": "absent",
        "websocket": "absent",
    }, "has_game": True}


# ------------------------------------------------------------ lente dinamica
def dynamic_live(url_or_path, strict, deep, budget, runid):
    """Empacota o probe no sandbox e enfileira no worker do painel."""
    probe_dst = os.path.join(FS, PROBE_SANDBOX.replace("/", os.sep))
    os.makedirs(os.path.dirname(probe_dst), exist_ok=True)
    with open(PROBE_LOCAL, "rb") as f:
        probe = f.read()
    with open(probe_dst, "wb") as f:
        f.write(probe)

    is_url = bool(re.match(r"^https?://", url_or_path))
    if is_url:
        cfg = 'source="url", url=%s' % json.dumps(url_or_path)
    else:
        # copia para o sandbox e usa caminho relativo
        rel = "compat/target.luau"
        with open(url_or_path, "rb") as f:
            data = f.read()
        with open(os.path.join(FS, rel.replace("/", os.sep)), "wb") as f:
            f.write(data)
        cfg = 'source="file", path=%s' % json.dumps(rel)

    wrapper = (
        'HVCOMPAT={runid="%s",%s,strict=%s,deep=%s,budget=%s,watch=%s}\n'
        'local f,e=loadstring(readfile("%s"),"=probe")\n'
        'if not f then print("HVCOMPAT\\t%s.fatal\\t"..tostring(e)) return end\n'
        'f()\n'
    ) % (runid, cfg, "true" if strict else "false", "true" if deep else "false",
         budget, lua_watch_table(), PROBE_SANDBOX, runid)
    wpath = os.path.join(FS, "compat", "_run.lua")
    with open(wpath, "w", encoding="utf-8") as f:
        f.write(wrapper)

    payload = json.dumps({"cmd": "exec", "code": wrapper})
    rc, out, err = run([CTL, "uis", payload], timeout=30)
    if '"ok":true' not in out:
        return {"fatal": "hv2ctl recusou: %s %s" % (out.strip(), err.strip())}, []

    lines, deadline = [], time.time() + budget + 45
    while time.time() < deadline:
        time.sleep(2.0)
        rc, out, _ = run([CTL, "uis", json.dumps({"cmd": "log", "n": 800})], timeout=30)
        try:
            doc = json.loads(out)
        except Exception:
            continue
        log = (doc.get("log") or "").replace("\r\n", "\n")
        lines = [l for l in log.split("\n") if l.startswith("HVCOMPAT\t") and
                 l.split("\t")[1].startswith(runid + ".")]
        if any(l.split("\t")[1] == runid + ".done" for l in lines):
            break
        if any(l.split("\t")[1] == runid + ".fatal" for l in lines):
            break
    return parse_probe(lines, runid), lines


def dynamic_host(url_or_path, strict, deep, budget, runid):
    """Runner offline: sem `game` (o host nao registra game). Prova o mecanismo."""
    is_url = bool(re.match(r"^https?://", url_or_path))
    if is_url:
        cfg = 'source="code", code=""'   # offline nao busca http
        note = "runner host nao tem http; use --runner live para URL"
        return {"fatal": note}, []
    rel = "compat/target.luau"
    with open(url_or_path, "rb") as f:
        data = f.read()
    with open(os.path.join(FS, rel.replace("/", os.sep)), "wb") as f:
        f.write(data)
    with open(os.path.join(FS, PROBE_SANDBOX.replace("/", os.sep)), "wb") as f:
        f.write(open(PROBE_LOCAL, "rb").read())
    code = ('HVCOMPAT={runid="%s",source="file",path="%s",strict=%s,deep=%s,budget=%s,watch=%s} '
            'local f=assert(loadstring(readfile("compat/compat_probe.lua"),"=probe")) f()'
            ) % (runid, rel, "true" if strict else "false", "true" if deep else "false", budget,
                 lua_watch_table())
    rc, out, err = run([HOST, "--exec", code], timeout=budget + 60)
    lines = [l for l in out.replace("\r\n", "\n").split("\n") if l.startswith("HVCOMPAT\t")]
    runner_stdout = [l for l in out.replace("\r\n", "\n").split("\n")
                     if l.strip() and not l.startswith("HVCOMPAT\t") and l.strip() != "OK"]
    if not lines and out.strip():
        return {"fatal": out.strip()[:400]}, []
    d = parse_probe(lines, runid)
    d["runner_stdout"] = runner_stdout[:40]
    return d, lines


def parse_probe(lines, runid):
    d = {"miss": [], "call": [], "write": [], "silent": []}
    for l in lines:
        parts = l.split("\t")
        if len(parts) < 3:
            continue
        key = parts[1].split(".", 1)[1] if "." in parts[1] else parts[1]
        val = "\t".join(parts[2:])
        if key in ("miss", "call", "write", "silent"):
            d[key].append(val)
        else:
            d[key] = val
    return d


# ------------------------------------------------------------------- veredito
def verdict(static, dyn, manifest):
    """Classificacao A/B/C com nivel de evidencia.

    Ordem importa: uma capacidade in-process ausente (ou falha silenciosa de uma
    capacidade vigiada) classifica C mesmo que o script tenha terminado por dentro
    de um pcall -- e' exatamente o caso do t_C_inprocess.
    """
    v = {"class": "C", "evidence": "undetermined", "reason": "", "named": []}
    if "fatal" in dyn:
        v.update({"class": "C", "evidence": "named",
                  "reason": "falha de infraestrutura do runner: " + str(dyn["fatal"])[:300]})
        return v
    if str(dyn.get("compiled")) != "1":
        v.update({"class": "C", "evidence": "named",
                  "reason": "nao compila: " + str(dyn.get("compile_err"))[:300]})
        return v

    misses = sorted({m.split(".")[0] for m in dyn.get("miss", [])})
    silents = [s.split(" ")[0] for s in dyn.get("silent", [])]
    absent_hit = sorted(set(misses) | set(silents))
    inproc = [m for m in absent_hit if m in IN_PROCESS_ONLY]
    runner_lacks = [m for m in absent_hit
                    if TOKEN_TO_MODULE.get(m) and manifest["modules"].get(TOKEN_TO_MODULE[m]) == "absent"
                    and m not in IN_PROCESS_ONLY]
    partial_hit = sorted({m for m in absent_hit
                          if TOKEN_TO_MODULE.get(m) and
                          manifest["modules"].get(TOKEN_TO_MODULE[m]) == "partial"})

    # 1) capacidade in-process: bloqueio estrutural, nao importa como o script terminou
    if inproc:
        v.update({"class": "C", "evidence": "named", "named": inproc,
                  "reason": "exige capacidade que so' existe executando DENTRO do cliente: "
                            + ", ".join(inproc)})
        return v

    # 2) capacidade declarada ausente pelo produto
    if runner_lacks:
        v.update({"class": "C", "evidence": "named", "named": runner_lacks,
                  "reason": "usa capacidade declarada ausente no produto: " + ", ".join(runner_lacks)})
        return v

    # 3) falha silenciosa de capacidade vigiada (existe, respondeu nil/nada)
    if silents:
        v.update({"class": "C", "evidence": "named", "named": sorted(set(silents)),
                  "reason": "capacidade existe mas FALHOU EM SILENCIO (nil/sem retorno): "
                            + "; ".join(dyn.get("silent", [])[:6])})
        return v

    if str(dyn.get("ran")) == "1":
        if misses:
            v.update({"class": "B", "evidence": "named", "named": misses,
                      "reason": "terminou, mas leu globais ausentes (o script pode ter prosseguido "
                                "degradado): " + ", ".join(misses[:8])})
            return v
        v.update({"class": "A", "evidence": "named",
                  "reason": "compilou e executou ate o fim sem global ausente nem falha silenciosa"})
        return v

    err = str(dyn.get("err", ""))
    if partial_hit:
        v.update({"class": "B", "evidence": "named", "named": partial_hit,
                  "reason": "toca capacidade PARCIAL e erro sem outro culpado nomeado: "
                            + ", ".join(partial_hit)})
        return v

    # 4) nenhum culpado nomeado pelo proxy
    opaque = [b for b in static.get("blobs", []) if b.get("kind") in ("base85", "base64")]
    if opaque and static.get("vm_signals"):
        v.update({"class": "C", "evidence": "undetermined",
                  "reason": ("payload e VM-em-Lua com container opaco (%d chars -> %d bytes, "
                             "entropia %s bits/byte, magic=%s): a capacidade exigida so' pode ser "
                             "nomeada decodificando o container. O proxy de ambiente (getfenv(0) real) "
                             "nao registrou nenhum global ausente nem falha silenciosa.") % (
                      opaque[0]["chars"], opaque[0].get("decoded_bytes", 0),
                      opaque[0].get("decoded_entropy_bits_per_byte"),
                      opaque[0].get("magic", "?"))})
        return v

    if misses:
        v.update({"class": "B", "evidence": "named", "named": misses,
                  "reason": "erro apos ler globais ausentes: " + ", ".join(misses[:8])})
        return v

    v.update({"class": "B", "evidence": "inferred",
              "reason": "erro de execucao sem culpado nomeado: " + err[:200]})
    return v


def annotate_runner(v, dyn, manifest):
    """Separa limitacao do RUNNER de limitacao do SCRIPT (honestidade do veredito)."""
    misses = {m.split(".")[0] for m in dyn.get("miss", [])}
    if not manifest.get("has_game") and ("game" in misses or "workspace" in misses):
        v["runner_note"] = (
            "o runner host (CLI) NAO registra os globais `game`/`workspace`; todo script que os "
            "toque morre no runner antes de exercitar o produto. Para separar limitacao de runner de "
            "limitacao de script, repetir com --runner live (painel ligado).")
        if not v.get("evidence", "").endswith("+runner_limited"):
            v["evidence"] = v.get("evidence", "") + "+runner_limited"
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("target")
    ap.add_argument("--runner", choices=["live", "host"], default="live")
    ap.add_argument("--strict", action="store_true", help="nomeia globais ausentes ao chamar (nao faz passar)")
    ap.add_argument("--deep", action="store_true", help="instrumenta tambem subchaves de modulos")
    ap.add_argument("--budget", type=int, default=20)
    ap.add_argument("--out", default=None)
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()

    runid = "hvc" + str(int(time.time() * 1000) % 100000000)
    origin, data = acquire(a.target)
    text = data.decode("utf-8", "replace")
    static = static_lens(text)
    static["origin"] = origin
    static["source"] = a.target
    static.update(compile_lens(origin, a.target, data))

    manifest = runner_manifest(a.runner)
    if a.runner == "live":
        dyn, raw = dynamic_live(a.target, a.strict, a.deep, a.budget, runid)
    else:
        dyn, raw = dynamic_host(a.target, a.strict, a.deep, a.budget, runid)

    v = verdict(static, dyn, manifest)
    v = annotate_runner(v, dyn, manifest)
    report = {"runid": runid, "target": a.target, "origin": origin,
              "runner": manifest, "static": static, "dynamic": dyn,
              "verdict": v, "raw_probe_lines": raw[-80:]}

    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2, ensure_ascii=False)
    if a.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
        return 0

    S = static
    print("=" * 78)
    print("HV-2 COMPAT  target=%s" % a.target)
    print("  origem=%s bytes=%d linhas=%d sha256=%s" %
          (origin, S["bytes"], S["lines"], S["sha256"][:16]))
    print("  linha maxima=%d minificado=%s vm_em_lua=%s" %
          (S["max_line"], S["is_minified"], bool(S["vm_signals"])))
    for b in S["blobs"]:
        print("  blob: %s %d chars -> %s bytes entropia=%s magic=%s" % (
            b.get("kind"), b["chars"], b.get("decoded_bytes"), 
            b.get("decoded_entropy_bits_per_byte"), b.get("magic")))
    if S["tokens"]:
        print("  tokens do executor citados: " +
              ", ".join("%s(%d)" % (k, c) for k, c in sorted(S["tokens"].items())))
    print("  remotas FireServer/InvokeServer=%d Instance.new=%d" %
          (S["fires_remotes"], S["instance_new"]))
    print("-" * 78)
    print("  compila=%s ran=%s run_s=%s" % (dyn.get("compiled"), dyn.get("ran"),
                                            dyn.get("run_seconds")))
    if dyn.get("err"):
        print("  erro: %s" % str(dyn["err"])[:400])
    if dyn.get("miss"):
        print("  globais ausentes lidos: %s" % ", ".join(dyn["miss"][:20]))
    if dyn.get("silent"):
        print("  FALHAS SILENCIOSAS: %s" % "; ".join(dyn["silent"][:10]))
    if dyn.get("runner_stdout"):
        print("  stdout do alvo: %s" % " || ".join(dyn["runner_stdout"][:6]))
    if dyn.get("call"):
        print("  chamadas: %s" % ", ".join(dyn["call"][:14]))
    print("-" * 78)
    print("  VEREDITO: classe %s (evidencia=%s)" % (v["class"], v["evidence"]))
    print("  motivo: %s" % v["reason"])
    print("=" * 78)
    return 0


if __name__ == "__main__":
    sys.exit(main())