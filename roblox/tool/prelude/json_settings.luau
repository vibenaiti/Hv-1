-- json_settings.luau — v1.16: JSON plano (encoder/decoder) + hv1.save_settings/load_settings.
-- Dono: este arquivo; o build embute o texto como kPreludeJson em rbx_adapter_lua.cpp (mesma fonte, sem
-- copia separada). Roda no ambiente (mod_env) e no preludio do adapter.
--
-- SEGURANCA (pedido): o decoder constroi tabelas PURAS — nunca chama setmetatable, load, loadstring nem
-- qualquer funcao. Chaves de objeto so' viram string; valores so' podem ser number/string/boolean/table.
-- Qualquer coisa fora disso (funcao, userdata, thread) e' recusada na codificacao E na decodificacao.
do
    if type(hv1) ~= "table" then hv1 = {} end
    hv1.json = hv1.json or {}
    local J = hv1.json
    local BS = string.char(92)
    local NL = string.char(10)
    local TAB = string.char(9)
    local CR = string.char(13)
    local QU = string.char(34)
    local VALID = { number = true, string = true, boolean = true, table = true }   -- nil nao pode ser chave em Lua

    local function esc(s)
        s = s:gsub(BS, BS .. BS)
        s = s:gsub(QU, BS .. QU)
        s = s:gsub(NL, BS .. "n"):gsub(CR, BS .. "r"):gsub(TAB, BS .. "t")
        return QU .. s .. QU
    end

    function J.encode(v)
        local function enc(x, d)
            local t = type(x)
            if t == "nil" then return "null" end
            if not VALID[t] then error("json: tipo nao serializavel: " .. tostring(t), 0) end
            if d > 16 then error("json: profundidade > 16", 0) end
            if t == "nil" then return "null" end
            if t == "boolean" then return x and "true" or "false" end
            if t == "number" then
                if x ~= x or x == math.huge or x == -math.huge then error("json: numero nao finito", 0) end
                if math.floor(x) == x and math.abs(x) < 1e15 then return string.format("%d", x) end
                return string.format("%.14g", x)
            end
            if t == "string" then return esc(x) end
            if getmetatable(x) ~= nil then error("json: tabela com metatable recusada (payload tem de ser plano)", 0) end
            local keys, n = {}, 0
            for k in pairs(x) do n = n + 1; keys[n] = k end
            if n == 0 then return "{}" end
            table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)
            local isarr = true
            for i = 1, n do
                if type(keys[i]) ~= "number" or keys[i] ~= i then isarr = false; break end
            end
            local out = {}
            if isarr then
                for i = 1, n do out[i] = enc(x[i], d + 1) end
                return "[" .. table.concat(out, ",") .. "]"
            end
            for i = 1, n do
                local k = keys[i]
                if type(k) ~= "string" and type(k) ~= "number" then
                    error("json: chave invalida: " .. tostring(type(k)), 0)
                end
                local val = x[k]
                if not VALID[type(val)] then error("json: valor nao serializavel em " .. tostring(k), 0) end
                out[#out + 1] = esc(tostring(k)) .. ":" .. enc(val, d + 1)
            end
            return "{" .. table.concat(out, ",") .. "}"
        end
        return enc(v, 0)
    end

    local function skipw(s, i)
        while i <= #s do
            local c = s:sub(i, i)
            if c == " " or c == TAB or c == NL or c == CR then i = i + 1 else break end
        end
        return i
    end

    local ESCMAP = { [QU] = QU, [BS] = BS, ["/"] = "/", ["n"] = NL, ["t"] = TAB, ["r"] = CR,
                     ["b"] = string.char(8), ["f"] = string.char(12) }

    local function pstring(s, i)
        i = i + 1
        local out = {}
        while i <= #s do
            local c = s:sub(i, i)
            if c == QU then return table.concat(out), i + 1 end
            if c == BS then
                local e = s:sub(i + 1, i + 1)
                local m = ESCMAP[e]
                if m then out[#out + 1] = m; i = i + 2
                elseif e == "u" then
                    local hex = s:sub(i + 2, i + 5)
                    local n = tonumber(hex, 16)
                    if not n then error("json: \\u invalido", 0) end
                    out[#out + 1] = utf8 and utf8.char(n) or "?"
                    i = i + 6
                else error("json: escape invalido: " .. tostring(e), 0) end
            else
                out[#out + 1] = c; i = i + 1
            end
        end
        error("json: string sem fechamento", 0)
    end

    local function pvalue(s, i, d)
        if d > 16 then error("json: profundidade > 16", 0) end
        i = skipw(s, i)
        local c = s:sub(i, i)
        if c == "" then error("json: fim inesperado", 0) end
        if c == "{" then
            local t = {}
            i = skipw(s, i + 1)
            if s:sub(i, i) == "}" then return t, i + 1 end
            while true do
                i = skipw(s, i)
                if s:sub(i, i) ~= QU then error("json: chave string esperada", 0) end
                local k
                k, i = pstring(s, i)
                i = skipw(s, i)
                if s:sub(i, i) ~= ":" then error("json: ':' esperado", 0) end
                local v
                v, i = pvalue(s, i + 1, d + 1)
                t[k] = v                      -- tabela PURA: sem metatable, sem execucao
                i = skipw(s, i)
                local sep = s:sub(i, i)
                if sep == "," then i = i + 1
                elseif sep == "}" then return t, i + 1
                else error("json: ',' ou '}' esperado", 0) end
            end
        end
        if c == "[" then
            local t = {}
            local n = 0
            i = skipw(s, i + 1)
            if s:sub(i, i) == "]" then return t, i + 1 end
            while true do
                local v
                v, i = pvalue(s, i, d + 1)
                n = n + 1
                t[n] = v
                i = skipw(s, i)
                local c2 = s:sub(i, i)
                if c2 == "," then i = i + 1
                elseif c2 == "]" then return t, i + 1
                else error("json: ',' ou ']' esperado", 0) end
            end
        end
        if c == QU then return pstring(s, i) end
        if s:sub(i, i + 3) == "true" then return true, i + 4 end
        if s:sub(i, i + 4) == "false" then return false, i + 5 end
        if s:sub(i, i + 3) == "null" then return nil, i + 4 end
        local num = s:match("^-?%d+%.?%d*[eE]?[-+]?%d*", i)
        if not num then error("json: valor invalido em " .. tostring(i), 0) end
        local n = tonumber(num)
        if not n then error("json: numero invalido", 0) end
        return n, i + #num
    end

    function J.decode(s)
        if type(s) ~= "string" then error("json: decode espera string", 0) end
        local v, i = pvalue(s, 1, 0)
        i = skipw(s, i)
        if i <= #s then error("json: lixo apos o valor (pos " .. tostring(i) .. ")", 0) end
        return v
    end

    -- merge raso-profundo: sobrescreve o que veio, preserva o resto (pedido: deep merge)
    local function deepmerge(dst, src)
        for k, v in pairs(src) do
            if type(v) == "table" and type(dst[k]) == "table" then deepmerge(dst[k], v)
            else dst[k] = v end
        end
        return dst
    end

    local DEF = "settings.json"
    function hv1.save_settings(path)
        local env = getgenv and getgenv() or _G
        local cfg = env.config
        if type(cfg) ~= "table" then error("save_settings: getgenv().config nao e' tabela", 0) end
        local payload = J.encode(cfg)
        local f = path or DEF
        if type(writefile) ~= "function" then error("save_settings: writefile indisponivel", 0) end
        -- v1.17: ESCRITA ATOMICA (write-through): grava no .tmp, fecha, e RENOMEIA por cima. Se o processo
        -- morrer no meio, o settings.json antigo continua intacto (nunca fica parcial).
        local tmp = f .. ".tmp"
        local wrote, werr = pcall(writefile, tmp, payload)
        if not wrote then
            error("FS_LOCKED: file in use (" .. tostring(werr) .. ")", 0)
        end
        local mv = hv1 and hv1.fs_move
        if type(mv) == "function" then
            local ok, err = pcall(mv, tmp, f)
            if not ok then
                -- sem rename: cai para o caminho direto, mas DECLARA no retorno que nao foi atomico
                writefile(f, payload)
                if type(delfile) == "function" then pcall(delfile, tmp) end
                return #payload, f, "nao-atomico: " .. tostring(err)
            end
            return #payload, f, "atomico"
        end
        writefile(f, payload)
        if type(delfile) == "function" then pcall(delfile, tmp) end
        return #payload, f, "nao-atomico: fs_move ausente"
    end
    function hv1.load_settings(path)
        local env = getgenv and getgenv() or _G
        if type(readfile) ~= "function" then error("load_settings: readfile indisponivel", 0) end
        local f = path or DEF
        local body = readfile(f)
        if type(body) ~= "string" then error("load_settings: arquivo ausente ou ilegivel: " .. tostring(f), 0) end
        local data = J.decode(body)
        if type(data) ~= "table" then error("load_settings: JSON nao e' objeto", 0) end
        if type(env.config) ~= "table" then env.config = {} end
        deepmerge(env.config, data)
        return env.config
    end
end
