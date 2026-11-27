-- owner_server.lua — v1.54: relay do lugar. Transporta o relatorio do cliente (HTTP e' server-only) e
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
