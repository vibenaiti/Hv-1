-- inst_trace: instrumenta o __index COMPARTILHADO de Instance (getmetatable devolve a tabela real)
-- e registra, para cada acesso a metodo, quantos valores foram devolvidos. No primeiro
-- tonumber() com 0 args, despeja o historico -> nomeia o metodo que devolveu vazio/nil.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local pack, unpack = table.pack, table.unpack

local H, HN, MAX = {}, 0, 150
local function rec(s)
  HN = HN + 1
  H[HN % MAX] = s
end

local mt = getmetatable(workspace)
if _type(mt) ~= "table" then
  print("[[I]] metatable de Instance NAO acessivel: " .. _type(mt))
  return
end
local oi = rawget(mt, "__index")
print("[[I]] __index tipo=" .. _type(oi))

local cache = {}
local function wrap_method(k, fn)
  if cache[k] then return cache[k] end
  local w = function(...)
    local a = pack(fn(...))
    rec("CALL :" .. _tostring(k) .. "(" .. _tostring(_select("#", ...)) .. " args) -> " .. _tostring(a.n) .. " ret")
    return unpack(a, 1, a.n)
  end
  cache[k] = w
  return w
end

mt.__index = function(t, k)
  rec("IDX ." .. _tostring(k))
  local v
  if _type(oi) == "function" then v = oi(t, k)
  elseif _type(oi) == "table" then v = oi[k]
  end
  if _type(v) == "function" then return wrap_method(k, v) end
  return v
end

local fired = false
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[I]] ZEROARG tonumber()")
    print("[[I]] traceback:", debug.traceback("", 2))
    local ini = HN - 99
    if ini < 1 then ini = 1 end
    for i = ini, HN do if H[i % MAX] then print("[[I]] " .. H[i % MAX]) end end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[I]] ok " .. _tostring(ok) .. " err " .. _tostring(err) .. " registros=" .. _tostring(HN))
print("[[I]] fim")
