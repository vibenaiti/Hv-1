-- d4_existing3.luau — D4 (v1.39, versao NAO-DESTRUTIVA): escreve, faz readback e RESTAURA o original.
--
-- O d4_existing2.luau provou o write em Parts existentes (3/3 + verificacao externa out-of-process),
-- mas NAO guardava o CFrame de origem: dois Parts do place ficaram deslocados. Esta versao conserta o
-- processo: le o ORIGINAL, imprime, escreve um alvo com delta conhecido, confere o readback e RESTAURA,
-- conferindo o restore. O lugar fica como estava.
--
-- Uso: mo-rbx-host.exe --attach <pid> --run roblox/tool/baits/d4_existing3.luau
local B = hv1.bridge
local pid = tostring(hv1.target_pid or hv1.pid or "?")
local CLIENT_MAX = 2 ^ 44

local function refof(o)
  local t = tostring(o)
  local h = t:match("0x(%x+)")
  return h and tonumber(h, 16) or nil, t
end

local function posof(cf)
  if not cf then return nil end
  local n = {}
  for v in tostring(cf):gmatch("-?%d+%.?%d*") do n[#n + 1] = tonumber(v) end
  if #n < 12 then return nil end
  return { n[#n - 2], n[#n - 1], n[#n] }
end

local ws = B.get_service("Workspace")
local wsref, wstxt = refof(ws)
print(string.format("D4C HDR host_pid=%s target_pid=%s ws=%s banda=%s", tostring(hv1.pid), pid, wstxt,
  (wsref and wsref < CLIENT_MAX) and "client" or "host"))

local cand, seen = {}, {}
local function take(inst, depth)
  if #cand >= 6 or depth > 3 then return end
  local ok, kids = pcall(function() return inst:GetChildren() end)
  if not ok or not kids then return end
  for _, k in ipairs(kids) do
    if #cand >= 6 then return end
    local cls, va = k.ClassName, refof(k)
    if va and not seen[va] then
      if cls == "Part" or cls == "MeshPart" or cls == "SpawnLocation" or cls == "TrussPart" then
        seen[va] = true
        cand[#cand + 1] = { o = k, va = va, cls = cls, nm = tostring(k) }
      elseif depth < 3 then
        take(k, depth + 1)
      end
    end
  end
end
take(ws, 1)
-- v1.40: preferir Part ESTATICO (SpawnLocation/Part anchorado) e deixar MeshPart (parte de personagem,
-- dirigida por fisica/animacao) por ultimo. Ordena estavel: nao-MeshPart antes de MeshPart.
table.sort(cand, function(a, b)
  return (a.cls ~= "MeshPart") and (b.cls == "MeshPart")
end)

local okN, restoredN = 0, 0
for i = 1, 2 do
  local c = cand[i]
  if not c then break end
  local o = posof(B.get_cframe(c.o))
  if not o then
    print(string.format("D4C pid=%s part%d ref=0x%X FAIL leitura do CFrame original", pid, i, c.va))
    break
  end
  local sgn = (i == 1) and 1 or -1
  local t = { o[1] + 100 * sgn, o[2] + 200 * sgn, o[3] + 300 * sgn }
  local wrote = B.set_cframe(c.o, t[1], t[2], t[3])          -- write + readback interno dos 12 floats
  local g = posof(B.get_cframe(c.o))
  local match = g and math.abs(g[1] - t[1]) < 0.01 and math.abs(g[2] - t[2]) < 0.01 and math.abs(g[3] - t[3]) < 0.01
  local rest = B.set_cframe(c.o, o[1], o[2], o[3])           -- restaura
  local r = posof(B.get_cframe(c.o))
  local restok = r and math.abs(r[1] - o[1]) < 0.01 and math.abs(r[2] - o[2]) < 0.01 and math.abs(r[3] - o[3]) < 0.01
  print(string.format("D4C pid=%s part%d class=%s ref=0x%X banda=%s host_heap=%s orig=(%.1f,%.1f,%.1f) want=(%.1f,%.1f,%.1f) write=%s readback=%s match=%s restored=%s readback_restore=%s",
    pid, i, c.cls, c.va, (c.va < CLIENT_MAX) and "client" or "host", tostring(c.va >= CLIENT_MAX),
    o[1], o[2], o[3], t[1], t[2], t[3], tostring(wrote), tostring(g ~= nil), tostring(match),
    tostring(rest), tostring(restok)))
  if wrote and match and c.va < CLIENT_MAX then okN = okN + 1 end
  if rest and restok then restoredN = restoredN + 1 end
end
print(string.format("D4C SUMMARY pid=%s parts_ok=%d/2 restaurados=%d/2 host_heap_zero=%s",
  pid, okN, restoredN, tostring(cand[1] ~= nil and cand[1].va < CLIENT_MAX)))
