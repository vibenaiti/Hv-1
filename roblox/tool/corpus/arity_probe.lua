-- varredura de argumentos: chama cada funcao global sem argumentos e lista quem reclama
-- de "missing argument" — serve para achar assinaturas exigentes que quebram scripts.
local hits = {}
local g = (getgenv and getgenv()) or _G

local function probe(path, f)
    if type(f) ~= "function" then return end
    local ok, e = pcall(f)
    if not ok and tostring(e):find("missing argument") then
        hits[#hits + 1] = path .. " -> " .. tostring(e)
    end
end

for k, v in pairs(g) do
    if type(v) == "function" then
        probe(tostring(k), v)
    elseif type(v) == "table" and k ~= "debug" and k ~= "io" and k ~= "os" then
        for k2, v2 in pairs(v) do
            if type(v2) == "function" then probe(tostring(k) .. "." .. tostring(k2), v2) end
        end
    end
end

print("CANDIDATOS", #hits)
for _, h in ipairs(hits) do print(h) end
