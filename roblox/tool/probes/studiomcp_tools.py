#!/usr/bin/env python3
"""studiomcp_tools.py — lista as ferramentas do MCP embutido do Studio (stdio JSON-RPC)."""
import json
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"

p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL, text=True)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                          "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                     "clientInfo": {"name": "hermes", "version": "1.0"}}}) + "\n")
p.stdin.flush()
time.sleep(6)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}) + "\n")
p.stdin.flush()
time.sleep(8)
try:
    out, _ = p.communicate(timeout=10)
except Exception:
    p.kill()
    out = ""
for line in (out or "").splitlines():
    if '"id":2' in line:
        try:
            d = json.loads(line)
            tools = d.get("result", {}).get("tools", [])
            print(f"TOOLS n={len(tools)}")
            for t in tools:
                print(" -", t.get("name"), "|", (t.get("description") or "")[:80])
        except Exception as e:
            print("parse fail", e, line[:300])