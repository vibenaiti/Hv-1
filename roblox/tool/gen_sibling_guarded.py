"""gen_sibling_guarded.py — variante DIAGNOSTICA do irmao ("script") com o CoreGui tolerado.

Por que existe (medido na v1.55): no cliente real, `game:GetService("CoreGui")` devolve NIL para um
LocalScript (identidade 2). `visuals.luau` linha 3 pega esse nil e a linha 31 o indexa no load do modulo,
entao `require(script)` estoura com
    Players.<plr>.PlayerScripts.script:357: attempt to index nil with 'FindFirstChild'
e o `pcall(require)` do main.luau engole o erro -> Initialize nunca roda -> sem abas, sem ESP, 0 Highlight.

Este gerador NAO altera o projeto do dono: copia src/ para src_guarded/, aplica DOIS consertos minimos
(container tolerante a CoreGui nil) e empacota com o MESMO darklua/bundle.json5. O artefato muda de nome
(script_guarded) para o laudo nao confundir o original com a variante.
"""
import hashlib
import os
import shutil
import subprocess

SRC = r"C:/Users/Administrator/AppData/Local/Wave/Projects/123/src"
DST = r"C:/Users/Administrator/AppData/Local/Wave/Projects/123/src_guarded"
BAITS = r"C:/Users/Administrator/work/hv-1/roblox/tool/baits/"
DARKLUA = r"C:/hv/darklua/darklua.exe"
CFG = r"C:/Users/Administrator/work/hv-1/roblox/tool/rbxcc/bundle.json5"

GUARD = """local CoreGui = (function()
	local ok, s = pcall(function() return game:GetService("CoreGui") end)
	return (ok and s) or nil
end)()
-- v1.55: no cliente real a CoreGui e' nil (identidade 2). O container cai no PlayerGui, que e' o que o
-- main.luau ja' usa para a janela (main.luau:240).
local function espContainer()
	if CoreGui then return CoreGui end
	return game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui", 5)
end
"""

os.makedirs(DST, exist_ok=True)
for f in os.listdir(SRC):
    if f.endswith(".luau"):
        shutil.copyfile(os.path.join(SRC, f), os.path.join(DST, f))

# --- visuals.luau: CoreGui nil no load ---
p = os.path.join(DST, "visuals.luau")
s = open(p, encoding="utf-8", newline="").read()
old = 'local CoreGui = game:GetService("CoreGui")\r\n'
if old not in s:
    old = 'local CoreGui = game:GetService("CoreGui")\n'
assert old in s, "visuals.luau: linha do CoreGui nao encontrada"
s = s.replace(old, GUARD.replace("\n", old[-2:] if old.endswith("\r\n") else "\n"), 1)
s = s.replace("local folder = CoreGui:FindFirstChild(\"Glorybound_ESP_Cache\")",
              "local folder = espContainer():FindFirstChild(\"Glorybound_ESP_Cache\")")
s = s.replace("folder.Parent = CoreGui", "folder.Parent = espContainer()")
open(p, "w", encoding="utf-8", newline="").write(s)
n1 = s.count("espContainer()")

# --- script.luau: a mesma classe de defeito no toggle do Damage Meter ---
p2 = os.path.join(DST, "script.luau")
s2 = open(p2, encoding="utf-8", newline="").read()
bad = 'game:GetService("CoreGui"):FindFirstChild("Glorybound_Refined_UI")'
assert bad in s2, "script.luau: acesso cru a CoreGui nao encontrado"
s2 = s2.replace(bad, '(function() local ok, cg = pcall(function() return game:GetService("CoreGui") end) '
                    'return (ok and cg) or game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui") end)()'
                    ':FindFirstChild("Glorybound_Refined_UI")')
open(p2, "w", encoding="utf-8", newline="").write(s2)

r = subprocess.run([DARKLUA, "process", os.path.join(DST, "script.luau"),
                    os.path.join(DST, "_script_guarded.bundle.lua"), "-c", CFG],
                   capture_output=True, text=True)
assert r.returncode == 0, r.stdout + r.stderr
b = open(os.path.join(DST, "_script_guarded.bundle.lua"), "rb").read()
open(BAITS + "v155_sibling_guarded.lua", "wb").write(b)

print("visuals.luau: espContainer usado %d x | script.luau: acesso a CoreGui trocado 1 x" % n1)
print("v155_sibling_guarded.lua bytes=%d sha=%s" % (len(b), hashlib.sha256(b).hexdigest()[:16]))
print("original  v155_sibling.lua        bytes=%d sha=%s"
      % (os.path.getsize(BAITS + "v155_sibling.lua"),
         hashlib.sha256(open(BAITS + "v155_sibling.lua", "rb").read()).hexdigest()[:16]))