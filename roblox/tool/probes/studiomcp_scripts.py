import json
import os
import subprocess

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
CODE = (
    "local out = {}\n"
    "for _, d in ipairs(game:GetDescendants()) do\n"
    "  if d:IsA('Script') or d:IsA('LocalScript') or d:IsA('ModuleScript') then\n"
    "    out[#out+1] = d.ClassName .. '|' .. d:GetFullName() .. '|' .. tostring(#(d.Source or ''))\n"
    "  end\n"
    "end\n"
    "return table.concat(out, '\\n')\n"
)
lines = [
    json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                           "clientInfo": {"name": "hermes", "version": "1.0"}}}),
    json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
    json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                "params": {"name": "execute_luau", "arguments": {"code": CODE, "datamodel_type": "Server"}}}),
]
# 1) initialize handshake
p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
p.stdin.write(lines[0] + "\n")
p.stdin.flush()
import time
time.sleep(6)
p.stdin.write(lines[1] + "\n")
p.stdin.write(lines[2] + "\n")
p.stdin.flush()
time.sleep(35)
try:
    out, _ = p.communicate(timeout=5)
except Exception:
    p.kill()
    out, _ = p.communicate()
for line in out.splitlines():
    if '"id":2' in line:
        try:
            d = json.loads(line)
            txt = d["result"]["content"][0]["text"]
            print("STUDIOMCP scripts:")
            for s in txt.split("\n")[:40]:
                print("   " + s)
        except Exception as e:  # noqa: BLE001
            print("parse falhou:", e, line[:200])
        break
else:
    print("sem resposta id=2")
    print(out[:400])
