"""gen_owner_v155.py — baits da v1.55: harness v2 (estado vivo) para o playtest no place do dono.

Gera:
  baits/v155_client.lua   = bundle do main.luau (jeto do dono) + harness v2
  baits/v155_control.lua  = harness v2 SEM o bundle (CONTROLE negativo)
  baits/v155_sibling.lua  = bundle do script.luau (o IRMAO ModuleScript "script" que o main procura)

Bundles feitos com darklua 0.19.0 (C:/hv/darklua/darklua.exe) + roblox/tool/rbxcc/bundle.json5:
  main.luau   -> 54.839 B (byte-identico ao _t.lua que a v1.54 mediu)
  script.luau -> 26.414 B

Harness v2 (o que a v1.55 precisa medir):
  1. settle do PlayerGui -> snapshot -> roda o corpo -> delta por classe (instrumento da v1.54, mantido)
  2. amostrador paralelo (task.spawn) a cada 200 ms: nos do PlayerGui, modelos com "GloryHighlight",
     nomes do CoreGui, visibilidade da janela, aba ativa, cor do switch do ESP
     -> ms_1o_screengui, ms_alvo, e a LINHA DO TEMPO que os cliques (D3) leem por antes/depois
  3. camera: FieldOfView (graus), ViewportSize, WorldToViewportPoint de alvo real + caixa por tan(fov/2)
     e a caixa "ingenua" (fov tratado como radianos) para expor o fator 65,7x
  4. marcador _G.HV555 = {report, samples} para leitura pelo eval_client_runtime do Studio MCP
  5. relay (owner_server.lua) para a prova FORA do processo (is_client/user_id) — canal da v1.53
"""
import hashlib
import os
import subprocess

SRC = r"C:/Users/Administrator/AppData/Local/Wave/Projects/123/src"
BASE = r"C:/Users/Administrator/work/hv-1/roblox/tool/baits/"
DARKLUA = r"C:/hv/darklua/darklua.exe"
CFG = r"C:/Users/Administrator/work/hv-1/roblox/tool/rbxcc/bundle.json5"

HARNESS = '''-- {fname} — v1.55 harness v2 (estado vivo). label={label}
-- Mede o DELTA no PlayerGui (com settle), a linha do tempo do estado (para ler os cliques) e a camera.
local RS = game:GetService("ReplicatedStorage")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local CoreGui = game:GetService("CoreGui")
local lp = Players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")

local function gui_nodes() return pg and #pg:GetDescendants() or -1 end
local function highlights()
	local n = 0
	for _, m in ipairs(workspace:GetChildren()) do
		if m:IsA("Model") and m:FindFirstChild("GloryHighlight") then n = n + 1 end
	end
	return n
end
local function coregui_names()
	local okc, res = pcall(function()
		local t = {{}}
		for _, c in ipairs(CoreGui:GetChildren()) do t[#t + 1] = c.ClassName .. ":" .. c.Name end
		table.sort(t)
		return table.concat(t, ",")
	end)
	if okc then return res end
	return "ERRO_ACCESSAO:" .. tostring(res):sub(1, 120)
end
local function find_ui()
	local root
	if pg then
		for _, c in ipairs(pg:GetChildren()) do
			if c:IsA("ScreenGui") and c:FindFirstChild("MainWindow", true) then root = c end
		end
	end
	if not root then
		local okc, cg = pcall(function() return CoreGui:FindFirstChild("Glorybound_Refined_UI") end)
		if okc and cg then root = cg end
	end
	if not root then return nil end
	local mw = root:FindFirstChild("MainWindow", true)
	local side = mw and mw:FindFirstChild("Sidebar", true)
	local cont = mw and mw:FindFirstChild("ContentContainer", true)
	local sw
	if cont then
		for _, f in ipairs(cont:GetDescendants()) do
			if f:IsA("Frame") then
				local lb = f:FindFirstChildOfClass("TextLabel")
				if lb and lb.Text == "ESP" then sw = f:FindFirstChild("switch") end
			end
		end
	end
	local tog = mw and mw:FindFirstChild("ToggleUI", true)
	return {{ root = root, mw = mw, side = side, cont = cont, esp_switch = sw, toggle = tog }}
end
local function ui_state()
	local u = find_ui()
	if not u then return nil end
	local s = u.esp_switch
	local active, visiveis = "?", 0
	if u.cont then
		for _, c in ipairs(u.cont:GetChildren()) do
			if c:IsA("GuiObject") and c.Visible then
				visiveis = visiveis + 1
				active = string.gsub(c.Name, "_Content$", "")
			end
		end
	end
	local tabs = {{}}
	if u.side then
		for _, c in ipairs(u.side:GetChildren()) do
			if c:IsA("TextButton") then
				tabs[#tabs + 1] = (c.Text or c.Name) .. "@" .. string.format("%d,%d|%dx%d",
					c.AbsolutePosition.X, c.AbsolutePosition.Y, c.AbsoluteSize.X, c.AbsoluteSize.Y)
			end
		end
	end
	return {{
		active_tab = active,
		tabs_visiveis = visiveis,
		sidebar_botoes = table.concat(tabs, " "),
		window_visible = u.mw and u.mw.Visible or nil,
		sidebar_visible = u.side and u.side.Visible or nil,
		content_visible = u.cont and u.cont.Visible or nil,
		window_size = u.mw and tostring(math.floor(u.mw.AbsoluteSize.X)) .. "x" .. tostring(math.floor(u.mw.AbsoluteSize.Y)) or nil,
		toggle_text = u.toggle and u.toggle.Text or nil,
		esp_switch = s and string.format("%d,%d,%d", s.BackgroundColor3.R * 255, s.BackgroundColor3.G * 255, s.BackgroundColor3.B * 255) or nil,
		esp_pos = s and string.format("%d,%d|%dx%d", s.AbsolutePosition.X, s.AbsolutePosition.Y, s.AbsoluteSize.X, s.AbsoluteSize.Y) or nil,
		toggle_pos = u.toggle and string.format("%d,%d|%dx%d", u.toggle.AbsolutePosition.X, u.toggle.AbsolutePosition.Y, u.toggle.AbsoluteSize.X, u.toggle.AbsoluteSize.Y) or nil,
	}}
end

-- 1) settle do lugar
local settle_ms = 0
if pg then
	local prev, stable = gui_nodes(), 0
	while settle_ms < 20000 and stable < 2 do
		task.wait(0.5)
		settle_ms = settle_ms + 500
		local cur = gui_nodes()
		if cur == prev then stable = stable + 1 else stable = 0 end
		prev = cur
	end
end

local n_before = gui_nodes()
local h_before = highlights()
local before = {{}}
if pg then for _, d in ipairs(pg:GetDescendants()) do before[d] = true end end
local sib = nil
if script and script.Parent then sib = script.Parent:FindFirstChild("script") end

-- 2) amostrador paralelo (roda durante e depois do corpo: e' ele que le os cliques)
local samples = {{}}
_G.HV555 = {{ label = "{label}", samples = samples, report = nil }}
local stop = false
task.spawn(function()
	local n = 0
	while not stop and n < 900 do
		local st = ui_state() or {{}}
		local e = {{}}
		for k, v in pairs(st) do e[k] = v end
		e.t = math.floor(os.clock() * 1000)
		e.nodes = gui_nodes()
		e.hl = highlights()
		samples[#samples + 1] = e
		n = n + 1
		task.wait(0.2)
	end
end)

-- 3) corpo
local t0 = os.clock()
local ok, ret = pcall(function()
{body}
end)
local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end

local added, classes, new_guis = 0, {{}}, {{}}
local n_after = gui_nodes()
if pg then
	for _, d in ipairs(pg:GetDescendants()) do
		if not before[d] then
			added = added + 1
			classes[d.ClassName] = (classes[d.ClassName] or 0) + 1
			if d:IsA("ScreenGui") then
				new_guis[#new_guis + 1] = d.Name .. "|enabled=" .. tostring(d.Enabled)
			end
		end
	end
end
local cls = {{}}
for k, v in pairs(classes) do cls[#cls + 1] = k .. "=" .. tostring(v) end
table.sort(cls)

-- 4) camera / projecao (D2)
local cam = workspace.CurrentCamera
local fov, vp, tx, ty, tz, onscr, dist, tgt = nil, nil, nil, nil, nil, nil, nil, "nenhum"
if cam then
	fov = cam.FieldOfView
	vp = cam.ViewportSize
	local cpos = cam.CFrame.Position
	local cand, best
	if cam then
		local look = cam.CFrame.LookVector
		local cpos2 = cam.CFrame.Position
		local function score(part)
			if not part then return nil end
			local d = part.Position - cpos2
			local dist = d.Magnitude
			if dist < 2 then return nil end
			local dot = d.Unit:Dot(look)
			if dot <= 0.2 then return nil end
			return dot, part
		end
		for _, p in ipairs(Players:GetPlayers()) do
			if p ~= lp and p.Character then
				local s, part = score(p.Character:FindFirstChild("HumanoidRootPart"))
				if s and (not best or s > best) then best, cand = s, part end
			end
		end
		for _, m in ipairs(workspace:GetChildren()) do
			if m:IsA("Model") then
				local s, part = score(m:FindFirstChild("HumanoidRootPart") or m:FindFirstChildWhichIsA("BasePart"))
				if s and (not best or s > best) then best, cand = s, part end
			end
		end
	end
	if cand then
		tgt = cand:GetFullName()
		dist = math.floor((cand.Position - cpos).Magnitude)
		local pt, on = cam:WorldToViewportPoint(cand.Position)
		tx, ty, tz, onscr = pt.X, pt.Y, pt.Z, on
	end
end
local box_real, box_naive = nil, nil
if fov and vp and dist and dist > 0 then
	local hworld = 5.0
	box_real = math.floor(hworld / dist * (vp.Y / 2) / math.tan(math.rad(fov / 2)))
	box_naive = math.floor(hworld / dist * (vp.Y / 2) / math.tan(fov / 2))
end

local ms_first, ms_target = nil, nil
local target_nodes = n_before + 1
for _, s in ipairs(samples) do
	if s.nodes and s.nodes > n_before and not ms_first then ms_first = s.t end
	if s.nodes and s.nodes >= target_nodes and not ms_target then ms_target = s.t end
end

local report = {{
	label = "{label}",
	ok = ok,
	ret_type = type(ret),
	error = (ok and "" or tostring(ret or ""):sub(1, 300)),
	ms = dt,
	settle_ms = settle_ms,
	before = n_before,
	after = n_after,
	added = added,
	classes = table.concat(cls, ","),
	new_guis = table.concat(new_guis, ","),
	sibling_presente = (sib ~= nil),
	sibling_classe = sib and sib.ClassName or "",
	highlight_modelos_before = h_before,
	highlight_modelos_after = highlights(),
	coregui = coregui_names(),
	fov = fov,
	vp = vp and (math.floor(vp.X) .. "x" .. math.floor(vp.Y)) or "",
	alvo = tgt,
	alvo_dist = dist,
	w2s = (tx and string.format("%d,%d|z=%d|onscreen=%s", tx, ty, tz, tostring(onscr))) or "",
	box_tan_fov_graus = box_real,
	box_fov_em_radianos = box_naive,
	place = game.PlaceId,
}}
_G.HV555.report = report

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({{ nonce = "{label}-" .. tostring(math.random(100000, 999999)), is_client = RunService:IsClient(), report = report }})
end
print("HV555[{label}] ok=" .. tostring(ok) .. " added=" .. tostring(added) .. " before=" .. tostring(n_before)
	.. " after=" .. tostring(n_after) .. " sib=" .. tostring(sib ~= nil) .. " hl=" .. tostring(h_before) .. "->" .. tostring(highlights())
	.. " ms=" .. tostring(dt) .. " ret=" .. type(ret) .. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 200))))
'''

SERVER = open(BASE + "owner_server.lua", encoding="utf-8").read()


def bundle(src, out):
    r = subprocess.run([DARKLUA, "process", os.path.join(SRC, src), os.path.join(SRC, out),
                        "-c", CFG], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    p = os.path.join(SRC, out)
    return open(p, "rb").read()

main_b = bundle("main.luau", "_main.bundle.lua")
sib_b = bundle("script.luau", "_script.bundle.lua")

files = []
for fname, label, body in ((BASE + "v155_client.lua", "owner", main_b.decode("utf-8", "replace")),
                           (BASE + "v155_control.lua", "control", "\ttask.wait(0.1)  -- CONTROLE: sem o bundle")):
    txt = HARNESS.format(fname=os.path.basename(fname), label=label, body=body)
    assert "]==]" not in txt
    open(fname, "w", encoding="utf-8", newline="\n").write(txt)
    files.append((os.path.basename(fname), len(txt.encode()), hashlib.sha256(txt.encode()).hexdigest()[:12]))

open(BASE + "v155_sibling.lua", "wb").write(sib_b)
files.append(("v155_sibling.lua", len(sib_b), hashlib.sha256(sib_b).hexdigest()[:12]))

print("main_bundle=%d script_bundle=%d" % (len(main_b), len(sib_b)))
for n, b, h in files:
    print("%-20s bytes=%d sha=%s" % (n, b, h))