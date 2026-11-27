-- cframe_lock.luau — o "CFrame Lock" (domínio da replicação).
-- O loader instala este módulo em _hv1_modules.cframe_lock; o script principal faz
--   local lock = require("_hv1_modules.cframe_lock")
-- e o lock passa a rodar no RunService.Heartbeat (todo frame), forçando o CFrame do
-- HumanoidRootPart para _hv1_target_pos e CONTANDO as correções do servidor.
local RunService = game:GetService("RunService")
local Players = game:GetService("Players")

local lock = {}
lock.target = Vector3.new(0, 100, 0)
lock.server_correction_count = 0
lock.delta_cframe = 0          -- último delta medido entre a posição "corrigida" e o alvo
lock.applied = 0               -- quantos frames o lock escreveu
lock.conn = nil
lock.enabled = false

function lock.set_target(v)
    lock.target = v
    _G._hv1_target_pos = v     -- chave lida a cada frame (troca de alvo sem recriar o hook)
end

function lock.enable()
    if lock.conn then return true end
    lock.enabled = true
    lock.conn = RunService.Heartbeat:Connect(function()
        local lp = Players.LocalPlayer
        if not lp then return end
        local char = lp.Character
        if not char then return end
        local hrp = char:FindFirstChild("HumanoidRootPart")
        if not hrp then return end
        local alvo = _G._hv1_target_pos or lock.target
        local pos = hrp.CFrame.Position
        local d = (pos - alvo).Magnitude
        if d > 0.01 then
            -- o servidor "puxou" o jogador: registra a correção e reescreve o CFrame
            lock.server_correction_count = lock.server_correction_count + 1
            lock.delta_cframe = d
            hrp.CFrame = CFrame.new(alvo)
            lock.applied = lock.applied + 1
        end
    end)
    return true
end

function lock.disable()
    if lock.conn then lock.conn:Disconnect(); lock.conn = nil end
    lock.enabled = false
end

function lock.stats()
    return {
        enabled = lock.enabled,
        server_correction_count = lock.server_correction_count,
        delta_cframe = lock.delta_cframe,
        applied = lock.applied,
        target = tostring(lock.target),
    }
end

_G._hv1_lock = lock
return lock