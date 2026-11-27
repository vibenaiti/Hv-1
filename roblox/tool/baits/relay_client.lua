-- relay_client.lua — v1.53: LocalScript na VM DO CLIENTE. NÃO faz HTTP (o cliente não pode); emite o seu
-- payload por RemoteEvent e o servidor do lugar transporta. A prova de origem vai no payload
-- (is_client=true, has_uinput) e o servidor acrescenta user_id/player_name do jogador que disparou.
local RS = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local Players = game:GetService("Players")
local UIS = game:GetService("UserInputService")

local ev
for _ = 1, 60 do
	ev = RS:FindFirstChild("HVRelay")
	if ev then break end
	task.wait(0.25)
end
if not ev then
	print("PLACE_C relay=false motivo=SEM_REMOTEEVENT")
	return
end

local lp = Players.LocalPlayer
local nonce = "R-" .. tostring(math.random(100000, 999999)) .. "-" .. tostring(math.floor(os.clock() * 1000))
ev:FireServer({
	nonce = nonce,
	is_client = RunService:IsClient(),
	has_uinput = (UIS ~= nil),
})
print("PLACE_C relay=true is_client=" .. tostring(RunService:IsClient())
	.. " uid=" .. tostring(lp and lp.UserId) .. " nonce=" .. nonce)