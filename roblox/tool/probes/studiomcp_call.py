#!/usr/bin/env python3
"""studiomcp_call.py <tool> '<json-args>' [wait_s] — chama UMA ferramenta do MCP embutido do Studio e
imprime a resposta crua (para ver schema/erro). Ordem: initialize -> bind ~6 s -> tools/call."""
import json
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
TOOL = sys.argv[1]
ARGS = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}
WAIT = float(sys.argv[3]) if len(sys.argv) > 3 else 30.0

p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL, text=True)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                          "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                     "clientInfo": {"name": "hermes", "version": "1.0"}}}) + "\n")
p.stdin.flush()
time.sleep(6)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                          "params": {"name": TOOL, "arguments": ARGS}}) + "\n")
p.stdin.flush()
time.sleep(WAIT)
p.stdin.close()
try:
    out, _ = p.communicate(timeout=15)
except Exception:
    p.kill()
    out = ""
for line in (out or "").splitlines():
    if '"id":2' in line:
        print(line[:2000])