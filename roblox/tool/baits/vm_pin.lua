-- vm_pin.lua — bait do modo --pin (Page-Pinning).
--
-- O objetivo NAO e' "rodar opcodes em sequencia" (Luau nao expoe o bytecode em execucao a partir de
-- um chunk). O objetivo e' forcar o VM a RESOLVER e CACHEADO ponteiros de funcao:
--   * cada acesso a um global/livraria resolve a chave na tabela global e le o TValue da funcao C;
--   * cada chamada a essa funcao passa pelo caminho de chamada de C function (PREPARE/CALL + o
--     callinfo correspondente);
--   * variar a ORDEM das buscas (string.*, table.*, math.*, bit32.*, coroutine.*, os.*) toca handlers
--     de GETGLOBAL/GETIMPORT/SELF e os wrappers de cada biblioteca;
--   * construir closures novas a cada rodada (sem cache de closure) exercita a criacao de Proto/
--     UpVal e o caminho de entrada de funcao Lua;
--   * pcall com erro capturado exercita o caminho de throw/longjmp (sem matar o chunk).
--
-- O que este arquivo NAO faz: escrever em memoria, alterar protecao de pagina ou tocar o protetor.
-- Ele so' executa Luau. A estabilidade das paginas e' MEDIDA fora (censo por pagina com hash antes/
-- depois, em luau_bait.cpp): se o hash da pagina mudar, o modo PIN reporta "mudou", nao "pineou".

local acc = 0
local names = { "byte", "sub", "rep", "format", "find", "gsub", "lower", "upper", "len", "reverse" }
local tnames = { "concat", "insert", "remove", "unpack", "pack", "sort", "clone", "create", "find", "clear" }
local mnames = { "floor", "ceil", "abs", "max", "min", "sqrt", "fmod", "log", "exp", "pow" }

local function touch_str(i)
    local fn = string[names[(i % #names) + 1]]
    if type(fn) == "function" then
        acc = acc + #tostring(pcall(fn, "abcdef", i % 4 + 1))
    end
end
local function touch_tbl(i)
    local fn = table[tnames[(i % #tnames) + 1]]
    if type(fn) == "function" then
        local t = { i, i + 1, i + 2 }
        if tnames[(i % #tnames) + 1] == "concat" then acc = acc + #fn(t)
        elseif tnames[(i % #tnames) + 1] == "insert" then fn(t, i); acc = acc + #t
        elseif tnames[(i % #tnames) + 1] == "remove" then fn(t); acc = acc + #t
        elseif tnames[(i % #tnames) + 1] == "sort" then fn(t); acc = acc + t[1]
        else acc = acc + 1 end
    end
end
local function touch_math(i)
    local fn = math[mnames[(i % #mnames) + 1]]
    if type(fn) == "function" then acc = acc + math.floor(fn(i % 7 + 1, 2) or 0) end
end

-- 1. rodadas alternadas: a ORDEM trocada muda a sequencia de handlers que o interpretador executa
for i = 1, 96 do
    if i % 3 == 0 then touch_str(i) elseif i % 3 == 1 then touch_tbl(i) else touch_math(i) end
end
-- 2. ordem inversa (mesmas funcoes, outro caminho de resolucao de chave por rodada)
for i = 96, 1, -1 do touch_str(i) end
-- 3. closures novas por rodada: criacao de Proto/UpVal + entrada de funcao Lua
for i = 1, 48 do
    local f = function(x) return x + i end
    acc = acc + f(i)
end
-- 4. metametodos: __index/__call/__add (dispatch fora do caminho direto)
local mt = { __index = function(_, k) return #tostring(k) end,
             __call = function(self, x) return self.v + (x or 0) end,
             __add = function(a, b) return a.v + b.v end }
local o = setmetatable({ v = 2 }, mt)
acc = acc + o["abcdefgh"] + o(3) + (o + o)
-- 5. pcall com erro capturado: caminho de throw/longjmp (o mesmo que o VM usa para erros de runtime)
local ok, err = pcall(function() error("pin-bait") end)
acc = acc + (ok and 0 or #tostring(err))
-- 6. coroutine: troca de thread + retomada
local co = coroutine.create(function(a) local b = coroutine.yield(a + 1) return b end)
local _, y = coroutine.resume(co, acc)
coroutine.resume(co, 7)
acc = acc + (y or 0)
-- 7. camada de API: typeof/next/pairs/getmetatable
acc = acc + #typeof(o) + (getmetatable(o) and 1 or 0)
for _, v in pairs({ 1, 2, 3 }) do acc = acc + v end

return acc