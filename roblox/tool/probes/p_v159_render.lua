-- p_v159_render.lua — D1 da v1.59: renderer host-side medido no CLIENTE REAL (pid 20060).
-- Modo: arg NOSTART=1 roda o CONTROLE (factory desligado, sem bundle) -> o renderer tem de desenhar 0.
local CONTROL = os.getenv and os.getenv('HV_CONTROL') == '1'
local out = {}
local function say(s) out[#out + 1] = s end

if not CONTROL then
	hv1.bridge.install_factory()
	local main_src = readfile('owner_main.lua')
	local sib_src = readfile('owner_script.lua')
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
		if not src then if old_require then return old_require(m) end error('SEM_FONTE') end
		if cache[key] == nil then
			local f, e = loadstring(src, '@host_module')
			if not f then error('COMPILE: ' .. tostring(e)) end
			cache[key] = f() or false
		end
		return cache[key]
	end
	script = self_script
	local f = loadstring(main_src, '@owner_main')
	local ok, ret = pcall(f)
	say('PAR run=' .. tostring(ok) .. ' ret=' .. type(ret) .. (ok and '' or (' err=' .. tostring(ret):sub(1, 160))))
end

local sl = hv1.bridge.slots and hv1.bridge.slots() or {}
local byc = {}
for _, r in ipairs(sl) do byc[r.class] = (byc[r.class] or 0) + 1 end
local cl = {}
for k, v in pairs(byc) do cl[#cl + 1] = tostring(k) .. '=' .. tostring(v) end
table.sort(cl)
say('SLOTS ' .. #sl .. ' [' .. table.concat(cl, ',') .. ']')

local st = hv1.bridge.slots_render(1280, 720)
say(string.format('RENDER nodes=%d classes=%d skipped=%d us=%.1f alvo=%dx%d',
	tostring(st.nodes), tostring(st.classes), tostring(st.skipped), st.us, st.w, st.h))

local t = {}
for i = 1, 100 do
	local s2 = hv1.bridge.slots_render(1280, 720)
	t[#t + 1] = s2.us
end
table.sort(t)
say(string.format('RENDER100 p50=%.1f p95=%.1f min=%.1f max=%.1f us', t[50], t[95], t[1], t[100]))
say('pid=' .. tostring(hv1.pid) .. ' target=' .. tostring(hv1.target_pid) .. ' control=' .. tostring(CONTROL))
print(table.concat(out, '\n'))