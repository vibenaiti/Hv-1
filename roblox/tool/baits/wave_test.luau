-- wave_test.luau — script de teste do pipeline `hv_dr --run` (exemplo de "wave").
--
-- Escrito para rodar em DUAS situacoes e dizer em qual caiu pelo proprio retorno:
--   (a) VM de CONTROLE sintetica (sem API Roblox): o `if` da API nao abre, roda o caminho puro-Lua e
--       devolve 55;
--   (b) VM COM API (DataModel real): cria uma Part, fixa e posiciona, confere `Position` e devolve
--       (10+20+30) = 60 — se o `CFrame` nao pegou, devolve outro numero e o pipeline registra o valor
--       errado em vez de "sucesso".
--
-- O retorno e' sempre NUMBER porque o pipeline publica `ret_tt`/`ret_num`: o valor e' o observavel,
-- nao a ausencia de erro.

local tem_api = (typeof(Vector3) == "table") and (typeof(CFrame) == "table") and (typeof(Instance) == "table")

if tem_api then
    local part = Instance.new("Part")
    part.Name = "hv_wave_test"
    part.Size = Vector3.new(4, 1, 2)
    part.Anchored = true
    part.CFrame = CFrame.new(10, 20, 30)
    local p = part.Position
    return math.floor(p.X + p.Y + p.Z)          -- 60 quando o setter pegou
end

-- caminho puro-Lua: prova que o blob carregou e o chunk executou de verdade
local acc = 0
for i = 1, 10 do acc = acc + i end             -- 55
return acc