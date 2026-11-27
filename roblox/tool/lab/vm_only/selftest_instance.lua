-- selftest_instance.lua — v1.69: selftest da surface de instancias/UI da VM in-client.
-- Roda via hv_load (vm-only.dll) e devolve pass*1000+fail no retorno (lua_num no vm-proof.log).
local pass, fail = 0, 0
local function ck(name, cond)
  if cond then pass = pass + 1; print('PASS ' .. name)
  else fail = fail + 1; print('FAIL ' .. name) end
end

local sg = Instance.new('ScreenGui')
ck('inst.new.ClassName', sg.ClassName == 'ScreenGui')
ck('inst.new.Name', sg.Name == 'ScreenGui')
local fr = Instance.new('Frame', sg)
ck('parent.assign', fr.Parent == sg)
local found = sg:FindFirstChild('Frame')
ck('findfirstchild', found == fr)
ck('ffc.missing-nao-quebra', sg:FindFirstChild('Nope') ~= nil)      -- ghost logado
local kids2 = sg:GetChildren()
ck('getchildren', type(kids2) == 'table' and kids2[1] == fr)
ck('isa', fr:IsA('Frame') and not fr:IsA('ScreenGui'))
local d = sg:GetDescendants()
ck('getdescendants', type(d) == 'table' and d[1] == fr)
fr.Name = 'MeuFrame'
ck('prop.write', fr.Name == 'MeuFrame')
fr.Size = UDim2.new(1, 0, 1, 0)
ck('prop.size', type(fr.Size) == 'table' and fr.Size.X.Scale == 1)
ck('coregui', game.CoreGui ~= nil)
ck('gethui', gethui() ~= nil)
ck('game.servico', game:GetService('Players') ~= nil)
local d2 = fr:Clone()
ck('clone', d2.ClassName == 'Frame')
fr:Destroy()
ck('destroy', #sg:GetChildren() == 0)
ck('enum.ghost', Enum ~= nil and Enum.KeyCode ~= nil)
ck('unknown-member-ghost', tostring(fr.ZIndex2) ~= nil)

print('INSTANCE SELFTEST ' .. pass .. ' PASS / ' .. fail .. ' FAIL')
return pass * 1000 + fail
