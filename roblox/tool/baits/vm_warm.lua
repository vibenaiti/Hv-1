-- vm_warm.lua — "bait" de aquecimento do VM Luau.
--
-- Objetivo declarado: forçar o cliente a executar o máximo de CAMINHOS DE CÓDIGO distintos do
-- interpretador e da camada de API, de modo que as páginas de .text correspondentes sejam
-- efetivamente executadas (e, se a decifração for sob demanda, decifradas).
--
-- Por que ESTE padrão, e não "iterar opcodes": Luau não expõe o bytecode em execução, então não
-- existe laço sobre opcodes a partir de um chunk. O que existe é cobertura de caminhos:
--   * chamada de função/closure com upvalue  -> caminhos de PREPARAÇÃO e CHAMADA do interpretador
--   * aritmética de inteiro e de float        -> as duas famílias de opcodes aritméticos
--   * laço numérico com step                  -> caminhos de FORNPREP/FORNPREP/loop
--   * tabela: hash e array, insert/remove     -> caminhos de HGET/HSET e de resize da tabela
--   * string: format/sub/gsub/rep/find        -> caminhos de biblioteca de string e de interning
--   * metamétodos (__index/__add/__call)      -> caminhos de dispatch de metamétodo
--   * pcall + erro capturado                  -> caminhos de erro/longjmp do interpretador
--   * coroutine resume/yield                  -> caminhos de troca de thread
--   * typeof/getmetatable/next/pairs          -> camada de API
-- Cada caminho novo que executa toca páginas de código que ainda não tinham sido executadas.
--
-- LIMITE HONESTO (medido no P1.16/P1.17): a leitura de .text do cliente OSCILA entre execuções
-- (27.185.152 -> 26.923.008 B no MESMO processo, em três calibrações seguidas) — ou seja, páginas
-- também deixam de ser legíveis. Aquecimento não é garantia de estabilidade permanente; ele é
-- medido antes/depois (lbait_measure) e o resultado entra no laudo.
local out = 0

-- 1. closures com upvalue + chamada (PREPARE/CALL + upvalue)
local function make_add(n) return function(x) return x + n end end
local add1, add2 = make_add(1), make_add(2)
out = out + add1(out) + add2(out)

-- 2. aritmética inteira e float (duas famílias de opcode)
for i = 1, 64 do
    out = out + (i % 7) + math.floor(i / 3)
end
local f = 0.5
for i = 1, 32 do f = f * 1.01 + 0.5 end
out = out + math.floor(f)

-- 3. tabela: hash + array, insert/remove, resize
local t = { }
for i = 1, 64 do t["k" .. i] = i end
for i = 1, 64 do t[i] = i end
table.insert(t, 1, 0)
table.remove(t, 1)
out = out + (t.k1 or 0) + #t

-- 4. string: interning, concat, sub/gsub/rep/find/format
local s = string.rep("ab", 8)
s = string.gsub(s, "a", "c")
s = string.sub(s, 2, 6)
string.format("%d-%s", out, s)
out = out + #s
out = out + #string.format("%s", s)

-- 5. metamétodos: __index, __add, __call
local mt = { __index = function(_, k) return #k end,
             __add = function(a, b) return a.v + b.v end,
             __call = function(self) return self.v end }
local o1 = setmetatable({ v = 3 }, mt)
local o2 = setmetatable({ v = 4 }, mt)
out = out + o1["abcd"] + (o1 + o2) + o1()

-- 6. pcall + erro capturado (caminho de erro/longjmp)
local ok, err = pcall(function() error("bait") end)
out = out + (ok and 0 or #tostring(err))

-- 7. coroutine: troca de thread
local co = coroutine.create(function(a) local b = coroutine.yield(a) return b end)
local _, v = coroutine.resume(co, 1)
coroutine.resume(co, 2)
out = out + (v or 0)

-- 8. API: typeof/getmetatable/next/pairs
out = out + #typeof(t) + (getmetatable(o1) and 1 or 0)
for k, v in pairs({ a = 1, b = 2 }) do out = out + (v or 0) end

return out
