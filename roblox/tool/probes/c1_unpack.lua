-- c1_unpack: identifica a TABELA vazia que o payload passa a unpack() -> 0 valores (C1).
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local table_pack, table_unpack, table_concat = table.pack, table.unpack, table.concat
local U = g.unpack
local n0 = 0

g.unpack = function(t, i, j)
  local r = table_pack(U(t, i, j))
  if r.n == 0 then
    n0 = n0 + 1
    if n0 <= 4 then
      local len = -1
      local keys = {}
      if _type(t) == "table" then
        len = #t
        local c = 0
        for k in pairs(t) do
          keys[#keys + 1] = _type(k) .. "=" .. _tostring(k)
          c = c + 1
          if c >= 8 then break end
        end
      end
      print("[[U]] #" .. _tostring(n0) .. " unpack -> 0 valores; arg=" .. _type(t) ..
            " len=" .. _tostring(len) .. " i=" .. _tostring(i) .. " j=" .. _tostring(j) ..
            " keys[" .. _tostring(#keys) .. "]=" .. table_concat(keys, ","))
      print("[[U]] traceback:", debug.traceback("", 3))
    end
  end
  return table_unpack(r, 1, r.n)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[U]] ok " .. _tostring(ok) .. " err " .. _tostring(err) .. " unpack_zero=" .. _tostring(n0))
print("[[U]] fim")
