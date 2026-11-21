#!/usr/bin/env python3
"""place_author_v155.py — autora no Studio (Edit) o par da v1.55 e prova o texto por readback.

Faz, numa passada, pelo StudioMCP.exe (stdio JSON-RPC, mesmo caminho provado nas v1.49-v1.54):
  1. limpa leftovers (HVClient_*, HVRelay_*, HVPlace_*, ModuleScript "script")
  2. LocalScript  HVClient_v155  em StarterPlayer.Script*Scripts   <- bundle main.luau + harness v2
  3. ModuleScript "script"       no MESMO parent                    <- bundle script.luau (o irmao)
  4. Script       HVRelay_v155   em ServerScriptService             <- relay (prova fora do processo)
  5. HttpService.HttpEnabled = true na sessao (sem save)
  6. readback do Source dos tres e SHA-256 de cada um
Saida: uma linha JSON + exit 0. NAO inicia playtest (o ciclo fica com o Studio MCP do Hermes).
"""
import hashlib
import json
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
BAITS = r"C:/Users/Administrator/work/hv-1/roblox/tool/baits/"


def mcp_call(tool, args, wait=25.0, init_wait=6.0):
    p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                              "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                         "clientInfo": {"name": "place-author-v155", "version": "1.0"}}}) + "\n")
    p.stdin.flush()
    time.sleep(init_wait)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                              "params": {"name": tool, "arguments": args}}) + "\n")
    p.stdin.flush()
    time.sleep(wait)
    p.stdin.close()
    try:
        out, _ = p.communicate(timeout=20)
    except Exception:
        p.kill()
        out = ""
    for line in (out or "").splitlines():
        if '"id":2' in line:
            try:
                d = json.loads(line)
                res = d.get("result", {})
                txt = "".join(c.get("text", "") for c in res.get("content", []) if isinstance(c, dict))
                return txt, bool(res.get("isError"))
            except Exception:
                return line[:400], True
    return "", True


def sha(t):
    return hashlib.sha256(t.rstrip("\r\n").encode("utf-8", "replace")).hexdigest()[:16]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    flags = set(a for a in sys.argv[1:] if a.startswith("--"))
    iw = float(args[0]) if args else 6.0
    sib_path = [f for f in flags if f.startswith("--sibling=")]
    cli_path = [f for f in flags if f.startswith("--client=")]
    files = {"client": (cli_path[0].split("=", 1)[1] if cli_path else BAITS + "v155_client.lua"),
             "sibling": (sib_path[0].split("=", 1)[1] if sib_path else BAITS + "v155_sibling.lua"),
             "relay": BAITS + "owner_server.lua"}
    only_sibling = "--only-sibling" in flags
    only_client = "--only-client" in flags
    src = {}
    for k, p in files.items():
        src[k] = open(p, "r", encoding="utf-8", errors="replace").read()
        assert "]==]" not in src[k], k

    out: dict = {"ok": False}
    t0 = time.time()

    clean_client = "" if only_sibling else (
        'if sps then for _,c in ipairs(sps:GetChildren()) do\n'
        '  if c.Name:find("HVClient") or c.Name=="script" then c:Destroy(); m=m+1 end end end\n')
    clean = (
        'local n,m,k=0,0,0\n'
        'local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")\n'
        + clean_client +
        'local ss = game:GetService("ServerScriptService")\n'
        'for _,c in ipairs(ss:GetChildren()) do\n'
        '  if c.Name:find("HVRelay") or c.Name:find("HVPlace") then c:Destroy(); n=n+1 end end\n'
        'local pcallOk = pcall(function() game:GetService("HttpService").HttpEnabled = true end)\n'
        'return string.format("clean server=%d client=%d http=%s place=%d", n, m, tostring(pcallOk), game.PlaceId)\n'
    )
    c, e = mcp_call("execute_luau", {"code": clean, "datamodel_type": "Edit"}, wait=12, init_wait=iw)
    out["clean"] = c.strip()[:120]
    out["clean_err"] = e

    def author(cls, name, body, parent_expr):
        lua = (
            'local parent = ' + parent_expr + '\n'
            'if not parent then return "SEM_PARENT" end\n'
            'local old = parent:FindFirstChild("' + name + '")\n'
            'if old then old:Destroy() end\n'
            'local s = Instance.new("' + cls + '")\n'
            's.Name = "' + name + '"\n'
            's.Source = [==[\n' + body + '\n]==]\n'
            's.Parent = parent\n'
            'local b = parent:FindFirstChild("' + name + '")\n'
            'return string.format("auth name=%s class=%s len=%d parent=%s", b.Name, b.ClassName, #b.Source, parent.Name)\n'
        )
        return mcp_call("execute_luau", {"code": lua, "datamodel_type": "Edit"}, wait=12, init_wait=iw)

    sps = 'game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")'
    if only_sibling:
        r2, e2 = author("ModuleScript", "script", src["sibling"], sps)
        out["sibling"] = r2.strip()[:140]
        out["modo_autoria"] = "only-sibling"
        read = (
            'local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")\n'
            'local b = sps and sps:FindFirstChild("script")\n'
            'return (b and b.Source or "SEM_SIBLING")\n'
        )
        rb, erb = mcp_call("execute_luau", {"code": read, "datamodel_type": "Edit"}, wait=12, init_wait=iw)
        same = sha(src["sibling"]) == sha(rb)
        out["sha_sibling"] = [sha(src["sibling"]), sha(rb)]
        out["ok"] = same and ("auth name=" in out["sibling"])
        out["readback_err"] = erb
        out["wall_ms"] = int((time.time() - t0) * 1000)
        out["exit"] = 0 if out["ok"] else 5
        print(json.dumps(out, ensure_ascii=False))
        return out["exit"]

    r1, e1 = author("LocalScript", "HVClient_v155", src["client"], sps)
    out["client"] = r1.strip()[:140]
    if only_client:
        read = (
            'local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")\n'
            'local a = sps and sps:FindFirstChild("HVClient_v155")\n'
            'return (a and a.Source or "SEM_CLIENT")\n'
        )
        rb, erb = mcp_call("execute_luau", {"code": read, "datamodel_type": "Edit"}, wait=12, init_wait=iw)
        same = sha(src["client"]) == sha(rb)
        out["sha_client"] = [sha(src["client"]), sha(rb)]
        out["ok"] = same and ("auth name=" in out["client"])
        out["modo_autoria"] = "only-client"
        out["readback_err"] = erb
        out["wall_ms"] = int((time.time() - t0) * 1000)
        out["exit"] = 0 if out["ok"] else 5
        print(json.dumps(out, ensure_ascii=False))
        return out["exit"]

    r2, e2 = author("ModuleScript", "script", src["sibling"], sps)
    out["sibling"] = r2.strip()[:140]
    r3, e3 = author("Script", "HVRelay_v155", src["relay"], 'game:GetService("ServerScriptService")')
    out["relay"] = r3.strip()[:140]

    read = (
        'local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")\n'
        'local a = sps and sps:FindFirstChild("HVClient_v155")\n'
        'local b = sps and sps:FindFirstChild("script")\n'
        'local c = game:GetService("ServerScriptService"):FindFirstChild("HVRelay_v155")\n'
        'return (a and a.Source or "SEM_CLIENT") .. "<<<HVSEP>>>" .. (b and b.Source or "SEM_SIBLING") .. "<<<HVSEP>>>" .. (c and c.Source or "SEM_RELAY")\n'
    )
    rb, erb = mcp_call("execute_luau", {"code": read, "datamodel_type": "Edit"}, wait=12, init_wait=iw)
    parts = rb.split("<<<HVSEP>>>")
    got = {"client": parts[0] if len(parts) > 0 else "",
           "sibling": parts[1] if len(parts) > 1 else "",
           "relay": parts[2] if len(parts) > 2 else ""}
    ok = True
    for k in ("client", "sibling", "relay"):
        a, b = sha(src[k]), sha(got[k])
        out["sha_" + k] = [a, b]
        if a != b:
            ok = False
            out["diverge_" + k] = len(got[k])
    out["ok"] = bool(ok) and ("SEM_PARENT" not in out.get("clean", "")) and \
        all(("auth name=" in out.get(k, "")) for k in ("client", "sibling", "relay"))
    out["readback_err"] = erb
    out["wall_ms"] = int((time.time() - t0) * 1000)
    out["exit"] = 0 if out["ok"] else 5
    print(json.dumps(out, ensure_ascii=False))
    return out["exit"]


if __name__ == "__main__":
    sys.exit(main())