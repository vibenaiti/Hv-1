-- relay_server.lua — v1.53: o SERVIDOR do lugar só TRANSPORTA o que o CLIENTE emitiu (HttpService é
-- server-only: "Http requests can only be executed by game server"). O payload publicado leva a identidade
-- do jogador que disparou, então o evento prova que o LocalScript rodou na VM do cliente.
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
		kind = "relay",
		is_client = payload.is_client == true,
		user_id = plr.UserId,
		player_name = plr.Name,
		has_uinput = payload.has_uinput == true,
		place = game.PlaceId,
	})
	local ok, resp = pcall(function()
		return http:PostAsync("http://127.0.0.1:8765/e1", body, Enum.HttpContentType.ApplicationJson)
	end)
	print("HVRELAY from=" .. plr.Name .. " uid=" .. tostring(plr.UserId)
		.. " is_client=" .. tostring(payload.is_client) .. " POST ok=" .. tostring(ok)
		.. " nonce=" .. tostring(payload.nonce))
end)
print("HVRELAY servidor pronto (RemoteEvent em ReplicatedStorage)")