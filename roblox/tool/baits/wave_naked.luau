-- wave_naked.luau — onda "nua": só a lógica do usuário, SEM Core Runtime.
-- Serve para provar o Zero-Config: o hv-1 detecta que faltam o target/lock e injeta o Core Runtime.
local Players = game:GetService("Players")

local lp = Players.LocalPlayer
local voltas = 0

while voltas < 1000000 do
    voltas = voltas + 1
    print("[naked] volta", voltas)
    task.wait(1)
end

return voltas