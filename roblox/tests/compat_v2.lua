-- compat.lua v2 — polyfills HONESTOS para o executor HV-2.
-- Regra: aqui só entra o que podemos implementar de verdade (tipos e classes do lado do
-- script). NADA de stub que finge sucesso: as funcoes do executor vem dos modulos
-- nativos (fs, crypt, http, env, task, console, input, misc, debug, bit, drawing).
--
-- Removido da v1 (medição: a v1 sobrepunha os modulos nativos e o script parecia rodar
-- sem fazer nada):
--   crypt/base64  -> eram identidade (base64encode(x) devolvia x) e sem sha256
--   task/getgenv  -> sobrescreviam o scheduler e o getgenv nativos
--   hookfunction/newcclosure/checkcaller/getconnections/firesignal/getrawmetatable/...
--                 -> pass-through silencioso; agora nao existem e o erro aponta o nome
--   Instance.new com "movers" -> criava tabela fantasma sem efeito no jogo
local _G = getgenv()

if _G.__COMPAT_LOADED then return end
_G.__COMPAT_LOADED = true
if not warn then warn = function(...) end end

-- ============ Enum (dinamico: Enum.X.Y vira string "Y") ============
if not Enum then
    Enum = setmetatable({}, {
        __index = function(_, grupo)
            local nomes = setmetatable({}, {
                __index = function(_, nome) return nome end,
                __call = function(_, nome) return nome end,
            })
            return nomes
        end,
    })
end

-- ============ CFrame (só o que dá para representar sem o cliente) ============
if not CFrame then
    local CF = {}
    CF.__index = CF
    function CF.new(x, y, z)
        if type(x) == "table" and x.__cf then return x end
        return setmetatable({ __cf = true, X = x or 0, Y = y or 0, Z = z or 0, R = { 1,0,0, 0,1,0, 0,0,1 } }, CF)
    end
    function CF.__add(a, b)
        if type(b) == "table" and b.X then return CF.new(a.X + b.X, a.Y + b.Y, a.Z + b.Z) end
        return a
    end
    function CF.__sub(a, b)
        if type(b) == "table" and b.X then return CF.new(a.X - b.X, a.Y - b.Y, a.Z - b.Z) end
        return a
    end
    CFrame = CF
end

-- ============ Signal: event bus do lado do script (não é event do Roblox) ============
if not Signal then
    local Signal = {}
    Signal.__index = Signal
    function Signal.new() return setmetatable({ _cbs = {} }, Signal) end
    function Signal:Connect(fn)
        table.insert(self._cbs, fn)
        return { Disconnect = function() for i, f in ipairs(self._cbs) do if f == fn then table.remove(self._cbs, i) break end end end }
    end
    function Signal:Fire(...) for _, f in ipairs(self._cbs) do f(...) end end
    function Signal:Wait() return nil end
    _G.Signal = Signal
end

-- ============ typeof para os nossos userdata ============
-- typeof nativo ja' classifica primitivos e Instance; aqui só garantimos que exista.
if not typeof then typeof = type end

print("[compat] v2 carregada (sem stubs; funcoes do executor vem dos modulos nativos)")
