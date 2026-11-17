-- test_wave_resilient.luau — Ace de resistência: CFrame Lock + Stress (100 teleports/s) + Server Jump.
-- Escrito para rodar sobre o Core Runtime do hv-1 (lock + telemetria resolvidos por require).
local Players = game:GetService("Players")
local TeleportService = game:GetService("TeleportService")
local telemetry = require("_hv1_modules.telemetry")
local lock = require("_hv1_modules.cframe_lock")

local lp = Players.LocalPlayer
local BASE = Vector3.new(0, 100, 0)
_G._hv1_target_pos = BASE
_G._hv1_wave_alive = true

local gui = Instance.new("ScreenGui")
gui.Name = "hv1_resilient"
gui.ResetOnSpawn = false
gui.Parent = lp:WaitForChild("PlayerGui")

local function botao(nome, texto, y)
    local b = Instance.new("TextButton")
    b.Name = nome
    b.Size = UDim2.new(0, 210, 0, 42)
    b.Position = UDim2.new(0, 24, 0, y)
    b.BackgroundColor3 = Color3.fromRGB(24, 24, 28)
    b.TextColor3 = Color3.fromRGB(235, 235, 235)
    b.Text = texto
    b.Parent = gui
    return b
end

-- Telemetria v1.0: FPS em tempo real + status do Signature Drift do loader
local hud = Instance.new("TextLabel")
hud.Name = "hud"
hud.Size = UDim2.new(0, 300, 0, 24)
hud.Position = UDim2.new(0, 24, 0, 174)
hud.BackgroundTransparency = 1
hud.TextColor3 = Color3.fromRGB(120, 255, 160)
hud.TextXAlignment = Enum.TextXAlignment.Left
hud.Text = "FPS: -- | drift: --"
hud.Parent = gui

local frames, fps_t0 = 0, os.clock()
local fps, fps_min = 0, 1e9
local function atualizar_hud()
    hud.Text = string.format("FPS: %d (min %d) | drift: %s | corr: %d",
        fps, (fps_min == 1e9 and fps or fps_min),
        tostring(_G._hv1_drift_status or "sem-drift"), lock.server_correction_count)
end

local bLock   = botao("lock", "CFrame Lock: ON", 24)
local bStress = botao("stress", "Stress: 100 teleports/1s", 74)
local bJump   = botao("jump", "Server Jump", 124)

local function hrp()
    local c = lp.Character
    return c and c:FindFirstChild("HumanoidRootPart") or nil
end

lock.set_target(BASE)
lock.enable()

bLock.MouseButton1Click:Connect(function()
    if lock.enabled then lock.disable(); bLock.Text = "CFrame Lock: OFF"
    else lock.enable(); lock.set_target(BASE); bLock.Text = "CFrame Lock: ON" end
    telemetry.log("lock_toggle")
end)

-- Stress: 100 teleports em 1 s. Cada escrita passa pelo Core Runtime (lock) e, no loader, pela
-- escrita fatiada (bursts de 4 KB). O alvo muda a cada iteração para forçar o lock a corrigir.
bStress.MouseButton1Click:Connect(function()
    local t0 = os.clock()
    local aplicados = 0
    for i = 1, 100 do
        local pos = BASE + Vector3.new((i % 10) * 2, 0, math.floor(i / 10) * 2)
        _G._hv1_target_pos = pos
        local h = hrp()
        if h then h.CFrame = CFrame.new(pos); aplicados = aplicados + 1 end
        task.wait(0.01)          -- 100 iterações ≈ 1 s
    end
    local dt = os.clock() - t0
    _G._hv1_target_pos = BASE
    telemetry.log(string.format("stress aplicados=%d em %.2fs (%.0f/s) fps_min=%d correcoes=%d drift=%s",
        aplicados, dt, aplicados / (dt > 0 and dt or 1), fps_min, lock.server_correction_count,
        tostring(_G._hv1_drift_status or "sem-drift")))
end)

-- Server Jump: exercita a Session State Machine (place/server novo -> reset -> re-cert -> re-inject)
bJump.MouseButton1Click:Connect(function()
    telemetry.log("server_jump")
    pcall(function()
        local ok, err = pcall(function() return TeleportService:GetPlayerPlaceInstanceAsync(lp.UserId) end)
        local place = game.PlaceId
        TeleportService:Teleport(place, lp)
    end)
end)

while _G._hv1_wave_alive do
    frames = frames + 1
    local dt = os.clock() - fps_t0
    if dt >= 1.0 then
        fps = math.floor(frames / dt)
        if fps < fps_min then fps_min = fps end
        frames, fps_t0 = 0, os.clock()
        atualizar_hud()
        telemetry.log(string.format("fps=%d min=%d drift=%s", fps, fps_min,
            tostring(_G._hv1_drift_status or "sem-drift")))
    end
    telemetry.log("tick")
    task.wait(1)
end

return lock.server_correction_count