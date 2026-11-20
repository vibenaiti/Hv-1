#!/usr/bin/env python3
"""studiomcp_eval.py "<lua>" [datamodel_type] — roda execute_luau pelo StudioMCP (Studio, stdio JSON-RPC)
e imprime o texto do resultado. Ordem importa: initialize -> espera bind -> tools/call.
"""
import json
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
CODE = sys.argv[1] if len(sys.argv) > 1 else "return 'oi'"
DM = sys.argv[2] if len(sys.argv) > 2 else "Server"

p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL, text=True)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                          "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                     "clientInfo": {"name": "hermes", "version": "1.0"}}}) + "\n")
p.stdin.flush()
time.sleep(6)
p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                          "params": {"name": "execute_luau",
                                     "arguments": {"code": CODE, "datamodel_type": DM}}}) + "\n")
p.stdin.flush()
time.sleep(30)
try:
    out, _ = p.communicate(timeout=10)
except Exception:                                    # noqa: BLE001
    p.kill()
    out, _ = p.communicate()
for line in out.splitlines():
    if '"id":2' in line:
        try:
            d = json.loads(line)
            print(d["result"]["content"][0]["text"])
        except Exception as e:                       # noqa: BLE001
            print("parse falhou:", e, line[:300])
        break
else:
    print("sem resposta id=2")
