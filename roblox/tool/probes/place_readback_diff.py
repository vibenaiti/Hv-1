#!/usr/bin/env python3
"""place_readback_diff.py — diagnostico: por que sha_src != sha_readback no place_run?

Autora um arquivo .lua como LocalScript em StarterPlayerScripts, le o Source de volta e mostra:
len/src, len/readback, sha8 dos dois, primeiro byte divergente e o contexto. Nao roda play.
Uso: place_readback_diff.py <arquivo.lua> [--name NOME]
"""
import argparse
import hashlib
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from place_run import mcp_call  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("script")
ap.add_argument("--name", default="")
a = ap.parse_args()

src = open(a.script, "rb").read()
txt = src.decode("utf-8", "replace")
name = a.name or ("HVProbe_" + hashlib.sha256(src).hexdigest()[:8])

st, err = mcp_call("get_studio_state", {}, wait=6)
if err or "Edit" not in st:
    print(json.dumps({"ok": False, "error": "STUDIO_NAO_EDIT", "state": st[:160]}))
    sys.exit(5)

lua = ('local SP = game:GetService("StarterPlayer")\n'
       'local parent = SP and SP:FindFirstChild("StarterPlayerScripts")\n'
       'if not parent then return "SEM_PARENT" end\n'
       'local old = parent:FindFirstChild("%s")\n'
       'if old then old:Destroy() end\n'
       'local s = Instance.new("LocalScript")\n'
       's.Name = "%s"\n'
       's.Source = %s\n'
       's.Parent = parent\n'
       'local b = parent:FindFirstChild("%s")\n'
       'if not b then return "AUTORIA_SEM_INSTANCIA" end\n'
       'return "auth name=" .. b.Name .. " class=" .. b.ClassName .. " len=" .. #b.Source\n') % (
    name, name, "[==[\n" + txt + "\n]==]", name)
out, err2 = mcp_call("execute_luau", {"code": lua, "datamodel_type": "Edit"}, wait=12)
if "auth name=" not in out:
    print(json.dumps({"ok": False, "error": "AUTORIA_FALHOU", "detail": out[:300]}))
    sys.exit(5)

read, err3 = mcp_call("execute_luau",
                      {"code": ('local SP = game:GetService("StarterPlayer")\n'
                                'local p = SP and SP:FindFirstChild("StarterPlayerScripts")\n'
                                'local s = p and p:FindFirstChild("%s")\n'
                                'if not s then return "SEM_SCRIPT" end\n'
                                'return s.Source\n') % name,
                       "datamodel_type": "Edit"}, wait=12)
mcp_call("execute_luau", {"code": ('local SP = game:GetService("StarterPlayer")\n'
                                   'local p = SP and SP:FindFirstChild("StarterPlayerScripts")\n'
                                   'local s = p and p:FindFirstChild("%s")\n'
                                   'if s then s:Destroy() end\nreturn "cleaned"\n') % name,
                          "datamodel_type": "Edit"}, wait=8)

A = txt.rstrip("\r\n")
B = read.rstrip("\r\n")
sha = lambda x: hashlib.sha256(x.encode("utf-8", "replace")).hexdigest()[:16]
first = None
for i in range(min(len(A), len(B))):
    if A[i] != B[i]:
        first = i
        break
res = {
    "ok": A == B, "name": name,
    "len_src": len(A), "len_readback": len(B),
    "sha_src": sha(A), "sha_readback": sha(B),
    "first_diff": first,
    "ctx_src": (A[max(0, (first or 0) - 40):(first or 0) + 40] if first is not None else ""),
    "ctx_read": (B[max(0, (first or 0) - 40):(first or 0) + 40] if first is not None else ""),
    "auth": out.strip()[:120],
}
print(json.dumps(res, ensure_ascii=False))
sys.exit(0 if A == B else 4)