-- gap2 ton1: envolve SOMENTE tonumber. Loga as ultimas chamadas com args e, ao pegar 0 args,
-- despeja debug.info de todos os niveis (source/line/name/args).
local g = (getgenv and getgenv()) or _G
local _type, _tostring, _select = g.type, g.tostring, g.select
local _pcall = g.pcall
local orig = g.tonumber
local hist, MAX, n = {}, 30, 0

local function safe(v)
  local ok, s = _pcall(_tostring, v)
  if ok then
    if #s > 80 then s = s:sub(1, 80) .. "..." end
    return _type(v) .. "(" .. s .. ")"
  end
  return _type(v) .. "(<tostring err>)"
end

g.tonumber = function(...)
  local k = _select("#", ...)
  n = n + 1
  local parts = {}
  for i = 1, k do parts[i] = safe((_select(i, ...))) end
  hist[n % MAX] = "tonumber nargs=" .. _tostring(k) .. " [" .. table.concat(parts, ", ") .. "]"
  if k == 0 then
    print("[[TN]] ZEROARG traceback:")
    print(debug.traceback("", 2))
    print("[[TN]] frames debug.info:")
    local lvl = 1
    while true do
      local info = debug.info(lvl, "sln")
      if not info then break end
      local s = info[1]; local ln = _type(info[2]) == "number" and _tostring(info[2]) or "?"; local nm = _tostring(info[3])
      local argstr = ""
      local ok, args = _pcall(debug.info, lvl, "a")
      if ok and _type(args) == "table" then
        local ap = {}
        for i = 1, #args do ap[i] = safe(args[i]) end
        argstr = " args{" .. table.concat(ap, ", ") .. "}"
      end
      print("[[TN]] L" .. _tostring(lvl) .. " " .. _tostring(s) .. ":" .. ln .. " name='" .. nm .. "'" .. argstr)
      lvl = lvl + 1
      if lvl > 12 then break end
    end
  end
  return orig(...)
end

local src = readfile("corpus/storage-hunters-open-world.lua")
local f, e = loadstring(src)
print("[[TN]] loaded " .. _tostring(f ~= nil))
if f then
  local ok, err = xpcall(f, function(x) return _tostring(x) end)
  print("[[TN]] ok " .. _tostring(ok) .. " err " .. _tostring(err))
end
print("[[TN]] total " .. _tostring(n) .. " ultimas:")
local ini = math.max(1, n - 29)
for i = ini, n do if hist[i % MAX] then print("[[TN]] " .. i .. " " .. hist[i % MAX]) end end
print("[[TN]] fim")
