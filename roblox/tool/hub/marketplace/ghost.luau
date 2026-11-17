-- ghost.luau — modulo publicado no Wave Hub: o "Server-Side Mirror" do v1.1.
--
-- O QUE ESTE MODULO NAO FAZ (medido, ver roblox/docs/WAVE-IDE-v1.1.md §2): nao roda no servidor.
-- Um executor de cliente nao tem canal de execucao no servidor: `ReplicatedFirst` replica
-- servidor -> cliente, e escrita feita no cliente NAO sobe. Implementar "hook no ReplicatedFirst
-- que injeta no servidor" seria implementar algo que nao existe no modelo de replicacao.
--
-- O QUE ESTE MODULO FAZ: le o estado REPLICADO do cliente — que ja' contem todos os jogadores e
-- seus personagens — e devolve a posicao de cada um, com a origem marcada (source=replicated-client).
-- A diferenca para o localplayer e' o que o criterio pede ("posicao de todos, nao so' do local");
-- a diferenca para o servidor e' a latencia de replicacao (posicoes sao interpoladas no cliente),
-- e isso vai declarado no resultado (authoritative=false).
local M = {}
M.name = "ghost"
M.version = "1.1.0"
M.source = "replicated-client"
M.authoritative = false

-- GetService e' resolvido A CADA chamada: no menu/loading o cliente existe sem DataModel e
-- `game:GetService("Players")` devolve nil. Carregar este modulo assim nao pode estourar — quem
-- responde o estado e' snapshot(), com motivo nomeado.
local function players_service()
    local ok, svc = pcall(function() return game:GetService("Players") end)
    if not ok or not svc then return nil, "GHOST_NO_DATAMODEL (cliente sem DataModel: menu/loading?)" end
    return svc, nil
end

local function vec3(p)
    if not p then return nil end
    return { x = p.X, y = p.Y, z = p.Z }
end

function M.snapshot()
    local out = { source = M.source, authoritative = false, players = {} }
    local Players, why = players_service()
    if not Players then
        out.count, out.with_position, out.without_position = 0, 0, 0
        out.blocked = why
        return out
    end
    local me = nil
    pcall(function() me = Players.LocalPlayer end)
    local with_pos, without_pos = 0, 0
    local ok_list, list = pcall(function() return Players:GetPlayers() end)
    if not ok_list or type(list) ~= "table" then
        out.count, out.with_position, out.without_position = 0, 0, 0
        out.blocked = "GHOST_NO_PLAYERS (GetPlayers indisponivel)"
        return out
    end
    for _, p in ipairs(list) do
        local ch = p.Character
        local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
        local pos = hrp and hrp.Position
        local rec = {
            name = p.Name,
            userid = p.UserId,
            is_local = (me ~= nil and p == me) or false,
            pos = vec3(pos),
        }
        if pos then with_pos = with_pos + 1 else without_pos = without_pos + 1 end
        out.players[#out.players + 1] = rec
    end
    out.count = #out.players
    out.with_position = with_pos
    out.without_position = without_pos
    return out
end

-- log(): imprime uma linha GHOST_PLAYER por jogador (formato estavel para a verificacao)
function M.log()
    local s = M.snapshot()
    if s.blocked then
        print(string.format("GHOST_BLOCKED %s source=%s", s.blocked, s.source))
        return s
    end
    print(string.format("GHOST_CTX source=%s authoritative=%s players=%d with_pos=%d",
        s.source, tostring(s.authoritative), s.count, s.with_position))
    for _, r in ipairs(s.players) do
        local pos = "sem-personagem"
        if r.pos then
            pos = string.format("%.1f,%.1f,%.1f", r.pos.x, r.pos.y, r.pos.z)
        end
        print(string.format("GHOST_PLAYER name=%s uid=%d local=%s pos=%s",
            r.name, r.userid, tostring(r.is_local), pos))
    end
    return s
end

return M