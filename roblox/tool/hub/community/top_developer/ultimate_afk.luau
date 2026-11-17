-- ultimate_afk.luau — wave publicada por um usuário da comunidade no HV-1 Community Hub.
-- URI: hv1://community/top_developer/ultimate_afk
--
-- Contrato do hub (igual ao marketplace): o chunk devolve UMA tabela (o valor do módulo). O require
-- cacheia esse valor e o sha256 publicado é conferido antes de o blob entrar no cache local.
-- GetService e' resolvido por chamada: sem DataModel (menu/loading) o modulo carrega e responde
-- com motivo nomeado em vez de estourar na primeira linha.
local function players()
    local ok, svc = pcall(function() return game:GetService("Players") end)
    if not ok or not svc then return nil, "COMMUNITY_NO_DATAMODEL" end
    return svc, nil
end

local M = {}
M.name = "ultimate_afk"
M.author = "top_developer"
M.version = "2.1.0"
M.kind = "afk"

-- preset: o que a wave pede ao Core Runtime (o composer do hv-1 aceita exatamente estes campos)
M.afk = { interval = 2, action = "jump" }
M.mirror = { players = true, hud = true }

local state = { ticks = 0, jumps = 0, last = nil }

local function local_root()
    local Players, why = players()
    if not Players then return nil, nil, why end
    local lp = Players.LocalPlayer
    local ch = lp and lp.Character
    return ch and ch:FindFirstChild("HumanoidRootPart"), ch
end

function M.tick()
    local hrp, ch, why = local_root()
    if not ch then M.blocked = why or "COMMUNITY_NO_CHARACTER"; return false end
    local hum = ch:FindFirstChildOfClass("Humanoid")
    if not hum then return false end
    local ok = pcall(function() hum.Jump = M.afk.action == "jump" end)
    state.ticks = state.ticks + 1
    if ok and M.afk.action == "jump" then state.jumps = state.jumps + 1 end
    if hrp then
        local p = hrp.Position
        state.last = string.format("%.1f,%.1f,%.1f", p.X, p.Y, p.Z)
    end
    return ok
end

-- run(n): executa n ticks e devolve o resumo (é o que o Ace chama; nao depende de Heartbeat)
function M.run(n)
    n = n or 1
    local ok = 0
    for _ = 1, n do if M.tick() then ok = ok + 1 end end
    if ok == 0 and M.blocked then
        return string.format("COMMUNITY_WAVE name=%s author=%s blocked=%s", M.name, M.author, M.blocked)
    end
    return string.format("COMMUNITY_WAVE name=%s author=%s ticks=%d ok=%d last=%s",
        M.name, M.author, state.ticks, ok, tostring(state.last or "n/d"))
end

function M.state()
    return { ticks = state.ticks, jumps = state.jumps, last = state.last }
end

return M