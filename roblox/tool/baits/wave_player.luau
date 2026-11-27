-- wave_player.luau — script de teste QUE DEPENDE do jogador.
-- Serve para exercitar o oráculo de dependência: as chaves "Players" e "LocalPlayer" aparecem como
-- CONSTANTES de string no bytecode (não em comentário), então o scanner tem de vê-las e obrigar o
-- loader a voltar ao modo estrito quando o usuário passou --no-player-dep.
local Players = game:GetService("Players")
local lp = Players.LocalPlayer
if not lp then
    return 0
end
local char = lp.Character
local gui = lp:FindFirstChildOfClass("PlayerGui")
return (char and 1 or 0) + (gui and 1 or 0) + 1