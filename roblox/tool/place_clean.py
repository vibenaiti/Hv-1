#!/usr/bin/env python3
"""place_clean.py — v1.55 D4: detecta e remove LEFTOVERS de rodadas anteriores no lugar (Studio em Edit).

Antes de medir qualquer coisa no lugar, os scripts que rodadas anteriores autoraram (HVPlace_*, HVClient_*,
HVRelay_*, HVRelay em ReplicatedStorage) geram eventos extras e o payload "ultimo evento" passa a ser de
outra rodada. Este comando LISTA o que existe e, com --apply, remove.

Uso: place_clean.py --prefixes HVPlace_,HVClient_,HVRelay_ [--apply] [--out C:/hv/hv2out]
Saida: 1 linha JSON {ok, studio, found[], removed[], left[], exit}
exit 0 ok / 5 instrumento (Studio fora de Edit ou MCP mudo).
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from place_run import mcp_call  # noqa: E402  (mesma ponte StudioMCP, medida)

LUA_LIST = '''local prefixes = {%s}
local function scan(root, label)
  local out = {}
  for _, c in ipairs(root:GetChildren()) do
    for _, p in ipairs(prefixes) do
      if string.sub(c.Name, 1, #p) == p then
        out[#out + 1] = label .. "/" .. c.Name
      end
    end
  end
  return out
end
local ss = game:GetService("ServerScriptService")
local sp = game:GetService("StarterPlayer")
local sps = sp and sp:FindFirstChild("StarterPlayerScripts")
local names = {}
for _, n in ipairs(scan(ss, "ServerScriptService")) do names[#names + 1] = n end
if sps then for _, n in ipairs(scan(sps, "StarterPlayerScripts")) do names[#names + 1] = n end end
return table.concat(names, ",")
'''

LUA_CLEAN = '''local prefixes = {%s}
local function sweep(root)
  local n = 0
  for _, c in ipairs(root:GetChildren()) do
    for _, p in ipairs(prefixes) do
      if string.sub(c.Name, 1, #p) == p then c:Destroy() n = n + 1 break end
    end
  end
  return n
end
local n = sweep(game:GetService("ServerScriptService"))
local sp = game:GetService("StarterPlayer")
local sps = sp and sp:FindFirstChild("StarterPlayerScripts")
if sps then n = n + sweep(sps) end
local rs = game:GetService("ReplicatedStorage")
local ev = rs:FindFirstChild("HVRelay")
if ev and ev:IsA("RemoteEvent") then ev:Destroy() n = n + 1 end
return string.format("limpos=%%d", n)
'''


def lua_list_lit(prefixes):
    return ", ".join(json.dumps(p) for p in prefixes)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--prefixes", default="HVPlace_,HVClient_,HVRelay_")
    ap.add_argument("--apply", action="store_true", help="remove (default: so lista)")
    ap.add_argument("--out", default="C:/hv/hv2out")
    ap.add_argument("--init-wait", type=float, default=6.0)
    a = ap.parse_args()
    prefixes = [p for p in a.prefixes.split(",") if p]

    st, err = mcp_call("get_studio_state", {}, wait=6, init_wait=a.init_wait)
    if err or "Edit" not in st:
        print(json.dumps({"ok": False, "error": "STUDIO_NAO_EDIT", "state": st[:200],
                          "destrava": "abrir o Studio em Edit (a ponte StudioMCP so' responde em Edit)"},
                         ensure_ascii=False))
        return 5

    lit = lua_list_lit(prefixes)
    out_l, err_l = mcp_call("execute_luau", {"code": LUA_LIST % lit, "datamodel_type": "Edit"},
                            wait=12, init_wait=a.init_wait)
    if err_l:
        print(json.dumps({"ok": False, "error": "LISTA_FALHOU", "detail": out_l[:300]}, ensure_ascii=False))
        return 5
    raw = "".join(ch for ch in out_l if ch.isprintable())
    found = [x for x in raw.split(",") if "/" in x]

    removed = 0
    if a.apply and found:
        out_c, err_c = mcp_call("execute_luau", {"code": LUA_CLEAN % lit, "datamodel_type": "Edit"},
                                wait=12, init_wait=a.init_wait)
        if err_c or "limpos=" not in out_c:
            print(json.dumps({"ok": False, "error": "LIMPEZA_FALHOU", "detail": out_c[:300],
                              "found": found}, ensure_ascii=False))
            return 5
        try:
            removed = int(out_c.split("limpos=")[-1].strip().split()[0])
        except Exception:
            removed = -1
        out_l2, _ = mcp_call("execute_luau", {"code": LUA_LIST % lit, "datamodel_type": "Edit"},
                             wait=12, init_wait=a.init_wait)
        raw2 = "".join(ch for ch in out_l2 if ch.isprintable())
        left = [x for x in raw2.split(",") if "/" in x]
    else:
        left = found

    print(json.dumps({"ok": True, "studio": "Edit", "prefixes": prefixes, "found": found,
                      "found_n": len(found), "apply": bool(a.apply), "removed": removed, "left": left,
                      "exit": 0}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())