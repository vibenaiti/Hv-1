-- d4_existing2.luau — D4 (v1.39): CFrame em 2 Parts que JA' EXISTEM no place.
--
-- Diferenca para o d4_write2.luau (v1.38, REPROVADO): aquele usava B.create_instance, que ALOCA o objeto
-- no heap do host -> host_heap=true -> host_heap_zero=false. O criterio do dono ("zero heap=host") nao
-- era testavel assim.
--
-- Aqui NAO se cria nada: o caminho e' Workspace vivo (get_service) -> GetChildren() -> Parts do place ->
-- B.set_cframe(part_viva, x, y, z). O set_cframe da Ponte escreve em OFF_PART_PRIM (+rot/+pos) do
-- CLIENTE e faz o readback dos 12 floats DENTRO da mesma chamada (so' devolve true se igual).
--
-- Classificacao de heap e' MEDIDA, nao rotulo: o heap do cliente mede 0x0000_0276_xxxxxxxx (< 2^44) e o
-- do host 0x0000_7FF7_xxxxxxxx (> 2^44) nesta maquina. O bait imprime o ref do Workspace (que o Service
-- Router resolveu no DataModel do cliente) e o dos Parts, com a banda de cada um.
local B = hv1.bridge
-- v1.39: com --attach o pid que interessa e' o do ALVO. `hv1.target_pid` (novo) = pid anexado;
-- `hv1.pid` = este host. Toda linha de medida sai com o pid do ALVO e o host fica declarado no header.
local pid = tostring(hv1.target_pid or hv1.pid or "?")
local hostpid = tostring(hv1.pid or "?")
print(string.format("D4 HDR host_pid=%s target_pid=%s alvo_anexado=%s", hostpid, pid,
  tostring(hv1.target_pid ~= nil and hv1.target_pid ~= hv1.pid)))
local CLIENT_MAX = 2 ^ 44

local function refof(o)
  local t = tostring(o)
  local h = t:match("0x(%x+)")
  return h and tonumber(h, 16) or nil, t
end

local ws = B.get_service("Workspace")
local wsref, wstxt = refof(ws)
print(string.format("D4 pid=%s ws=%s ref=0x%s banda=%s (limite_client=0x%X)", pid, wstxt,
  wsref and string.format("%X", wsref) or "?", (wsref and wsref < CLIENT_MAX) and "client" or "host", CLIENT_MAX))

-- coleta Parts EXISTENTES (ate' 6 candidatos, profundidade 3). Nada e' criado.
local cand, seen = {}, {}
local function take(inst, depth)
  if #cand >= 6 or depth > 3 then return end
  local ok, kids = pcall(function() return inst:GetChildren() end)
  if not ok or not kids then return end
  for _, k in ipairs(kids) do
    if #cand >= 6 then return end
    local cls = k.ClassName
    local va = refof(k)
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
print(string.format("D4 pid=%s candidatos_existentes=%d", pid, #cand))

local want = { { 11, 22, 33 }, { -44, 55, 66 } }
local done, res = 0, {}
for i = 1, #cand do
  if done >= 2 then break end
  local c = cand[i]
  local w = want[done + 1]
  local okw = B.set_cframe(c.o, w[1], w[2], w[3])        -- write + readback interno (12 floats)
  local cf = B.get_cframe(c.o)                           -- 2a leitura, independente do retorno
  local got = "nil"
  if cf then got = tostring(cf) end
  local host_heap = (c.va >= CLIENT_MAX)
  local match = false
  if got ~= "nil" then
    local nums = {}
    for n in got:gmatch("-?%d+%.?%d*") do nums[#nums + 1] = tonumber(n) end
    for k = 1, #nums do
      if math.abs(nums[k] - w[1]) < 0.01 then match = true end
    end
  end
  print(string.format("D4 pid=%s part%d class=%s ref=0x%X banda=%s host_heap=%s write=%s readback=%s want=(%d,%d,%d) match=%s cf=%s",
    pid, done + 1, c.cls, c.va, host_heap and "host" or "client", tostring(host_heap),
    tostring(okw), tostring(cf ~= nil), w[1], w[2], w[3], tostring(match), got))
  if okw and c.va < CLIENT_MAX then
    done = done + 1
    res[done] = { va = c.va, cls = c.cls, want = w, match = match, readback = okw }
  end
end

local okN, zero = 0, true
for i = 1, 2 do if res[i] and res[i].readback and res[i].match then okN = okN + 1 end end
for i = 1, 2 do if not res[i] or res[i].va >= CLIENT_MAX then zero = false end end
print(string.format("D4 SUMMARY pid=%s parts_ok=%d/2 host_heap_zero=%s (workspace_band=%s)",
  pid, okN, tostring(zero), (wsref and wsref < CLIENT_MAX) and "client" or "host"))
