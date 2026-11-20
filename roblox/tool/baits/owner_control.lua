-- owner_control.lua — v1.54: harness de medicao na VM DO CLIENTE. label=control.
-- Snapshot do PlayerGui ANTES, roda o corpo, reporta o DELTA (o que o chunk criou) + prova de origem.
local RS = game:GetService("ReplicatedStorage")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local lp = Players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")

-- espera a UI do LUGAR assentar (senao o delta mede o jogo, nao o chunk)
local settle_ms = 0
if pg then
	local prev, stable = #pg:GetDescendants(), 0
	while settle_ms < 20000 and stable < 2 do
		task.wait(0.5)
		settle_ms = settle_ms + 500
		local cur = #pg:GetDescendants()
		if cur == prev then stable = stable + 1 else stable = 0 end
		prev = cur
	end
end

local before = {}
if pg then
	for _, d in ipairs(pg:GetDescendants()) do before[d] = true end
end
local n_before = pg and #pg:GetDescendants() or 0
local t0 = os.clock()

local ok, ret = pcall(function()
	task.wait(0.1)  -- CONTROLE: nada do bundle
end)

local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end   -- settle curto: deixa o proprio chunk pendurar os filhos
local added, classes, new_guis = 0, {}, {}
local n_after = 0
if pg then
	for _, d in ipairs(pg:GetDescendants()) do
		n_after = n_after + 1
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
	place = game.PlaceId,
}

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({
		nonce = "control-" .. tostring(math.random(100000, 999999)),
		is_client = RunService:IsClient(),
		report = report,
	})
	print("OWNER[control] enviado ok=" .. tostring(ok) .. " added=" .. tostring(added)
		.. " before=" .. tostring(n_before) .. " after=" .. tostring(n_after)
		.. " settle=" .. tostring(settle_ms)
		.. " ms=" .. tostring(dt) .. " ret=" .. type(ret)
		.. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 160))))
else
	print("OWNER[control] relay=false ok=" .. tostring(ok) .. " added=" .. tostring(added)
		.. " ret=" .. type(ret) .. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 200))))
end
