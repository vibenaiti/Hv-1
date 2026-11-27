-- t_C_loader.lua : usa dofile/loadfile com arquivo-fonte (defeito D1 medido)
-- Espera-se: falha de loadfile com "bytecode version mismatch" -> classe C nomeada.
local f, e = loadfile("compat/hello.lua")
print("[t_C_loader] loadfile=" .. tostring(f) .. " err=" .. tostring(e))
