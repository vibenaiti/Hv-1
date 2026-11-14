-- t_C_inprocess.lua : cita capacidades que exigem execucao DENTRO do cliente.
-- Espera-se: miss nomeado (hookfunction / getrawmetatable / getconnections).
local ok, err = pcall(function()
    local mt = getrawmetatable(game)
    hookfunction(print, function() end)
    local c = getconnections(game.Players.LocalPlayer.CharacterAdded)
    return mt, c
end)
print("[t_C] ok=" .. tostring(ok) .. " err=" .. tostring(err))
