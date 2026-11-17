-- bait com dependencia de jogador (dep=1): usa LocalPlayer pelo nome do servico
local Players = game:GetService("Players")
local lp = Players.LocalPlayer
if lp == nil then return 0 end
return 1
