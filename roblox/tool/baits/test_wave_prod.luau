-- test_wave_prod.luau — o "Ace de Produção": UI com Teleport / AFK / Server Change.
-- Escrito para o Core Runtime do hv-1 (injetado ou resolvido por require):
--   * Teleport  -> CFrame Lock mantém a posição contra a correção do servidor
--   * AFK       -> simula input (jump periódico) para não cair por inatividade
--   * Server Change -> força TeleportService:Teleport (muda de servidor) para exercitar o
--                      Session State Machine (World Watcher -> reset -> re-cert -> re-inject)
local Players = game:GetService("Players")
local TeleportService = game:GetService("TeleportService")
local telemetry = require("_hv1_modules.telemetry")
local lock = require("_hv1_modules.cframe_lock")

local TARGET = Vector3.new(0, 100, 0)
local lp = Players.LocalPlayer
_G._hv1_target_pos = TARGET
_G._hv1_wave_alive = true
_G._hv1_afk = false

local gui = Instance.new("ScreenGui")
gui.Name = "hv1_wave_prod"
gui.ResetOnSpawn = false
gui.Parent = lp:WaitForChild("PlayerGui")

local function botao(nome, texto, y)
    local b = Instance.new("TextButton")
    b.Name = nome
    b.Size = UDim2.new(0, 200, 0, 42)
    b.Position = UDim2.new(0, 24, 0, y)
    b.BackgroundColor3 = Color3.fromRGB(26, 26, 30)
    b.TextColor3 = Color3.fromRGB(232, 232, 232)
    b.Text = texto
    b.Parent = gui
    return b
end

local bTeleport = botao("teleport", "Teleport + Lock", 24)
local bAfk      = botao("afk", "AFK (auto-jump)", 74)
local bServer   = botao("server", "Server Change", 124)

lock.set_target(TARGET)
lock.enable()

local function char_hrp()
    local c = lp.Character
    return c, (c and c:FindFirstChild("HumanoidRootPart")) or nil
end

bTeleport.MouseButton1Click:Connect(function()
    local _, hrp = char_hrp()
    if hrp then hrp.CFrame = CFrame.new(TARGET) end
    lock.set_target(TARGET)
    telemetry.log("teleport")
end)

bAfk.MouseButton1Click:Connect(function()
    _G._hv1_afk = not _G._hv1_afk
    bAfk.Text = _G._hv1_afk and "AFK: ON" or "AFK (auto-jump)"
    telemetry.log("afk=" .. tostring(_G._hv1_afk))
end)

bServer.MouseButton1Click:Connect(function()
    telemetry.log("server_change")
    -- o Session State Machine do loader detecta o novo place_id/server e refaz
    -- limpar ancoras -> re-certificar LocalPlayer -> re-injetar Core Runtime
    pcall(function()
        TeleportService:Teleport(game.PlaceId, lp)
    end)
end)

while _G._hv1_wave_alive do
    if _G._hv1_afk then
        local _, hrp = char_hrp()
        local hum = lp.Character and lp.Character:FindFirstChildOfClass("Humanoid")
        if hum and hrp then
            hum.Jump = true            -- input simulado de pulo
        end
    end
    telemetry.log("tick")
    task.wait(1)
end

return lock.server_correction_count