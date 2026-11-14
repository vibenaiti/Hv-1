-- tolerant_ton: torna tonumber() tolerante a 0 args (devolve nil) SOMENTE no probe e mede ate
-- onde o payload anda. Testa se o ZEROARG e o aborto ou a causa.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local orig_ton = g.tonumber
local hits = 0

g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 then
    hits = hits + 1
    if hits <= 3 then print("[[K]] tonumber() com 0 args tolerado (#" .. hits .. ")") end
    return nil
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[K]] ok=" .. _tostring(ok) .. " err=" .. _tostring(err) .. " tolerados=" .. _tostring(hits))
print("[[K]] fim")
