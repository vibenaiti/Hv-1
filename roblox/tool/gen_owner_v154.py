"""gen_owner_v154.py — monta os baits da v1.54 (medida com CONTROLE, nao inventario global).

  owner_client.lua   -> bundle do projeto do dono (Wave 123/src) rodando na VM DO CLIENTE (replicacao)
  owner_control.lua  -> MESMO harness sem o bundle (CONTROLE: o que o proprio lugar cria na mesma janela)

O harness tira snapshot de `PlayerGui:GetDescendants()` ANTES de rodar o chunk e reporta so o DELTA
(instancias criadas durante a execucao), por classe. Sem o controle, o inventario do PlayerGui mede a UI do
proprio lugar (medido: HUD_Unificada / Bag_Inventario / Freecam nao existem no bundle).

owner_server.lua: relay do lugar (HTTP e' server-only) que transporta o relatorio e acrescenta a identidade do
jogador que disparou.
"""
import hashlib

BUNDLE = r"C:/Users/Administrator/AppData/Local/Wave/Projects/123/src/_t.lua"
BASE = r"C:/Users/Administrator/work/hv-1/roblox/tool/baits/"
OUT_C = BASE + "owner_client.lua"
OUT_CTL = BASE + "owner_control.lua"
OUT_S = BASE + "owner_server.lua"

HARNESS = '''-- {fname} — v1.54: harness de medicao na VM DO CLIENTE. label={label}.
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

local before = {{}}
if pg then
	for _, d in ipairs(pg:GetDescendants()) do before[d] = true end
end
local n_before = pg and #pg:GetDescendants() or 0
local t0 = os.clock()

local ok, ret = pcall(function()
{body}
end)

local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end   -- settle curto: deixa o proprio chunk pendurar os filhos
local added, classes, new_guis = 0, {{}}, {{}}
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
local cls = {{}}
for k, v in pairs(classes) do cls[#cls + 1] = k .. "=" .. tostring(v) end
table.sort(cls)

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
	place = game.PlaceId,
}}

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({{
		nonce = "{label}-" .. tostring(math.random(100000, 999999)),
		is_client = RunService:IsClient(),
		report = report,
	}})
	print("OWNER[{label}] enviado ok=" .. tostring(ok) .. " added=" .. tostring(added)
		.. " before=" .. tostring(n_before) .. " after=" .. tostring(n_after)
		.. " settle=" .. tostring(settle_ms)
		.. " ms=" .. tostring(dt) .. " ret=" .. type(ret)
		.. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 160))))
else
	print("OWNER[{label}] relay=false ok=" .. tostring(ok) .. " added=" .. tostring(added)
		.. " ret=" .. type(ret) .. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 200))))
end
'''

SERVER = '''-- owner_server.lua — v1.54: relay do lugar. Transporta o relatorio do cliente (HTTP e' server-only) e
-- acrescenta a identidade do jogador que disparou (prova de que o LocalScript rodou na VM do cliente).
local RS = game:GetService("ReplicatedStorage")
local http = game:GetService("HttpService")

local ev = RS:FindFirstChild("HVRelay")
if not ev then
	ev = Instance.new("RemoteEvent")
	ev.Name = "HVRelay"
	ev.Parent = RS
end

ev.OnServerEvent:Connect(function(plr, payload)
	payload = payload or {}
	local body = http:JSONEncode({
		nonce = tostring(payload.nonce or "?"),
		kind = "owner",
		is_client = payload.is_client == true,
		user_id = plr.UserId,
		player_name = plr.Name,
		place = game.PlaceId,
		report = payload.report,
	})
	local ok, resp = pcall(function()
		return http:PostAsync("http://127.0.0.1:8765/e1", body, Enum.HttpContentType.ApplicationJson)
	end)
	print("HVRELAY owner from=" .. plr.Name .. " uid=" .. tostring(plr.UserId)
		.. " POST ok=" .. tostring(ok) .. " len=" .. tostring(#body))
end)
print("HVRELAY owner pronto (RemoteEvent em ReplicatedStorage)")
'''

bundle = open(BUNDLE, "r", encoding="utf-8", errors="replace").read()
assert "]==]" not in bundle, "bundle contem o delimitador [==[ ... ]==]"

for fname, label, body in ((OUT_C, "owner", bundle),
                           (OUT_CTL, "control", "\ttask.wait(0.1)  -- CONTROLE: nada do bundle")):
    txt = HARNESS.format(fname=fname.rsplit("/", 1)[-1], label=label, body=body)
    open(fname, "w", encoding="utf-8", newline="\n").write(txt)
    print("%-20s bytes=%d sha=%s" % (fname.rsplit("/", 1)[-1], len(txt.encode()),
                                     hashlib.sha256(txt.encode()).hexdigest()[:12]))

open(OUT_S, "w", encoding="utf-8", newline="\n").write(SERVER)
print("bundle_bytes=%d | owner_server.lua bytes=%d" % (len(bundle.encode()), len(SERVER.encode())))