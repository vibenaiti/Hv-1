-- game_props: compara propriedades de game que o cliente sempre tem (string/numero) com o que o
-- nosso executor devolve. Um nil/false onde o cliente devolve valor truthy muda o fluxo do payload.
local g = (getgenv and getgenv()) or _G
print("[[G]] PlaceId              type=" .. type(game.PlaceId) .. " val=" .. tostring(game.PlaceId))
print("[[G]] GameId               type=" .. type(game.GameId) .. " val=" .. tostring(game.GameId))
print("[[G]] JobId                type=" .. type(game.JobId) .. " val=" .. tostring(game.JobId))
print("[[G]] PrivateServerId      type=" .. type(game.PrivateServerId) .. " val=[" .. tostring(game.PrivateServerId) .. "]")
print("[[G]] PrivateServerOwnerId type=" .. type(game.PrivateServerOwnerId) .. " val=" .. tostring(game.PrivateServerOwnerId))
print("[[G]] PlaceVersion         type=" .. type(game.PlaceVersion) .. " val=" .. tostring(game.PlaceVersion))
print("[[G]] CreatorId            type=" .. type(game.CreatorId) .. " val=" .. tostring(game.CreatorId))
print("[[G]] CreatorType          type=" .. type(game.CreatorType) .. " val=" .. tostring(game.CreatorType))
print("[[G]] Workspace            type=" .. type(workspace) .. " val=" .. tostring(workspace and workspace.Name))
local P = game:GetService("Players")
print("[[G]] LocalPlayer          type=" .. type(P.LocalPlayer) .. " val=" .. tostring(P.LocalPlayer and P.LocalPlayer.Name))
print("[[G]] NumPlayers           type=" .. type(P.NumPlayers) .. " val=" .. tostring(P.NumPlayers))
local ch = P:GetChildren()
print("[[G]] players children n=" .. tostring(#ch) .. " first type=" .. type(ch[1]))
if ch[1] then print("[[G]] first.UserId         type=" .. type(ch[1].UserId) .. " val=" .. tostring(ch[1].UserId)) end
local rs = game:GetService("ReplicatedStorage")
print("[[G]] RS children n=" .. tostring(#rs:GetChildren()) .. " first=" .. tostring(rs:GetChildren()[1] and rs:GetChildren()[1].Name))
print("[[G]] PSID truthy? " .. tostring(game.PrivateServerId and "SIM" or "NAO"))
print("[[G]] fim")
