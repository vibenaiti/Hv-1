-- selftest.luau — suite offline do HV-2. Roda com canal nulo (sem Roblox, sem HV).
-- Cobre tudo que nao depende do processo alvo. Publica __SELFTEST para o host.
local T0 = os.clock()
local pass, fail = 0, 0
local failures = {}

local function ok(cond, name)
    if cond then pass += 1
    else
        fail += 1
        failures[#failures + 1] = name
        print("FAIL: " .. name)
    end
end

local function eq(a, b, name)
    ok(a == b, name .. " (esperado=" .. tostring(b) .. " obtido=" .. tostring(a) .. ")")
end

-- ---------- filesystem ----------
writefile("selftest/a.txt", "linha1\n")
eq(readfile("selftest/a.txt"), "linha1\n", "readfile devolve conteudo exato")
appendfile("selftest/a.txt", "linha2\n")
eq(readfile("selftest/a.txt"), "linha1\nlinha2\n", "appendfile concatena")
ok(isfile("selftest/a.txt"), "isfile true para arquivo existente")
ok(not isfile("selftest/naoexiste.txt"), "isfile false para inexistente")
makefolder("selftest")
ok(listfiles("selftest") ~= nil, "listfiles devolve tabela")
local antes = #listfiles("selftest")
writefile("selftest/b.txt", "x")
eq(#listfiles("selftest"), antes + 1, "listfiles conta arquivo novo")
ok(delfile("selftest/b.txt"), "delfile remove")
ok(not isfile("selftest/b.txt"), "delfile efeito verificado")
-- politica de sandbox: '..' deve ser recusado
ok(not pcall(function() writefile("../escape.txt", "x") end), "writefile recusa '..'")
local abs, absmsg = readfile("C:/Windows/win.ini")
ok(abs == nil, "readfile recusa caminho absoluto")
ok(absmsg ~= nil, "readfile explica recusa de caminho absoluto")

-- ---------- crypt ----------
eq(crypt.base64encode("Man"), "TWFu", "base64 RFC4648 'Man'")
eq(crypt.base64encode("Ma"), "TWE=", "base64 padding com 2 chars")
eq(crypt.base64encode("M"), "TQ==", "base64 padding com 1 char")
eq(crypt.base64decode("TWFu"), "Man", "base64 decode roundtrip")
eq(crypt.base64decode(crypt.base64encode("bin\0ario")), "bin\0ario", "base64 binario com NUL")
eq(crypt.sha256("abc"),
   "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
   "sha256('abc') veto FIPS 180-4")
eq(crypt.md5("abc"), "900150983cd24fb0d6963f7d28e17f72", "md5('abc') veto RFC 1321")
-- Contrato UNC: generatebytes devolve os bytes em BASE64 (44 chars para 32 bytes; decodifica de volta 32)
local gb = crypt.generatebytes(32)
eq(#gb, 44, "generatebytes devolve base64 (44 chars para 32 bytes)")
eq(#crypt.base64decode(gb), 32, "generatebytes decodifica de volta em 32 bytes")
ok(crypt.generatebytes(16) ~= crypt.generatebytes(16), "generatebytes nao repete")
eq(#crypt.generatekey(), 44, "generatekey devolve chave base64 de 32 bytes")

-- ---------- environment ----------
-- getgenv e' funcao (UNC/Wave) que devolve a tabela global
eq(type(getgenv), "function", "getgenv e funcao")
eq(type(getgenv()), "table", "getgenv() devolve tabela")
getgenv().__hv2_probe = 7
eq(__hv2_probe, 7, "escrita via getgenv() reflete em _G")
__hv2_probe = nil
local name, ver = identifyexecutor()
eq(name, "HV-2", "identifyexecutor nome")
ok(ver ~= nil and #ver > 0, "identifyexecutor versao presente")
eq(typeof(print), "function", "typeof function")
eq(typeof(1), "number", "typeof number")
eq(typeof("x"), "string", "typeof string")
eq(typeof({}), "table", "typeof table")
eq(typeof(nil), "nil", "typeof nil")
ok(checkcaller(), "checkcaller true (scripts rodam na VM do executor)")
ok(string.split("a,b,c")[2] == "b", "prelude string.split")

-- ---------- task scheduler ----------
local ran = { spawn = false, defer = false, delay = false }
task.spawn(function() ran.spawn = true end)
task.defer(function() ran.defer = true end)
task.delay(0.05, function() ran.delay = true end)
local t_start = os.clock()
local steps = 0
while not (ran.spawn and ran.defer and ran.delay) and steps < 400 do
    task_step_test(0.01)
    steps += 1
end
ok(ran.spawn, "task.spawn roda")
ok(ran.defer, "task.defer roda")
ok(ran.delay, "task.delay(0.05) roda")
ok(steps < 400, "scheduler nao travou (" .. steps .. " steps, " .. string.format("%.0f", (os.clock() - t_start) * 1000) .. " ms)")

-- ---------- http ----------
local r = request({ Url = "http://127.0.0.1:9/inexistente", Method = "GET" })
ok(r ~= nil and r.Success == false, "request offline falha de forma explicita")
ok(r.Error ~= nil, "request reporta Error em falha")
ok(r.Headers ~= nil, "request devolve tabela Headers mesmo em falha")

-- ---------- misc / console ----------
ok(hv_version() == "HV-2 2.8.0", "hv_version")
rconsoleinfo("linha de teste do console")
warn("aviso de teste")
setclipboard("hv2-selftest")
eq(getclipboard(), "hv2-selftest", "clipboard roundtrip")
local st = executor_status()
ok(st ~= nil and st.filesystem ~= nil, "executor_status devolve manifesto")
eq(st.closure and st.closure.state, "absent", "manifesto declara closure como absent")
eq(st.filesystem.state, "full", "manifesto declara filesystem como full")

-- ---------- bit (compat LuaJIT) ----------
eq(bit.tobit(0xFFFFFFFF), -1, "bit.tobit de 32 bits com sinal")
eq(bit.band(0xF0, 0x3C), 0x30, "bit.band")
eq(bit.bor(0xF0, 0x0F), 0xFF, "bit.bor")
eq(bit.bxor(0xFF, 0x0F), 0xF0, "bit.bxor")
eq(bit.lshift(1, 31), -2147483648, "bit.lshift ate o bit de sinal")
eq(bit.rshift(-1, 28), 0xF, "bit.rshift logico")
eq(bit.arshift(0x80000000, 31), -1, "bit.arshift propaga sinal")
eq(bit.rol(0x12345678, 8), 0x34567812, "bit.rol")
eq(bit.ror(0x12345678, 8), 0x78123456, "bit.ror")
eq(bit.tohex(0xDEADBEEF), "DEADBEEF", "bit.tohex 8")
eq(bit.tohex(0xDEADBEEF, 4), "BEEF", "bit.tohex 4")

-- ---------- debug ----------
-- Captura mutavel de proposito: com optimizationLevel=1 o Luau dobra constantes
-- e `local c = 1; local f = function() return c end` NAO cria upvalue (nups=0).
local counter = 0
local f = function() counter = counter + 1; return counter end
local ups = debug.getupvalues(f)
ok(#ups >= 1, "debug.getupvalues devolve upvalues de captura mutavel")
ok(debug.setupvalue(f, 1, 41) ~= nil, "debug.setupvalue aceito")
eq(f(), 42, "debug.setupvalue efeito verificado")
-- constante dobrada: sem upvalue, documentado em docs/MODULES.md
local k = 5
local g = function() return k end
eq(#debug.getupvalues(g), 0, "closure de constante dobrada nao expoe upvalue")

-- ---------- execucao / loadstring ----------
local fn = loadstring("return 6 * 7")
ok(fn ~= nil, "loadstring compila")
if fn then eq(fn(), 42, "loadstring executa") end
local bad = loadstring("return )")
ok(bad == nil, "loadstring recusa sintaxe invalida")

-- ---------- superficie Wave (v2.6.0) ----------
eq(typeof(base64), "table", "base64 e' tabela")
eq(base64.encode("Man"), "TWFu", "base64.encode (RFC 4648)")
eq(base64.decode("TWFu"), "Man", "base64.decode")
eq(crypt.base64.encode("Man"), "TWFu", "crypt.base64.encode")
eq(crypt.base64.decode("TWFu"), "Man", "crypt.base64.decode")
eq(typeof(http), "table", "http e' tabela")
ok(http.Request ~= nil and http.Get ~= nil, "http.Request/http.Get existem")
local okc, v = executescript("return 3 + 4")
ok(okc == true and v == 7, "executescript devolve (true, resultado)")
local okb = executescript("return )")
eq(okb, false, "executescript sinaliza sintaxe invalida")
eq(type(isrbxactive), "function", "isrbxactive existe")
eq(type(iswindowactive), "function", "iswindowactive existe")
eq(type(mouse2press), "function", "mouse2press existe")
eq(type(mouse2release), "function", "mouse2release existe")
eq(type(rconsolecreate), "function", "rconsolecreate existe")
eq(type(rconsolename), "function", "rconsolename existe")
eq(type(rconsolesettitle), "function", "rconsolesettitle existe")
eq(type(write_clipboard), "function", "write_clipboard existe")

-- ---------- canal nulo: falha explicita, sem dado falso ----------
ok(game == nil or game.PlaceId == nil or game.PlaceId == 0,
   "canal nulo nao inventa PlaceId")
ok(worldtoscreen == nil or worldtoscreen(0, 0, 0) == nil,
   "canal nulo nao inventa worldtoscreen")

-- ---------- resultado ----------
local ms = (os.clock() - T0) * 1000
_G.__SELFTEST = { pass = pass, fail = fail, ms = ms, failures = failures }
print(string.format("selftest: %d pass, %d fail, %.1f ms", pass, fail, ms))
if fail > 0 then
    for i, f2 in ipairs(failures) do print(string.format("  [%d] %s", i, f2)) end
end