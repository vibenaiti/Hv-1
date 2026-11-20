-- place_c_client.lua — ORDEM v1.53 E1: LocalScript que roda NA VM DO CLIENTE (StarterPlayerScripts).
-- Prova de origem no payload: is_client (RunService), user_id (LocalPlayer), has_uinput (servico client-only).
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UIS = game:GetService("UserInputService")
local http = game:GetService("HttpService")

local lp = Players.LocalPlayer
local nonce = "C-" .. tostring(math.random(100000, 999999)) .. "-" .. tostring(math.floor(os.clock() * 1000))
local body = http:JSONEncode({
	nonce = nonce,
	kind = "client",
	is_client = RunService:IsClient(),
	user_id = (lp and lp.UserId) or 0,
	player_name = (lp and lp.Name) or "?",
	has_uinput = (UIS ~= nil),
	place = game.PlaceId,
})
local ok, resp = pcall(function()
	return http:PostAsync("http://127.0.0.1:8765/e1", body, Enum.HttpContentType.ApplicationJson)
end)
print("PLACE_C is_client=" .. tostring(RunService:IsClient())
	.. " uid=" .. tostring(lp and lp.UserId)
	.. " POST ok=" .. tostring(ok) .. " nonce=" .. nonce .. " resp=" .. tostring(resp))