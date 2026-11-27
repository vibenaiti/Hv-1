"""patch_project_fix.py — aplica no PROJETO DO DONO (src/) o conserto que a v1.56 mediu, e reempacota.

Ordem do dono (2026-11-21): "pode consertar o script e mudar o que quiser ... ta liberado se for necessario".
Conserto = 2 pontos, mesma semantica, nenhuma feature removida:

  1) visuals.luau:3  `local CoreGui = game:GetService("CoreGui")`
     -> resolucao tolerante (pcall) + `espContainer()` que cai no PlayerGui quando CoreGui e' nil.
        No cliente real (identidade 2) `GetService("CoreGui")` devolve NIL, e o modulo indexava esse nil
        no load (`:31`), o que fazia `require(script)` estourar em `script:357` e matava o Initialize.
  2) script.luau:65  `game:GetService("CoreGui"):FindFirstChild("Glorybound_Refined_UI")`
     -> mesma resolucao tolerante (segundo `or PlayerGui` ja' existia, mas o lado esquerdo estourava antes).

Backup dos originais: src/_pre_v157/ (nomes com prefixo para nao entrar em require).
Reempacota os dois bundles com darklua 0.19.0 + rbxcc/bundle.json5 e publica os hashes.
"""
import hashlib
import os
import shutil
import subprocess

SRC = r"C:/Users/Administrator/AppData/Local/Wave/Projects/123/src"
BK = os.path.join(SRC, "_pre_v157")
DARKLUA = r"C:/hv/darklua/darklua.exe"
CFG = r"C:/Users/Administrator/work/hv-1/roblox/tool/rbxcc/bundle.json5"
BAITS = r"C:/Users/Administrator/work/hv-1/roblox/tool/baits/"

GUARD = '''local CoreGui = (function()
	local ok, s = pcall(function() return game:GetService("CoreGui") end)
	return (ok and s) or nil
end)()
-- v1.57: no cliente real a CoreGui e' nil (identidade 2). Sem guarda, indexar o resultado estourava no load
-- deste modulo e o `pcall(require)` do main.luau engolia o erro (Initialize nunca rodava). O container cai no
-- PlayerGui, que e' onde o main.luau ja' poe a janela (main.luau:240).
local function espContainer()
	if CoreGui then return CoreGui end
	return game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui", 5)
end
'''

os.makedirs(BK, exist_ok=True)
for f in ("visuals.luau", "script.luau"):
    dst = os.path.join(BK, "ORIG_" + f)
    if not os.path.exists(dst):
        shutil.copyfile(os.path.join(SRC, f), dst)

report = {}

# ---- 1) visuals.luau ----
p = os.path.join(SRC, "visuals.luau")
s = open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = 'local CoreGui = game:GetService("CoreGui")' + nl
assert old in s, "visuals.luau: linha do CoreGui nao encontrada"
assert "espContainer" not in s, "visuals.luau: conserto ja' aplicado"
s = s.replace(old, GUARD.replace("\n", nl), 1)
s = s.replace('local folder = CoreGui:FindFirstChild("Glorybound_ESP_Cache")',
              'local folder = espContainer():FindFirstChild("Glorybound_ESP_Cache")')
s = s.replace("folder.Parent = CoreGui", "folder.Parent = espContainer()")
open(p, "w", encoding="utf-8", newline="").write(s)
report["visuals"] = {"espContainer_usos": s.count("espContainer"), "bytes": len(s.encode())}

# ---- 2) script.luau ----
p2 = os.path.join(SRC, "script.luau")
s2 = open(p2, encoding="utf-8", newline="").read()
nl2 = "\r\n" if "\r\n" in s2 else "\n"
bad = 'game:GetService("CoreGui"):FindFirstChild("Glorybound_Refined_UI")'
assert bad in s2, "script.luau: acesso cru a CoreGui nao encontrado"
fixed = ('(function() local ok, cg = pcall(function() return game:GetService("CoreGui") end) '
         'return (ok and cg) or game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui") end)()'
         ':FindFirstChild("Glorybound_Refined_UI")')
s2 = s2.replace(bad, fixed)
open(p2, "w", encoding="utf-8", newline="").write(s2)
report["script"] = {"bytes": len(s2.encode()), "corrigido": fixed[:60] + "..."}

# ---- reempacota ----
out = {}
for src, dst in (("main.luau", "_main.bundle.lua"), ("script.luau", "_script.bundle.lua")):
    r = subprocess.run([DARKLUA, "process", os.path.join(SRC, src), os.path.join(SRC, dst), "-c", CFG],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    b = open(os.path.join(SRC, dst), "rb").read()
    out[src] = (len(b), hashlib.sha256(b).hexdigest()[:16])

# bundle do client (harness) e o irmao agora sao o FIXED real
shutil.copyfile(os.path.join(SRC, "_script.bundle.lua"), BAITS + "v157_sibling.lua")
report["bundles"] = out
report["sibling_baits"] = ("v157_sibling.lua",
                           os.path.getsize(BAITS + "v157_sibling.lua"),
                           hashlib.sha256(open(BAITS + "v157_sibling.lua", "rb").read()).hexdigest()[:16])
print(report)