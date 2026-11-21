-- p_v157_run_owner.lua — roda o bundle do dono NA VM DO NOSSO HOST anexado ao CLIENTE REAL (pid 20060),
-- com o factory host-side ligado. Mede: (1) o que existe de FS/loadstring, (2) o factory, (3) onde o bundle para.
local out = {}
local function say(s) out[#out + 1] = s end

say('readfile=' .. type(readfile) .. ' writefile=' .. type(writefile) .. ' loadstring=' .. type(loadstring))
say('hv1.fs=' .. tostring(hv1 and hv1.fs and type(hv1.fs.read)) .. ' bridge=' .. tostring(hv1 and hv1.bridge and 'sim'))

local PATH = 'C:/Users/Administrator/AppData/Local/Wave/Projects/123/src/_main.bundle.lua'
local src
if type(readfile) == 'function' then
	for _, cand in ipairs({ PATH, 'owner_main.lua', '/owner_main.lua' }) do
		local ok, r = pcall(readfile, cand)
		say('readfile[' .. cand .. '] ok=' .. tostring(ok) .. ' len=' .. tostring(type(r) == 'string' and #r or r))
		if ok and type(r) == 'string' and #r > 0 then src = r break end
	end
end
say('src_len=' .. tostring(src and #src))

if hv1 and hv1.bridge and type(hv1.bridge.install_factory) == 'function' then
	local ok, err = pcall(hv1.bridge.install_factory)
	say('factory=' .. tostring(ok) .. ' err=' .. tostring(err))
end

if not src then
	say('SEM_FONTE: sem readfile no host')
	print(table.concat(out, ' | '))
	return
end

local f, e = loadstring(src, '@owner_main')
say('compiled=' .. tostring(f ~= nil) .. ' err=' .. tostring(e))
if not f then
	print(table.concat(out, ' | '))
	return
end

local t0 = os.clock()
local ok, ret = pcall(f)
local dt = math.floor((os.clock() - t0) * 1000)
say('run=' .. tostring(ok) .. ' ret=' .. type(ret) .. ' ms=' .. dt)
if not ok then say('ERRO=' .. tostring(ret):sub(1, 300)) end

if hv1 and hv1.bridge and type(hv1.bridge.stats) == 'function' then
	local ok2, st = pcall(hv1.bridge.stats)
	say('stats=' .. tostring(ok2) .. ' ' .. tostring(st):sub(1, 200))
end
print(table.concat(out, ' | '))