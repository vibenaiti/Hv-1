-- c1_prod: registra (nome -> n de retornos) das chamadas de biblioteca/globais e, no primeiro
-- tonumber() com 0 args, despeja o historico. Objetivo: nomear QUEM devolveu 0 valores.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local table_pack, table_unpack, table_max = table.pack, table.unpack, math.max

local hist, MAX, hn = {}, 80, 0
local function rec(name, n)
  hn = hn + 1
  hist[hn % MAX] = hn .. " " .. name .. " -> " .. n .. " ret"
end

local function wrap_fn(name, fn)
  return function(...)
    local t = table_pack(fn(...))
    rec(name, t.n)
    return table_unpack(t, 1, t.n)
  end
end

local SKIP = {
  pcall=true, xpcall=true, error=true, assert=true, select=true, print=true, warn=true,
  setmetatable=true, getmetatable=true, rawget=true, rawset=true, rawequal=true, newproxy=true,
  type=true, typeof=true, tostring=true, ipairs=true, pairs=true, next=true, unpack=true,
  loadstring=true, load=true, getgenv=true, getrenv=true, getfenv=true, setfenv=true,
  tonumber=true, require=true, debug=true, coroutine=true, string=true, table=true, math=true, os=true,
  bit=true, crypt=true, task=true, http=true, utf8=true, game=true, workspace=true,
}

local wrapped = 0
for k, v in pairs(g) do
  if _type(v) == "function" and not SKIP[k] then
    g[k] = wrap_fn(tostring(k), v)
    wrapped = wrapped + 1
  end
end
for _, libname in ipairs({ "string", "table", "math", "os", "coroutine", "bit", "crypt", "task", "http", "utf8" }) do
  local lib = g[libname]
  if _type(lib) == "table" then
    for k, v in pairs(lib) do
      if _type(v) == "function" then
        lib[k] = wrap_fn(libname .. "." .. tostring(k), v)
        wrapped = wrapped + 1
      end
    end
  end
end

local fired = false
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[P]] ZEROARG tonumber(); wrappers=" .. tostring(wrapped))
    print("[[P]] traceback:", debug.traceback("", 2))
    local ini = table_max(1, hn - 39)
    for i = ini, hn do
      if hist[i % MAX] then print("[[P]] " .. hist[i % MAX]) end
    end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[P]] ok " .. tostring(ok) .. " err " .. tostring(err) .. " total_chamadas=" .. tostring(hn))
print("[[P]] fim")
