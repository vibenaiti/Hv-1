-- d4_write2.luau — D4 (v1.38): write em 2 Parts DISTINTAS, readback == escrito, com heap do cliente.
-- Read-only no cliente nao se aplica aqui: o dono autorizou write em D4/D5. Nada de WPM/contexto/hook:
-- tudo pela API da Ponte (create_instance + set_cframe), no heap do proprio cliente.
local B = hv1.bridge
local pid = tostring(hv1.pid or "?")
local ws = B.get_service("Workspace")
print(string.format("WRITE pid=%s ws=%s", pid, tostring(ws)))

local res = {}
for i, want in ipairs({ { 11, 22, 33 }, { -44, 55, 66 } }) do
  local okc, part = pcall(function() return B.create_instance("Part", ws) end)
  if not okc or not part then
    print(string.format("WRITE pid=%s part%d create=false err=%s", pid, i, tostring(part)))
    res[i] = false
  else
    local tag = tostring(part)
    local host_heap = tag:find("heap=host", 1, true) ~= nil
    local oks = pcall(function() part.CFrame = CFrame.new(want[1], want[2], want[3]) end)
    local okr, got = pcall(function() return part.CFrame end)
    -- compara os 3 componentes de posicao
    local match = false
    if okr then
      local p = got.Position
      match = math.abs(p.X - want[1]) < 0.01 and math.abs(p.Y - want[2]) < 0.01 and math.abs(p.Z - want[3]) < 0.01
    end
    print(string.format("WRITE pid=%s part%d ref=%s host_heap=%s write=%s readback=%s want=(%d,%d,%d) match=%s",
      pid, i, tag:match("0x%x+") or "?", tostring(host_heap), tostring(oks), tostring(okr),
      want[1], want[2], want[3], tostring(match)))
    res[i] = (not host_heap) and oks and okr and match
  end
end
print(string.format("D4 SUMMARY pid=%s parts_ok=%d/2 host_heap_zero=%s",
  pid, (res[1] and 1 or 0) + (res[2] and 1 or 0), tostring(res[1] and res[2])))
