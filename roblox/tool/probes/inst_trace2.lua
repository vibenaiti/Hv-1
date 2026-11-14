-- inst_trace2: instrumenta __index das DUAS metatables (game e Instance) e registra a ARIDADE
-- do resultado. Um __index que devolve 0 valores (em vez de nil) faz tonumber(nil) virar
-- tonumber() -> "missing argument #1".
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local pack, unpack, rawget = table.pack, table.unpack, rawget

local H, HN, MAX = {}, 0, 200
local function rec(s)
  HN = HN + 1
  H[HN % MAX] = s
end

local wrapped_mts = 0
local function instrument(tag, mt)
  if _type(mt) ~= "table" then
    print("[[J]] " .. tag .. ": metatable NAO acessivel (" .. _type(mt) .. ")")
    return
  end
  local oi = rawget(mt, "__index")
  print("[[J]] " .. tag .. ": __index tipo=" .. _type(oi))
  local cache = {}
  mt.__index = function(t, k)
    local a
    if _type(oi) == "function" then a = pack(oi(t, k))
    elseif _type(oi) == "table" then a = pack(oi[k])
    else a = pack()
    end
    rec("IDX[" .. tag .. "] ." .. _tostring(k) .. " -> " .. _tostring(a.n) .. " val(s), t1=" .. _type(a[1]))
    if _type(a[1]) == "function" then
      local f = a[1]
      local w = cache[k]
      if not w then
        w = function(...)
          local r = pack(f(...))
          rec("CALL[" .. tag .. "] :" .. _tostring(k) .. "(" .. _tostring(_select("#", ...)) .. ") -> " .. _tostring(r.n) .. " ret")
          return unpack(r, 1, r.n)
        end
        cache[k] = w
      end
      return w
    end
    return unpack(a, 1, a.n)
  end
  wrapped_mts = wrapped_mts + 1
end

instrument("game", getmetatable(game))
instrument("inst", getmetatable(workspace))

local fired = false
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[J]] ZEROARG tonumber(); mts=" .. _tostring(wrapped_mts))
    print("[[J]] traceback:", debug.traceback("", 2))
    local ini = HN - 149
    if ini < 1 then ini = 1 end
    for i = ini, HN do if H[i % MAX] then print("[[J]] " .. H[i % MAX]) end end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[J]] ok " .. _tostring(ok) .. " err " .. _tostring(err) .. " registros=" .. _tostring(HN))
print("[[J]] fim")
