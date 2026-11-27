-- c1_prod2: mantem a pilha de chamadas EM VOO (entrou/saiu) e, no primeiro tonumber() com 0
-- args, imprime a cadeia em voo + o historico recente. Responde: quem produziu 0 valores?
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local table_pack, table_unpack, table_max, table_concat = table.pack, table.unpack, math.max, table.concat

local hist, MAX, hn = {}, 60, 0
local function rec(s)
  hn = hn + 1
  hist[hn % MAX] = s
end

local stack = {}
local function wrap_fn(name, fn)
  return function(...)
    stack[#stack + 1] = name
    local t = table_pack(fn(...))
    stack[#stack] = nil
    rec(hn + 1 .. " " .. name .. " -> " .. t.n .. " ret")
    return table_unpack(t, 1, t.n)
  end
end

local SKIP = {
  pcall=true, xpcall=true, error=true, assert=true, print=true, warn=true,
  setmetatable=true, rawset=true, ipairs=true, pairs=true,
  loadstring=true, load=true, getgenv=true, getrenv=true, getfenv=true, setfenv=true,
  tonumber=true, require=true, debug=true, coroutine=true, os=true, game=true, workspace=true,
}

local wrapped = 0
for k, v in pairs(g) do
  if _type(v) == "function" and not SKIP[k] then
    g[k] = wrap_fn("G." .. tostring(k), v)
    wrapped = wrapped + 1
  end
end
for _, libname in ipairs({ "string", "table", "math", "bit", "crypt", "task", "http", "utf8", "select", "unpack", "rawget", "getmetatable", "tostring", "type", "next", "newproxy" }) do
  local lib = g[libname]
  if _type(lib) == "table" then
    for k, v in pairs(lib) do
      if _type(v) == "function" then
        lib[k] = wrap_fn(libname .. "." .. tostring(k), v)
        wrapped = wrapped + 1
      end
    end
  elseif _type(lib) == "function" then
    g[libname] = wrap_fn("G." .. libname, lib)
    wrapped = wrapped + 1
  end
end

local fired = false
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[Q]] ZEROARG tonumber(); wrappers=" .. tostring(wrapped))
    print("[[Q]] traceback:", debug.traceback("", 2))
    local chain = {}
    local lo = table_max(1, #stack - 14)
    for i = lo, #stack do chain[#chain + 1] = stack[i] end
    print("[[Q]] EM VOO (topo por ultimo): " .. table_concat(chain, " | "))
    print("[[Q]] historico:")
    local ini = table_max(1, hn - 29)
    for i = ini, hn do
      if hist[i % MAX] then print("[[Q]] " .. hist[i % MAX]) end
    end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[Q]] ok " .. tostring(ok) .. " err " .. tostring(err) .. " total=" .. tostring(hn))
print("[[Q]] fim")
