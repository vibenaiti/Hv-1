-- p_v158_d0d1.lua — D0 (par completo no cliente REAL) + D1 (as 12 classes com leitura/escrita/readback).
-- Roda na VM do NOSSO host anexado ao RobloxPlayerBeta.exe (pid 20060).
local out = {}
local function say(s) out[#out + 1] = s end

hv1.bridge.install_factory()

-- ---------- D1: classes + propriedades com readback ----------
local CLASSES = { 'ScreenGui', 'Frame', 'TextLabel', 'TextButton', 'ScrollingFrame',
                  'UICorner', 'UIStroke', 'UIListLayout', 'UIPadding', 'UIGridLayout' }
local holder = Instance.new('Folder')
holder.Name = 'D1Holder'

local rows = {}
for _, cls in ipairs(CLASSES) do
	local ok, obj = pcall(function() return Instance.new(cls) end)
	if not ok or type(obj) ~= 'userdata' then
		rows[#rows + 1] = string.format('%-15s CREATE=FALHOU %s', cls, tostring(obj):sub(1, 60))
	else
		obj.Name = 'N_' .. cls
		obj.Parent = holder
		local r = { cls = cls, name = (obj.Name == 'N_' .. cls), parent = (obj.Parent ~= nil) }
		-- Size (UDim2 como o script usa)
		local okS = pcall(function() obj.Size = UDim2.new(0, 120, 0, 36) end)
		if okS then
			local okG, v = pcall(function() return obj.Size end)
			r.size = okG and type(v) == 'userdata' and 'roundtrip' or ('leitura=' .. type(v))
		else r.size = 'escrita=FALHOU' end
		-- Text
		if cls == 'TextLabel' or cls == 'TextButton' then
			pcall(function() obj.Text = 'HV_PROBE' end)
			local okT, tv = pcall(function() return obj.Text end)
			r.text = okT and (tv == 'HV_PROBE') and 'roundtrip' or ('leitura=' .. tostring(tv))
		else r.text = '-' end
		-- Visible
		pcall(function() obj.Visible = false end)
		local okV, vv = pcall(function() return obj.Visible end)
		r.vis = okV and (vv == false) and 'roundtrip' or ('leitura=' .. tostring(vv))
		rows[#rows + 1] = string.format('%-15s create=ok name=%s parent=%s size=%s text=%s visible=%s',
			cls, tostring(r.name), tostring(r.parent), r.size, tostring(r.text), r.vis)
	end
end
for _, line in ipairs(rows) do say(line) end

-- ---------- D0: o PAR do projeto do dono ----------
local main_src = readfile('owner_main.lua')
local sib_src  = readfile('owner_script.lua')
say('fontes main=' .. tostring(main_src and #main_src) .. ' sib=' .. tostring(sib_src and #sib_src))

local scripts = Instance.new('Folder')
scripts.Name = 'HVScripts'
local self_script = Instance.new('LocalScript')
self_script.Name = 'HVClient'
self_script.Parent = scripts
local sib = Instance.new('ModuleScript')
sib.Name = 'script'
sib.Parent = scripts

local SRC, cache = {}, {}
SRC[tostring(sib)] = sib_src
local old_require = require
require = function(m)
	local key = tostring(m)
	local src = SRC[key]
	if not src then if old_require then return old_require(m) end error('HOST_REQUIRE_SEM_FONTE') end
	if cache[key] == nil then
		local f, e = loadstring(src, '@host_module')
		if not f then error('HOST_REQUIRE_COMPILE: ' .. tostring(e)) end
		cache[key] = f() or false
	end
	return cache[key]
end
script = self_script

local t0 = os.clock()
local f = loadstring(main_src, '@owner_main')
local ok, ret = pcall(f)
local dt = math.floor((os.clock() - t0) * 1000)
say(string.format('D0 run=%s ret=%s ms=%d%s', tostring(ok), type(ret), dt,
	ok and '' or (' ERRO=' .. tostring(ret):sub(1, 240))))

-- inventario do PlayerGui REAL (proxy via LocalPlayer:FindFirstChild)
local lp = game:GetService('Players').LocalPlayer
local pg = lp and lp:FindFirstChild('PlayerGui')
say('PlayerGui proxy=' .. tostring(pg) .. ' tipo=' .. type(pg))
if type(pg) == 'userdata' then
	local classes, total = {}, 0
	local function walk(o, d)
		local okc, kids = pcall(function() return o:GetChildren() end)
		if not okc or type(kids) ~= 'table' then return end
		for _, c in ipairs(kids) do
			total = total + 1
			classes[c.ClassName] = (classes[c.ClassName] or 0) + 1
			if d < 6 then walk(c, d + 1) end
		end
	end
	walk(pg, 0)
	local cl = {}
	for k, v in pairs(classes) do cl[#cl + 1] = k .. '=' .. tostring(v) end
	table.sort(cl)
	say('PlayerGui nos=' .. total .. ' classes=[' .. table.concat(cl, ',') .. ']')
end

-- inventario AUTORITATIVO: slots do heap do host, por classe
if type(hv1.bridge.slots) == 'function' then
	local sl = hv1.bridge.slots()
	local byc, tot = {}, 0
	for _, r in ipairs(sl) do
		tot = tot + 1
		byc[r.class] = (byc[r.class] or 0) + 1
	end
	local cl = {}
	for k, v in pairs(byc) do cl[#cl + 1] = tostring(k) .. '=' .. tostring(v) end
	table.sort(cl)
	say('HOST slots=' .. tot .. ' classes=[' .. table.concat(cl, ',') .. ']')
end
if type(hv1.bridge.stats) == 'function' then
	local st = hv1.bridge.stats()
	if type(st) == 'table' then
		say(string.format('bridge slots=%s created=%s cframe_writes=%s handlers=%s readback_fail=%s',
			tostring(st.slots_used), tostring(st.created), tostring(st.cframe_writes),
			tostring(st.handlers), tostring(st.readback_fail)))
	end
end
if type(hv1.bridge.events_stats) == 'function' then
	local s = hv1.bridge.events_stats()
	say(string.format('events conexoes=%s ativos=%s disparos=%s erros=%s',
		tostring(s.conexoes), tostring(s.handlers_ativos), tostring(s.disparos), tostring(s.erros_no_handler)))
end
say('hv1.pid=' .. tostring(hv1.pid) .. ' target_pid=' .. tostring(hv1.target_pid))
print(table.concat(out, '\n'))