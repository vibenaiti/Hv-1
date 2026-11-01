-- hv-1 rbx demo script (Wave-style API)
print("[demo] hv_version:", hv_version())
print("[demo] localplayer:", getlocalplayer())

local ps = getplayers()
local n = 0
for _ in pairs(ps) do n = n + 1 end
print("[demo] players no server:", n)

local x, y, z = getposition()
print(string.format("[demo] minha pos: %.1f %.1f %.1f", x, y, z))

-- lista os 5 mais próximos
local px, py, pz = getposition()
local lista = {}
for i, name in pairs(ps) do
    if name ~= getlocalplayer() then
        local ox, oy, oz = getposition(name)
        local d = math.sqrt((ox-px)^2 + (oy-py)^2 + (oz-pz)^2)
        table.insert(lista, {name=name, dist=d, hp=gethealth(name)})
    end
end
table.sort(lista, function(a,b) return a.dist < b.dist end)
for i = 1, math.min(5, #lista) do
    print(string.format("[demo] #%d %s dist=%.0f hp=%.0f", i, lista[i].name, lista[i].dist, lista[i].hp))
end

-- speed boost + relatório
setwalkspeed(60)
print("[demo] walkspeed setada, lendo de volta:", getwalkspeed())

function ontick(dt)
    -- mantém ws travada (o host chama a cada 50ms)
    if getwalkspeed() ~= 60 then setwalkspeed(60) end
end
