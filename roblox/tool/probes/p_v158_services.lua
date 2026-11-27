-- p_v158_services.lua — mede quais servicos o host resolve (proxy) e como chegar no PlayerGui do cliente real.
local out = {}
local function t(label, v) out[#out + 1] = label .. '=' .. type(v) .. (type(v) == 'userdata' and ('(' .. tostring(v.ClassName) .. ')') or (type(v) == 'number' and ('(' .. tostring(v) .. ')') or '')) end

local names = { 'Players', 'Workspace', 'LogService', 'TweenService', 'RunService', 'UserInputService',
	'Lighting', 'CollectionService', 'CoreGui', 'StarterGui', 'ReplicatedStorage', 'HttpService',
	'TestService', 'GuiService', 'ContextActionService', 'MarketplaceService', 'VirtualUser' }
for _, n in ipairs(names) do
	local ok, v = pcall(function() return game:GetService(n) end)
	if ok then t('svc.' .. n, v) else out[#out + 1] = 'svc.' .. n .. '=ERRO:' .. tostring(v):sub(1, 60) end
end

t('hv1.bridge.playergui()', hv1.bridge.playergui and hv1.bridge.playergui() or 'n/d')

-- caminho alternativo: LocalPlayer:FindFirstChild("PlayerGui") via Players
local okP, pl = pcall(function() return game:GetService('Players').LocalPlayer end)
out[#out + 1] = 'LocalPlayer ok=' .. tostring(okP) .. ' tipo=' .. type(pl) .. (type(pl) == 'userdata' and ('(' .. tostring(pl.Name) .. ')') or '')
if okP and type(pl) == 'userdata' then
	local okG, g = pcall(function() return pl:FindFirstChild('PlayerGui') end)
	out[#out + 1] = 'PlayerGui via LocalPlayer ok=' .. tostring(okG) .. ' tipo=' .. type(g) .. (type(g) == 'userdata' and ('(' .. tostring(g.ClassName) .. ')') or '')
	if okG and type(g) == 'userdata' then
		local okC, ch = pcall(function() return g:GetChildren() end)
		out[#out + 1] = 'PlayerGui children ok=' .. tostring(okC) .. ' n=' .. tostring(okC and #ch or ch)
	end
end

-- instance ja criada (host) -> Instance.new devolve proxy?
hv1.bridge.install_factory()
local f = Instance.new('Folder')
t('Instance.new(Folder)', f)
local m = Instance.new('ModuleScript')
local ls = Instance.new('LocalScript')
t('Instance.new(ModuleScript).Source', (function() local ok, v = pcall(function() return m.Source end) return ok and type(v) or 'erro' end)())
out[#out + 1] = 'ModuleScript.Source=' .. tostring((function() local ok, v = pcall(function() return m.Source end) return ok and ('len=' .. tostring(#tostring(v))) or ('ERRO:' .. tostring(v):sub(1, 40)) end)())

print(table.concat(out, '\n'))