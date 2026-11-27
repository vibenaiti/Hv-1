-- v131_client_profile.luau — perfil CLIENTE do verify-bridge (v1.31 D3).
--
-- Subconjunto explicito, nada herdado do roteiro da bancada (sem TARGET NOW, sem 2o jogador em t+late):
--   1. 4 servicos no heap do alvo (criterio: ok E NAO heap=host)
--   2. CFrame escrito e RELIDO numa Part criada PELO BAIT
--   3. latencia com origem = evento do ALVO (ChildAdded disparado pela criacao), nao o forcer local
-- Saida: linhas SERVICE/CFRAME/LATENCY com pid + um resumo V131 CLIENTPROF que o gate assere.
local pid = tostring(hv1.pid or "?")
local B = hv1.bridge

-- 1. servicos
local svc, svok = {}, 0
for _, n in ipairs({ "Players", "Workspace", "ReplicatedStorage", "RunService" }) do
  local ok, s = pcall(function() return B.get_service(n) end)
  local txt = ok and tostring(s) or "?"
  local hostheap = txt:find("heap=host", 1, true) ~= nil
  local good = ok and not hostheap
  if good then svok = svok + 1 end
  svc[n] = good and s or nil
  print(string.format("SERVICE pid=%s name=%s ok=%s host_heap=%s v=%s", pid, n, tostring(good), tostring(hostheap), txt))
end

-- 2. CFrame numa Part criada pelo bait (heap do host: exercita escrita/leitura dos 12 floats).
-- MEDIDO (v1.31): B.create_instance cria no heap do HOST ("INSTANCE_CREATED ... heap=host"), entao
-- criar Part NAO gera evento do alvo (childadded=0). A latencia tem de vir de evento emitido PELO ALVO.
local ws = svc.Workspace
local created, wok, rok, val = false, false, false, "?"
local okc, part = pcall(function() return B.create_instance("Part", ws) end)
if okc and part then
  created = true
  local okw = pcall(function() part.CFrame = CFrame.new(0, 100, 0) end)
  wok = okw
  local okr, got = pcall(function() return part.CFrame end)
  rok = okr
  val = tostring(got)
end
print(string.format("CFRAME pid=%s created=%s write=%s readback=%s value=%s",
  pid, tostring(created), tostring(wok), tostring(rok), val))

-- 3. evento do ALVO como origem da latencia: o bait so' observa, nao fabrica o evento.
local pad, cad = 0, 0
if svc.Players and svc.Players.PlayerAdded and svc.Players.PlayerAdded.Connect then
  svc.Players.PlayerAdded:Connect(function() pad = pad + 1 end)
end
if ws and ws.ChildAdded and ws.ChildAdded.Connect then
  ws.ChildAdded:Connect(function() cad = cad + 1 end)
end
local st0 = hv1.signal.stats()
local waited = 0
for i = 1, 160 do                                   -- ate' 8 s: janela para o alvo emitir
  B.pump(50)
  waited = waited + 50
  if pad + cad > 0 then break end
end
local st1 = hv1.signal.stats()
print(string.format("LATENCY pid=%s origin=client_event playeradded=%d childadded=%d waited_ms=%d samples_before=%d samples_after=%d delta_ms=%.3f",
  pid, pad, cad, waited, st0.latency_samples, st1.latency_samples, st1.latency_max_ms))
print(string.format("V131 CLIENTPROF pid=%s services=%d/4 cframe=%s readback=%s events=%d latency_samples=%d delta_ms=%.3f",
  pid, svok, tostring(wok), tostring(rok), pad + cad, st1.latency_samples, st1.latency_max_ms))