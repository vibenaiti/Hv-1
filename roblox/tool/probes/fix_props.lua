-- fix_props: instrumenta o __index de game/Instance e substitui APENAS as propriedades ausentes
-- por valores como o cliente devolve (PrivateServerId="", GameId=0, NumPlayers=n, ...).
-- Se o tonumber() com 0 args sumir, a divergencia esta nessas propriedades.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select, rawget = g.type, g.tostring, g.select, rawget
local pack, unpack = table.pack, table.unpack

local DEFAULTS = {
  PrivateServerId = "",
  PrivateServerOwnerId = 0,
  GameId = 0,
  PlaceVersion = 0,
  CreatorId = 0,
}
local subs = 0

local function instrument(mt)
  if _type(mt) ~= "table" then return end
  local oi = rawget(mt, "__index")
  mt.__index = function(t, k)
    local v
    if _type(oi) == "function" then v = oi(t, k)
    elseif _type(oi) == "table" then v = oi[k]
    end
    if v == nil and DEFAULTS[k] ~= nil then
      subs = subs + 1
      if subs <= 20 then print("[[F]] substituido ." .. _tostring(k) .. " = " .. _tostring(DEFAULTS[k])) end
      return DEFAULTS[k]
    end
    return v
  end
end
instrument(getmetatable(game))
instrument(getmetatable(workspace))

local zero = 0
local orig_ton = g.tonumber
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 then
    zero = zero + 1
    print("[[F]] tonumber() 0 args AINDA ACONTECE (#" .. zero .. ")")
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[F]] ok=" .. _tostring(ok) .. " err=" .. _tostring(err) .. " subs=" .. _tostring(subs) .. " zerargs=" .. _tostring(zero))
print("[[F]] fim")
