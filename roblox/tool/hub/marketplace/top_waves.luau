-- top_waves.luau — modulo publicado no Wave Hub (marketplace do hv-1 v1.1).
-- Consumido por: require("hv1://marketplace/top_waves")
-- Contrato do hub: um chunk que devolve UMA tabela (o valor do modulo). O require cacheia esse valor.
local M = {}

M.name = "top_waves"
M.version = "1.1.0"
M.publisher = "hv1-marketplace"

-- "waves" publicadas: cada uma e' um preset de wave (nome + parametros que o Core Runtime le).
M.waves = {
    { id = "espectro",  titulo = "Espectro",  cor = { 120, 255, 160 }, raio = 12, ttl = 5 },
    { id = "pulso",     titulo = "Pulso",     cor = { 255, 190, 80  }, raio = 6,  ttl = 3 },
    { id = "geometria", titulo = "Geometria", cor = { 160, 160, 255 }, raio = 20, ttl = 8 },
}

-- run(n) e' o que o Ace executa: devolve um resumo TEXTUAL (nao desenha nada, nao toca no jogo).
-- A wave real (desenho/teleporte) mora no Core Runtime; aqui o hub publica o PRESET.
function M.run(n)
    n = n or 1
    local w = M.waves[n] or M.waves[1]
    local rgb = string.format("%d,%d,%d", w.cor[1], w.cor[2], w.cor[3])
    return string.format("WAVE id=%s titulo=%s raio=%d ttl=%d cor=%s", w.id, w.titulo, w.raio, w.ttl, rgb)
end

function M.count()
    return #M.waves
end

return M