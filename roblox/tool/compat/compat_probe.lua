-- ============================================================================
-- HV-2 COMPAT PROBE  --  lente dinamica (roda DENTRO do executor)
--
-- Objetivo: responder por medicao, para QUALQUER script:
--   compila? executa ate onde? quais capacidades tocou? o que faltou (com nome)?
--
-- Regra de honestidade (produto): este arquivo NUNCA devolve valor falso.
--   - global presente  -> devolve o valor REAL, so' embrulhado para registrar a chamada
--   - global ausente   -> devolve nil (comportamento identico ao de hoje) e REGISTRA o nome;
--                         em modo strict devolve funcao que levanta erro NOMEANDO o global
--                         (nil-call ja' era erro; strict apenas da' o nome, nunca faz passar)
--   - nada e' interceptado com sucesso simulado, nada de return true sem efeito real.
--
-- Entrada: global HVCOMPAT = { source="file"|"url"|"code", path=, url=, code=,
--                              strict=true|false, budget=segundos, deep=true|false }
-- Saida: linhas  HVCOMPAT <TAB> chave <TAB> valor   (parseaveis)
-- ============================================================================

local CFG = nil
do
    local E = getfenv(0)
    CFG = E.HVCOMPAT
end
if type(CFG) ~= "table" then
    print("HVCOMPAT\terr\tHVCOMPAT nao definido (runner deve injetar a tabela de config)")
    return
end

local REAL = getfenv(0)
local t_start = (os and os.clock) and os.clock() or 0
local function elapsed()
    if os and os.clock then return os.clock() - t_start end
    return 0
end
local BUDGET = tonumber(CFG.budget) or 20
local STRICT = CFG.strict and true or false
local DEEP   = CFG.deep and true or false
local MAXEV  = tonumber(CFG.maxevents) or 400

-- ---------------------------------------------------------------- coletores
local misses, miss_seen = {}, {}
local calls, call_n = {}, {}
local writes = {}
local reads_mod = {}          -- modulos/subchaves lidas (deep)
local events = 0
local truncated = false

-- capacidades vigiadas (CFG.watch): se a chamada devolver nil/sem valor, registra
-- FALHA SILENCIOSA. E' o detector do inverso do stub mentiroso: capacidade que
-- existe, e' chamada, e devolve nada sem erro (script segue como se tivesse dado certo).
local WATCH = {}
if type(CFG.watch) == "table" then
    for _, n in ipairs(CFG.watch) do WATCH[tostring(n)] = true end
end
local silence, silence_n = {}, {}
local unpack = table.unpack or unpack

local RUNID = tostring(CFG.runid or "run")

local function emit(k, v)
    print("HVCOMPAT\t" .. RUNID .. "." .. tostring(k) .. "\t" .. tostring(v))
end

local function note_miss(name)
    name = tostring(name)
    if not miss_seen[name] then
        miss_seen[name] = true
        misses[#misses + 1] = name
    end
end

local function note_call(name)
    call_n[name] = (call_n[name] or 0) + 1
    events = events + 1
    if events > MAXEV then truncated = true end
end

local function over_budget()
    if elapsed() > BUDGET then
        error("HV-COMPAT: budget de " .. BUDGET .. "s excedido (script nao terminou; loop puro em Lua nao e' preemptivel sem hooks)", 2)
    end
end

-- ---------------------------------------------------------- proxy do ambiente
-- Copia rasa do ambiente REAL: iteracao (pairs) continua funcionando.
-- Funcoes viram wrappers que registram e delegam (sem alterar retornos).
-- Ausentes caem em __index e sao registrados pelo nome.
local proxy
local wcache = {}

local function wrap_fn(name, fn)
    if wcache[name] then return wcache[name] end
    local w
    if WATCH[name] then
        w = function(...)
            note_call(name)
            over_budget()
            local n, r = (function(...) return select("#", ...), { ... } end)(fn(...))
            -- so' e' falha silenciosa se a capacidade DEVOLVEU nil explicitamente
            -- (ex.: loadfile -> nil, err). Funcao void (n==0, ex.: task.spawn) nao conta:
            -- medido como falso positivo na primeira versao.
            if n >= 1 and r[1] == nil then
                silence_n[name] = (silence_n[name] or 0) + 1
                if #silence < 40 then
                    local extra = (r[2] ~= nil) and (",err=" .. tostring(r[2]):sub(1, 70)) or ""
                    silence[#silence + 1] = name .. " ret_n=" .. n .. extra
                end
            end
            return unpack(r, 1, n)
        end
    else
        w = function(...)
            note_call(name)
            over_budget()
            return fn(...)
        end
    end
    wcache[name] = w
    return w
end

local function subproxy(modname, modtbl)
    -- proxy de 1o nivel de um modulo (task, crypt, debug, ...): preserva tabela real,
    -- registra subchave ausente e chamada. Usado so' com deep=true.
    local key = "__sub_" .. modname
    if wcache[key] then return wcache[key] end
    local sp = setmetatable({}, {
        __index = function(_, k)
            local v = modtbl[k]
            if v == nil then
                note_miss(modname .. "." .. tostring(k))
                return nil
            end
            if type(v) == "function" then return wrap_fn(modname .. "." .. tostring(k), v) end
            return v
        end,
    })
    for k, v in pairs(modtbl) do
        if type(v) == "function" then sp[k] = wrap_fn(modname .. "." .. tostring(k), v) else sp[k] = v end
    end
    wcache[key] = sp
    return sp
end

proxy = setmetatable({}, {
    __index = function(_, k)
        local v = REAL[k]
        if v == nil then
            note_miss(k)
            if STRICT then
                return function(...)
                    error("HV-COMPAT: global ausente '" .. tostring(k) .. "' foi chamado", 2)
                end
            end
            return nil
        end
        return v
    end,
    __newindex = function(_, k, v)
        writes[#writes + 1] = tostring(k)
        REAL[k] = v
    end,
})

-- copia rasa com wrappers
for k, v in pairs(REAL) do
    local tv = type(v)
    if tv == "function" then
        rawset(proxy, k, wrap_fn(tostring(k), v))
    elseif tv == "table" and DEEP and (k == "task" or k == "crypt" or k == "debug" or k == "bit" or k == "fs" or k == "http" or k == "console" or k == "misc" or k == "input") then
        rawset(proxy, k, subproxy(tostring(k), v))
    else
        rawset(proxy, k, v)
    end
end

-- getfenv: o payload resolve o proprio ambiente por getfenv(0). Instrumentar ESSA
-- tabela e' o ponto central: devolve o proxy (visao instrumentada do MESMO ambiente,
-- valores reais), nao um ambiente falso.
do
    local real_getfenv = REAL.getfenv
    local real_setfenv = REAL.setfenv
    rawset(proxy, "getfenv", function(x)
        note_call("getfenv")
        if x == nil or x == 0 then return proxy end
        if real_getfenv then return real_getfenv(x) end
        return proxy
    end)
    rawset(proxy, "setfenv", function(f, env)
        note_call("setfenv")
        if real_setfenv then return real_setfenv(f, env) end
        return f
    end)
    -- load/loadstring: o chunk compilado pelo payload nasceria no ambiente do CHAMADOR.
    -- Reencaminha para o proxy para nao escapar da instrumentacao.
    for _, nm in ipairs({ "loadstring", "load" }) do
        local orig = REAL[nm]
        if orig then
            rawset(proxy, nm, function(str, chunkname, ...)
                note_call(nm)
                local f, e = orig(str, chunkname or "=hvcompat", ...)
                if type(f) == "function" and real_setfenv then pcall(real_setfenv, f, proxy) end
                return f, e
            end)
        end
    end
end
rawset(proxy, "_G", proxy)

-- ------------------------------------------------------------------ aquisicao
local chunk, acquire_bytes, compile_err
local SRC = tostring(CFG.source or "file")

if SRC == "url" then
    local ok, body = pcall(function() return game:HttpGet(CFG.url) end)
    if not ok then
        emit("compiled", 0)
        emit("phase", "fetch")
        emit("err", tostring(body))
        return
    end
    acquire_bytes = #body
    local f, e = loadstring(body, "=hvcompat_payload")
    if type(f) == "function" and REAL.setfenv then pcall(REAL.setfenv, f, proxy) end
    chunk, compile_err = f, e
elseif SRC == "file" then
    -- readfile+loadstring, nao loadfile: medido que loadfile/dofile do produto passam
    -- texto cru para luau_load (que consome bytecode) e falham com
    -- "bytecode version mismatch" em QUALQUER arquivo-fonte. Ver REPORT.md (defeito D1).
    local body
    if REAL.readfile then
        local ok, b = pcall(REAL.readfile, CFG.path)
        if ok then body = b end
    end
    if type(body) ~= "string" then
        local f, e = loadfile(CFG.path)
        if type(f) == "function" and REAL.setfenv then pcall(REAL.setfenv, f, proxy) end
        chunk, compile_err = f, e
    else
        acquire_bytes = #body
        local f, e = loadstring(body, "=hvcompat_file")
        if type(f) == "function" and REAL.setfenv then pcall(REAL.setfenv, f, proxy) end
        chunk, compile_err = f, e
    end
elseif SRC == "code" then
    acquire_bytes = #tostring(CFG.code)
    local f, e = loadstring(CFG.code, "=hvcompat_inline")
    if type(f) == "function" and REAL.setfenv then pcall(REAL.setfenv, f, proxy) end
    chunk, compile_err = f, e
end

emit("source", SRC)
emit("bytes", acquire_bytes or -1)
if type(chunk) ~= "function" then
    emit("compiled", 0)
    emit("phase", "compile")
    emit("compile_err", tostring(compile_err))
    emit("elapsed", string.format("%.3f", elapsed()))
    return
end
emit("compiled", 1)

-- ------------------------------------------------------------------- execucao
local t_run = elapsed()
local ok, err = xpcall(chunk, function(e)
    local tb = ""
    if debug and debug.traceback then
        local okt, t = pcall(debug.traceback, tostring(e), 2)
        tb = okt and tostring(t) or ""
    end
    return tostring(e) .. "\n----TRACEBACK----\n" .. tb
end)
local ran_for = elapsed() - t_run

emit("ran", ok and 1 or 0)
if not ok then emit("err", tostring(err):gsub("[\r\n]+", " | ")) end
emit("run_seconds", string.format("%.3f", ran_for))
emit("total_seconds", string.format("%.3f", elapsed()))

-- --------------------------------------------------------------------- saida
emit("env_keycount", (function() local n = 0 for _ in pairs(REAL) do n = n + 1 end return n end)())
emit("env_is_G", REAL == REAL._G and 1 or 0)
emit("n_misses", #misses)
for i = 1, #misses do emit("miss", misses[i]) end

emit("n_silent", #silence)
for i = 1, #silence do emit("silent", silence[i]) end

local names = {}
for k in pairs(call_n) do names[#names + 1] = k end
table.sort(names, function(a, b) return call_n[a] > call_n[b] end)
emit("n_called", #names)
for i = 1, math.min(#names, 120) do emit("call", names[i] .. "=" .. call_n[names[i]]) end

emit("n_writes", #writes)
for i = 1, math.min(#writes, 20) do emit("write", writes[i]) end
emit("events_truncated", truncated and 1 or 0)
print("HVCOMPAT\tdone\t1")