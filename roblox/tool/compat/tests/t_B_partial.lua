-- t_B_partial.lua : toca capacidade PARCIAL declarada pelo produto
-- (instances/drawing/scripts) -> espera-se classe B com limitacao nomeada.
local p = game:GetService("Players")
print("[t_B] players=" .. tostring(p))          -- instances: partial (leitura por offset)
local d = Drawing.new("Text")                   -- drawing: partial (sem Image/Quad no host)
print("[t_B] drawing=" .. tostring(d))
local s = getscripts()                          -- scripts: partial
print("[t_B] scripts=" .. tostring(s))
