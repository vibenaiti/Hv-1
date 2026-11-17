-- test_wave.luau — o "Ace" do hv-1: UI + botão de teleporte + CFrame Lock + telemetria por require.
-- Uso: hv_dr <pid> --run test_wave.luau --module RobloxPlayerBeta.exe ... (o loader resolve
-- require("_hv1_modules.*") para os blobs pré-compilados e ancora o Proto contra a GC).
local Players = game:GetService("Players")
local telemetry = require("_hv1_modules.telemetry")
local lock = require("_hv1_modules.cframe_lock")

local TARGET = Vector3.new(0, 100, 0)
local lp = Players.LocalPlayer

-- Chaves que o loader e o lock leem (troca de alvo sem recriar nada)
_G._hv1_target_pos = TARGET
_G._hv1_wave_alive = true

-- UI mínima: um botão que teleporta e liga o lock
local gui = Instance.new("ScreenGui")
gui.Name = "hv1_wave"
gui.DisplayOrder = 999
gui.ResetOnSpawn = false
gui.Parent = lp:WaitForChild("PlayerGui")

local btn = Instance.new("TextButton")
btn.Name = "go"
btn.Size = UDim2.new(0, 180, 0, 46)
btn.Position = UDim2.new(0, 24, 0, 24)
btn.BackgroundColor3 = Color3.fromRGB(28, 28, 32)
btn.TextColor3 = Color3.fromRGB(230, 230, 230)
btn.Text = "Teleportar + Lock"
btn.Parent = gui

lock.set_target(TARGET)
lock.enable()

local function teleportar()
    local char = lp.Character
    if not char then return false end
    local hrp = char:FindFirstChild("HumanoidRootPart")
    if not hrp then return false end
    hrp.CFrame = CFrame.new(TARGET)
    return true
end

btn.MouseButton1Click:Connect(function()
    teleportar()
    lock.set_target(TARGET)
    telemetry.log("click")
end)

-- Laço principal: quem garante que este Proto não morre na GC é o Anchor do loader
-- (chave _hv1_anchors, verificada a cada 100 ms; se sumir, ele re-injeta este mesmo blob).
local report_every = 1
local n = 0
while _G._hv1_wave_alive do
    n = n + 1
    if n % report_every == 0 then
        local pos = telemetry.log("tick")
        if lock.server_correction_count > 0 and n % 5 == 0 then
            print(string.format("[hv1-lock] correcoes=%d delta=%.2f pos=%s",
                lock.server_correction_count, lock.delta_cframe, tostring(pos)))
        end
    end
    task.wait(1)
end

return lock.server_correction_count