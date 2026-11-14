-- gap2_ton4: nomeia o call-site de tonumber() com 0 args, pulando os frames do proprio probe.
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local orig_ton = g.tonumber
local orig_load = g.loadstring
local captured = {}

local function wrap_load(...)
  local src = (...)
  if _type(src) == "string" then captured[#captured + 1] = src end
  return orig_load(...)
end
g.loadstring = wrap_load
g.load = wrap_load

local function count_lines(s)
  local i = 0
  for _ in string.gmatch(s, "[^\n]*") do i = i + 1 end
  return i
end

local fired = false
g.tonumber = function(...)
  local k = _select("#", ...)
  if k == 0 and not fired then
    fired = true
    print("[[T4]] ZEROARG tonumber()")
    print("[[T4]] traceback:", debug.traceback("", 2))
    print("[[T4]] fontes capturadas:", #captured)
    for c = 1, #captured do
      print(string.format("[[T4]]  capt %d bytes=%d linhas=%d", c, #captured[c], count_lines(captured[c])))
    end
    for lvl = 2, 10 do
      local s, l = debug.info(lvl, "sl")
      if not s then break end
      print(string.format("[[T4]] L%d %s:%s", lvl, _tostring(s), _tostring(l)))
      if _tostring(s) == "chunk" and #captured > 0 then
        local src = captured[#captured]
        local i = 0
        for ln in string.gmatch(src, "[^\n]*") do
          i = i + 1
          if i >= (l - 2) and i <= (l + 2) then
            print(string.format("[[T4]]  %d| %s", i, string.sub(ln, 1, 220)))
          end
          if i > l + 2 then break end
        end
        break
      end
    end
  end
  return orig_ton(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f = loadstring(src)
local ok, err = xpcall(f, function(x) return _tostring(x) end)
print("[[T4]] ok " .. _tostring(ok) .. " err " .. _tostring(err))
print("[[T4]] fim")
