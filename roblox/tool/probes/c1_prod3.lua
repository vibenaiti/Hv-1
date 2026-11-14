-- c1_prod3: traco de ENTRADA/SAIDA das chamadas; imprime a janela exata em volta do
-- tonumber() com 0 args. Fecha C1: qual chamada devolveu 0 valores e qual o argumento.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local table_pack, table_unpack, table_max, table_concat = table.pack, table.unpack, math.max, table.concat

local hist, MAX, hn = {}, 80, 0
local function rec(s)
  hn = hn + 1
  hist[hn % MAX] = s
end

local function wrap_fn(name, fn)
  return function(...)
    local k = _select("#", ...)
    rec("> " .. name .. " nargs=" .. _tostring(k))
    local t = table_pack(fn(...))
    rec("< " .. name .. " -> " .. _tostring(t.n) .. " ret")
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
    g[k] = wrap_fn("G." .. tostring(k), v); wrapped = wrapped + 1
  end
end
for _, libname in ipairs({ "string", "table", "math", "bit", "crypt", "task", "http", "utf8",
                           "select", "unpack", "rawget", "getmetatable", "tostring", "type", "next", "newproxy" }) do
  local lib = g[libname]
  if _type(lib) == "table" then
    for k, v in pairs(lib) do
      if _type(v) == "function" then lib[k] = wrap_fn(libname .. "." .. tostring(k), v); wrapped = wrapped + 1 end
    end
  elseif _type(lib) == "function" then
    g[libname] = wrap_fn("G." .. libname, lib); wrapped = wrapped + 1
  end
end

local fired = false
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[R]] ZEROARG tonumber(); wrappers=" .. tostring(wrapped))
    print("[[R]] traceback:", debug.traceback("", 2))
    local ini = table_max(1, hn - 59)
    for i = ini, hn do if hist[i % MAX] then print("[[R]] " .. hist[i % MAX]) end end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[R]] ok " .. tostring(ok) .. " err " .. tostring(err))
print("[[R]] fim")
