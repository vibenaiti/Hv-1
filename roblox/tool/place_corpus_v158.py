#!/usr/bin/env python3
"""place_corpus_v158.py — D1 da v1.58: UM harness que roda N scripts do corpus no cliente real (Studio playtest).

Por que nao um LocalScript por script (custo da v1.56: ~150 s por rodada): o cliente NAO tem `loadstring`, entao
o fonte de cada script tem de ser um ModuleScript de verdade. Este tool AUTORA:
   ReplicatedStorage/HVCorpus/C_<i>  = ModuleScript com o fonte do script (escrito por execute_luau, Edit)
   StarterPlayerScripts/HVCorpus_v158 = LocalScript que faz:
        1. sonda de identidade (CoreGui, getgenv, getreg, Drawing, hookfunction, getconnections,
           getrawmetatable, cloneref, writefile, readfile, loadstring, game.HttpGet)
        2. settle do PlayerGui -> snapshot
        3. require(C_i) em pcall, um por vez: delta de nos, new_guis, ms, primeiro erro (texto cru)
        4. um unico POST pelo relay (HTTP e' server-only no cliente)
   ServerScriptService/HVRelay_v155 = relay (reusa owner_server.lua)

Custo: 1 chamada execute_luau por ModuleScript (~18 s) — roda em UM processo python, sem round-trip do agente.

Uso: place_corpus_v158.py --max-bytes 100000 [--limit N] [--only nome1,nome2]
Saida: 1 linha JSON com o que foi autorado (nome -> len, sha) + o total.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
REPO = r"C:/Users/Administrator/work/hv-1"
CORPUS = r"C:/hv/corpus"
PY = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
RELAY = REPO + "/roblox/tool/baits/owner_server.lua"

HARNESS = r'''-- HVCorpus_v158 — D1: roda cada ModuleScript de ReplicatedStorage/HVCorpus no cliente real e reporta.
-- Sonda de identidade + delta por script + primeiro erro, tudo num POST (HTTP e' server-only no cliente).
local RS = game:GetService("ReplicatedStorage")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local lp = Players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")

-- 1) sonda de identidade (o que existe NESTE cliente)
local function probe(name, f)
	local ok, v = pcall(f)
	if not ok then return name .. "=ERRO:" .. tostring(v):sub(1, 60) end
	return name .. "=" .. tostring(v)
end
local ident = {
	probe("CoreGui", function() local ok, s = pcall(function() return game:GetService("CoreGui") end) return (ok and s) and "objeto" or "nil" end),
	probe("getgenv", function() return type(getgenv) end),
	probe("getreg", function() return type(getreg) end),
	probe("Drawing", function() return type(Drawing) end),
	probe("hookfunction", function() return type(hookfunction) end),
	probe("getconnections", function() return type(getconnections) end),
	probe("getrawmetatable", function() return type(getrawmetatable) end),
	probe("cloneref", function() return type(cloneref) end),
	probe("writefile", function() return type(writefile) end),
	probe("readfile", function() return type(readfile) end),
	probe("loadstring", function() return type(loadstring) end),
	probe("HttpGet", function() return type(game.HttpGet) end),
	probe("hvhub", function() return type(hv1) end),
}

-- 2) settle do lugar (a UI do PROPRIO jogo nasce nos primeiros ~650 ms)
local settle = 0
if pg then
	local prev, stable = #pg:GetDescendants(), 0
	while settle < 20000 and stable < 2 do
		task.wait(0.5); settle = settle + 500
		local cur = #pg:GetDescendants()
		if cur == prev then stable = stable + 1 else stable = 0 end
		prev = cur
	end
end

local folder = RS:WaitForChild("HVCorpus", 25)
local rows = {}
if folder then
	local mods = {}
	for _, c in ipairs(folder:GetChildren()) do
		if c:IsA("ModuleScript") then mods[#mods + 1] = c end
	end
	table.sort(mods, function(a, b) return a.Name < b.Name end)
	for _, m in ipairs(mods) do
		local before = {}
		for _, d in ipairs(pg:GetDescendants()) do before[d] = true end
		local n0 = #pg:GetDescendants()
		-- v1.58b: cada modulo roda em THREAD PROPRIA com teto de 8 s. Medido: o loop sequencial travou
		-- (28 modulos autorados, harness vivo, 0 linhas e nodes=579 depois de 100 s) — modulo que cede
		-- para sempre (while true do task.wait() end) nunca devolve o controle.
		local done, ok, err = false, nil, nil
		local t0 = os.clock()
		task.spawn(function()
			ok, err = pcall(function() return require(m) end)
			done = true
		end)
		local waited = 0
		while not done and waited < 8000 do
			task.wait(0.2)
			waited = waited + 200
		end
		local timedout = not done
		if timedout then ok, err = false, "TIMEOUT_8S (thread nao devolveu)" end
		local dt = timedout and 8000 or math.floor((os.clock() - t0) * 1000)
		local added, guis, classes = 0, {}, {}
		for _, d in ipairs(pg:GetDescendants()) do
			if not before[d] then
				added = added + 1
				classes[d.ClassName] = (classes[d.ClassName] or 0) + 1
				if d:IsA("ScreenGui") then guis[#guis + 1] = d.Name end
			end
		end
		local cl = {}
		for k, v in pairs(classes) do cl[#cl + 1] = k .. "=" .. tostring(v) end
		table.sort(cl)
		print(string.format("CORPUS_ROW %s ok=%s ms=%d added=%d guis=%s err=%s",
			m.Name, tostring(ok), dt, added, table.concat(guis, ","), tostring(err):sub(1, 90)))
		rows[#rows + 1] = {
			name = m.Name,
			ok = ok,
			err = (ok and "" or tostring(err):sub(1, 220)),
			ms = dt,
			timeout = timedout,
			before = n0,
			added = added,
			guis = table.concat(guis, ","),
			classes = table.concat(cl, ","),
		}
		if pg then task.wait(0.3) end
	end
end

local report = { ident = table.concat(ident, " "), settle_ms = settle, n = #rows, rows = rows, place = game.PlaceId }
local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 20)
if ev then
	ev:FireServer({ nonce = "CORPUS-" .. tostring(math.random(100000, 999999)), is_client = RunService:IsClient(), report = report })
end
print("CORPUS n=" .. tostring(#rows) .. " relay=" .. tostring(ev ~= nil) .. " settle=" .. tostring(settle))
return report
'''


def mcp_calls(calls, iw=6.0):
    """chama o StudioMCP com uma LISTA de tools/call numa sessao (uma por id)."""
    p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                              "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                         "clientInfo": {"name": "place-corpus-v158", "version": "1.0"}}}) + "\n")
    p.stdin.flush()
    time.sleep(iw)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
    for n, (tool, args) in enumerate(calls, start=2):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": n, "method": "tools/call",
                                  "params": {"name": tool, "arguments": args}}) + "\n")
        p.stdin.flush()
        time.sleep(11)
    p.stdin.close()
    try:
        out, _ = p.communicate(timeout=90)
    except Exception:
        p.kill()
        out = ""
    res = {}
    for line in (out or "").splitlines():
        if '"id":' not in line:
            continue
        try:
            d = json.loads(line)
        except Exception:
            continue
        rid = d.get("id")
        r = d.get("result", {}) or {}
        txt = "".join(c.get("text", "") for c in r.get("content", []) if isinstance(c, dict))
        res[rid] = (txt, bool(r.get("isError")))
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-bytes", type=int, default=100000)
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--only", default="")
    ap.add_argument("--harness-only", action="store_true")
    a = ap.parse_args()

    cls = json.load(open(r"C:/hv/corpus_class.json", encoding="utf-8"))
    rows = cls["rows"]
    sel = [r for r in rows if r["found"] and 0 < r["bytes"] <= a.max_bytes]
    if a.only:
        want = set(a.only.split(","))
        sel = [r for r in rows if r["name"] in want]
    sel.sort(key=lambda r: (r["faixa"], r["bytes"]))
    if a.limit:
        sel = sel[:a.limit]

    calls = [("execute_luau", {"code": (
        'local ss = game:GetService("ServerScriptService") '
        'for _,c in ipairs(ss:GetChildren()) do if c.Name:find("HVRelay") then c:Destroy() end end '
        'local rs = game:GetService("ReplicatedStorage") '
        'local f = rs:FindFirstChild("HVCorpus") if f then f:Destroy() end '
        'local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts") '
        'for _,c in ipairs(sps:GetChildren()) do if c.Name:find("HVCorpus") or c.Name:find("HVClient") or c.Name=="script" then c:Destroy() end end '
        'pcall(function() game:GetService("HttpService").HttpEnabled = true end) '
        'local nf = Instance.new("Folder") nf.Name = "HVCorpus" nf.Parent = rs '
        'return "clean ok place=" .. game.PlaceId'), "datamodel_type": "Edit"})]

    mod = json.dumps("{c.Source}")
    for i, r in enumerate(sel, start=1):
        src = open(r["file"], "r", encoding="utf-8", errors="replace").read()
        if "]==]" in src:
            src = src.replace("]==]", "]=]==]")
        code = ('local rs = game:GetService("ReplicatedStorage") '
                'local f = rs:FindFirstChild("HVCorpus") '
                'local m = f:FindFirstChild("C_%03d") if m then m:Destroy() end '
                'm = Instance.new("ModuleScript") m.Name = "C_%03d" '
                'm.Source = [==[\n%s\n]==] m.Parent = f '
                'return string.format("auth name=%%s len=%%d", m.Name, #m.Source)') % (i, i, src)
        calls.append(("execute_luau", {"code": code, "datamodel_type": "Edit"}))

    hcode = ('local sps = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts") '
             'local old = sps:FindFirstChild("HVCorpus_v158") if old then old:Destroy() end '
             'local s = Instance.new("LocalScript") s.Name = "HVCorpus_v158" '
             's.Source = [==[\n' + HARNESS + '\n]==]\ns.Parent = sps '
             'return string.format("harness len=%d", #s.Source)')
    calls.append(("execute_luau", {"code": hcode, "datamodel_type": "Edit"}))
    relay_src = open(RELAY, "r", encoding="utf-8").read()
    rcode = ('local ss = game:GetService("ServerScriptService") '
             'local old = ss:FindFirstChild("HVRelay_v155") if old then old:Destroy() end '
             'local s = Instance.new("Script") s.Name = "HVRelay_v155" '
             's.Source = [==[\n' + relay_src + '\n]==]\ns.Parent = ss '
             'return string.format("relay len=%d", #s.Source)')
    calls.append(("execute_luau", {"code": rcode, "datamodel_type": "Edit"}))

    if a.harness_only:
        calls = [calls[0]] + [("execute_luau", {"code": hcode, "datamodel_type": "Edit"})]
        t0 = time.time()
        res = mcp_calls(calls)
        print(json.dumps({"harness_only": True, "harness": res.get(3, ("", True))[0][:90],
                          "wall_s": int(time.time() - t0)}, ensure_ascii=False))
        return 0

    t0 = time.time()
    res = mcp_calls(calls)
    out = {"n_scripts": len(sel), "max_bytes": a.max_bytes,
           "scripts": [r["name"] for r in sel],
           "clean": res.get(2, ("", True))[0][:80],
           "harness": res.get(len(calls), ("", True))[0][:80],
           "relay": res.get(len(calls) + 1, ("", True))[0][:80],
           "auth_ok": sum(1 for i in range(3, 3 + len(sel)) if "auth name=" in res.get(i, ("", True))[0]),
           "wall_s": int(time.time() - t0)}
    out["ok"] = out["auth_ok"] == len(sel) and ("harness" in out["harness"] or "len=" in out["harness"])
    print(json.dumps(out, ensure_ascii=False))
    return 0 if out["ok"] else 5


if __name__ == "__main__":
    sys.exit(main())