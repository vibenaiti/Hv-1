-- v155_control.lua — v1.55 harness v2 (estado vivo). label=control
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
		local t = {}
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
	return { root = root, mw = mw, side = side, cont = cont, esp_switch = sw, toggle = tog }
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
	local tabs = {}
	if u.side then
		for _, c in ipairs(u.side:GetChildren()) do
			if c:IsA("TextButton") then
				tabs[#tabs + 1] = (c.Text or c.Name) .. "@" .. string.format("%d,%d|%dx%d",
					c.AbsolutePosition.X, c.AbsolutePosition.Y, c.AbsoluteSize.X, c.AbsoluteSize.Y)
			end
		end
	end
	return {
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
	}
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
local before = {}
if pg then for _, d in ipairs(pg:GetDescendants()) do before[d] = true end end
local sib = nil
if script and script.Parent then sib = script.Parent:FindFirstChild("script") end

-- 2) amostrador paralelo (roda durante e depois do corpo: e' ele que le os cliques)
local samples = {}
_G.HV555 = { label = "control", samples = samples, report = nil }
local stop = false
task.spawn(function()
	local n = 0
	while not stop and n < 900 do
		local st = ui_state() or {}
		local e = {}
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
	task.wait(0.1)  -- CONTROLE: sem o bundle
end)
local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end

local added, classes, new_guis = 0, {}, {}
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
local cls = {}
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

local report = {
	label = "control",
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
}
_G.HV555.report = report

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({ nonce = "control-" .. tostring(math.random(100000, 999999)), is_client = RunService:IsClient(), report = report })
end
print("HV555[control] ok=" .. tostring(ok) .. " added=" .. tostring(added) .. " before=" .. tostring(n_before)
	.. " after=" .. tostring(n_after) .. " sib=" .. tostring(sib ~= nil) .. " hl=" .. tostring(h_before) .. "->" .. tostring(highlights())
	.. " ms=" .. tostring(dt) .. " ret=" .. type(ret) .. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 200))))
