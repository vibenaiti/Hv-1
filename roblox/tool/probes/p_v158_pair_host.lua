-- p_v158_pair_host.lua — roda o PAR do projeto do dono (main + script.luau irmao) NA VM DO NOSSO HOST
-- anexado ao CLIENTE REAL (pid 20060), com o factory host-side ligado.
--
-- O que este probe acrescenta a v1.57: o bundle termina pedindo
--     local cs = script ; local tm = cs.Parent:WaitForChild("script", 5) ; require(tm) ; c.Initialize(win)
-- No host nao existia nem `script` nem `require`. Aqui eles sao fornecidos:
--   * `script`       = Instance.new("LocalScript") dentro de um Folder no heap do host
--   * `script` irmao = Instance.new("ModuleScript") com o FONTE do bundle do script.luau
--   * `require`      = loadstring do fonte registrado + cache (o ModuleScript do host nao guarda Source)
-- Mede: instancias por classe criadas pela Ponte, se o Initialize rodou, e o estado final.
local out = {}
local function say(s) out[#out + 1] = s end

local FS = 'owner_main.lua'
local SIB = 'owner_script.lua'
local main_src = readfile(FS)
local sib_src = readfile(SIB)
say('fontes main=' .. tostring(main_src and #main_src) .. ' sib=' .. tostring(sib_src and #sib_src))
if not main_src or not sib_src then
	print(table.concat(out, ' | '))
	return
end

hv1.bridge.install_factory()

-- alvo: o script precisa de `script` e do irmao `script` no mesmo Parent
local holder = Instance.new('Folder')
holder.Name = 'HVScripts'

local self_script = Instance.new('LocalScript')
self_script.Name = 'HVClient'
self_script.Parent = holder

local sib = Instance.new('ModuleScript')
sib.Name = 'script'
sib.Parent = holder
say('holder=' .. tostring(holder) .. ' waitforchild=' .. type(holder.WaitForChild) .. ' findfirst=' .. type(holder.FindFirstChild))

-- require host-side: fonte em tabela (o objeto do host nao guarda Source)
local SRC = {}
SRC[tostring(sib)] = sib_src
local cache = {}
local init_calls = 0
local old_require = require
require = function(m)
	local key = tostring(m)
	local src = SRC[key]
	if not src then
		if old_require then return old_require(m) end
		error('HOST_REQUIRE_SEM_FONTE: ' .. key)
	end
	if cache[key] == nil then
		local f, e = loadstring(src, '@host_module')
		if not f then error('HOST_REQUIRE_COMPILE: ' .. tostring(e)) end
		cache[key] = f() or false
	end
	return cache[key]
end
script = self_script

local t0 = os.clock()
local f, e = loadstring(main_src, '@owner_main')
say('compiled=' .. tostring(f ~= nil) .. ' err=' .. tostring(e))
if not f then
	print(table.concat(out, ' | '))
	return
end
local ok, ret = pcall(f)
local dt = math.floor((os.clock() - t0) * 1000)
say('run=' .. tostring(ok) .. ' ret=' .. type(ret) .. ' ms=' .. dt)
if not ok then say('ERRO=' .. tostring(ret):sub(1, 260)) end

-- inventario do que a Ponte criou (heap do host)
local classes, total = {}, 0
if type(hv1.bridge.stats) == 'function' then
	local st = hv1.bridge.stats()
	if type(st) == 'table' then
		for k, v in pairs(st) do say('stat.' .. tostring(k) .. '=' .. tostring(v)) end
	end
end
local root = holder
local pg = hv1.bridge.playergui and hv1.bridge.playergui() or nil
say('playergui=' .. tostring(pg) .. ' tipo=' .. type(pg))
if type(pg) ~= 'userdata' then pg = nil end
local function walk(o, d)
	for _, c in ipairs(o:GetChildren()) do
		total = total + 1
		classes[c.ClassName] = (classes[c.ClassName] or 0) + 1
		if d < 6 then walk(c, d + 1) end
	end
end
walk(holder, 0)
if pg then walk(pg, 0) end
local cl = {}
for k, v in pairs(classes) do cl[#cl + 1] = k .. '=' .. v end
table.sort(cl)
say('nos_no_holder=' .. total .. ' classes=[' .. table.concat(cl, ',') .. ']')
say('events=' .. (type(hv1.bridge.events_stats) == 'function' and (function()
	local s = hv1.bridge.events_stats()
	return string.format('conexoes=%s disparos=%s ativos=%s erros=%s', tostring(s.conexoes), tostring(s.disparos), tostring(s.handlers_ativos), tostring(s.erros_no_handler))
end)() or 'n/d'))
print(table.concat(out, ' | '))