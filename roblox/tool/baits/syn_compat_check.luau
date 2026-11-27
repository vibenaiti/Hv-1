local B = hv1.bridge
B.install_factory()
print('SYN fns=' .. tostring(type(syn) == 'table' and type(syn.protect_gui) == 'function' and type(syn.addgui) == 'function' and type(syn.connect) == 'function' and type(syn.protect_index) == 'function'))
local g = Instance.new('ScreenGui')
g.Name = 'CompatHUD'
syn.protect_gui(g)
print('SYN destroy=' .. tostring(g:Destroy()) .. ' vivo=' .. tostring(g.Name == 'CompatHUD'))
local cf = CFrame.new(0, 100, 0) * CFrame.Angles(0, math.rad(90), 0)
local cf12 = CFrame.new(1, 2, 3, 0, 0, 1, 0, 1, 0, -1, 0, 0)
print('ROT ok=' .. tostring((math.abs(cf.RightVector.Z + 1) < 1e-6) and (math.abs(cf.UpVector.Y - 1) < 1e-6)) .. ' forma12=' .. tostring(math.abs(cf12.RightVector.Z + 1) < 1e-6))
print('ROT roundtrip right.z=' .. string.format('%.6f', cf.RightVector.Z) .. ' pos=(' .. string.format('%.3f,%.3f,%.3f', cf.Position.X, cf.Position.Y, cf.Position.Z) .. ')')
print('ROT mulvec=(%.3f,%.3f,%.3f)', (cf * Vector3.new(0, 0, -1)).X, (cf * Vector3.new(0, 0, -1)).Y, (cf * Vector3.new(0, 0, -1)).Z)
