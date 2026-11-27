local http = game:GetService("HttpService")
local nonce = "A-" .. tostring(math.random(100000, 999999)) .. "-" .. tostring(math.floor(os.clock() * 1000))
-- v1.53: o Script de SERVIDOR e' o CONTROLE NEGATIVO da prova de origem: is_client tem de vir false e
-- user_id 0 (no servidor nao ha' LocalPlayer).
local body = http:JSONEncode({nonce = nonce, kind = "A", place = game.PlaceId,
	is_client = game:GetService("RunService"):IsClient(),
	user_id = 0, player_name = "?", has_uinput = (game:GetService("UserInputService") ~= nil)})
local ok, resp = pcall(function()
	return http:PostAsync("http://127.0.0.1:8765/e1", body, Enum.HttpContentType.ApplicationJson)
end)
print("PLACE_A POST ok=" .. tostring(ok) .. " nonce=" .. nonce .. " resp=" .. tostring(resp))