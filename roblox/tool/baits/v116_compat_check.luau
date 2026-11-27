-- v116_compat_check.luau — checagens do v1.16 no gate de compatibilidade.
-- (1) syn.connect REAL: o proxy de sinal de Players.PlayerAdded registra no dispatcher da Ponte com a VA
--     como chave (medido contra o alvo acoplado no /c/hv/sig_live.sh; aqui mede-se a API).
-- (2) hv1.save_settings/load_settings: round trip no sandbox, deep merge e payload plano.
-- (3) Algebra de CFrame: lookAt / ToWorldSpace / ToObjectSpace / inverse (aimbot e camera lock).
local B = hv1.bridge
B.install_factory()

-- (1) proxy de sinal + dispatcher
local P = B.get_service("Players")
local sig = P and P.PlayerAdded
print("V16 sig_proxy=" .. tostring(sig ~= nil) .. " tipo=" .. tostring(sig and sig.__type) .. " va=" .. tostring(sig and sig.__va))
local hits = 0
if sig and sig.Connect then
    local h = sig:Connect(function(p) hits = hits + 1 end)
    print("V16 sig_handle=" .. tostring(h ~= nil) .. " disconnect=" .. tostring(h and type(h.Disconnect)))
end
local n = B.sig_connect("PlayerRemoving", 0x1234, function() end)
print("V16 sig_connect_direto=" .. tostring(n ~= nil))
local st = B.stats()
print("V16 sig_connects=" .. tostring(st.sig_connects))

-- (2) settings
getgenv().config = { speed = 1.5, esp = true, nested = { a = 1 } }
local bytes = hv1.save_settings()
print("V16 saved_bytes=" .. tostring(bytes))
getgenv().config = nil
local cfg = hv1.load_settings()
print(string.format("V16 roundtrip speed=%.2f esp=%s nested.a=%s", cfg.speed, tostring(cfg.esp), tostring(cfg.nested and cfg.nested.a)))
local c = { speed = 9, novo = 1 }
getgenv().config = c
hv1.load_settings()
print("V16 merge novo=" .. tostring(c.novo) .. " speed=" .. tostring(c.speed))
local okf = pcall(hv1.json.encode, { f = function() end })
local okm = pcall(hv1.json.encode, { m = setmetatable({}, { __index = function() return 1 end }) })
print("V16 recusa_funcao=" .. tostring(not okf) .. " recusa_metatable=" .. tostring(not okm))
local dec = hv1.json.decode('{"a":1,"b":[1,2]}')
print("V16 decode_plano=" .. tostring(dec.a == 1 and dec.b[2] == 2 and getmetatable(dec) == nil))

-- (3) algebra de CFrame
local pos = Vector3.new(0, 10, 0)
local alvo = Vector3.new(10, 10, 0)
local cf = CFrame.lookAt(pos, alvo)
local lv = cf.LookVector
print(string.format("V16 lookAt look=(%.6f,%.6f,%.6f)", lv.X, lv.Y, lv.Z))
local w = cf:ToWorldSpace(Vector3.new(0, 0, -1))
local o = cf:ToObjectSpace(w)
print(string.format("V16 tospace world=(%.3f,%.3f,%.3f) objeto=(%.6f,%.6f,%.6f)", w.X, w.Y, w.Z, o.X, o.Y, o.Z))
local inv = cf:Inverse()
local id = inv * cf
print(string.format("V16 inverse_identidade p=(%.6f,%.6f,%.6f)", id.Position.X, id.Position.Y, id.Position.Z))
