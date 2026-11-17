-- telemetry.luau — sub-módulo de telemetria (namespace _hv1_modules.telemetry).
-- O resolver do loader casa o nome com o blob pré-compilado; o script principal chama
--   local telemetry = require("_hv1_modules.telemetry")
local Players = game:GetService("Players")

local telemetry = {}
telemetry.samples = 0
telemetry.last_pos = nil
telemetry.history = {}

function telemetry.log(tag)
    telemetry.samples = telemetry.samples + 1
    local lp = Players.LocalPlayer
    local pos = "sem-character"
    if lp and lp.Character then
        local hrp = lp.Character:FindFirstChild("HumanoidRootPart")
        if hrp then pos = string.format("%.1f,%.1f,%.1f", hrp.CFrame.Position.X, hrp.CFrame.Position.Y, hrp.CFrame.Position.Z) end
    end
    telemetry.last_pos = pos
    if #telemetry.history >= 20 then table.remove(telemetry.history, 1) end
    table.insert(telemetry.history, pos)
    print(string.format("[hv1-telemetry #%d] %s pos=%s", telemetry.samples, tostring(tag), pos))
    return pos
end

return telemetry