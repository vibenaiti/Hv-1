-- v129_client_check.luau — checagens da Ponte aplicaveis ao CLIENTE REAL (v1.29, item 4).
--
-- Diferenca em relacao ao test_wave_inprocess.luau (bait da bancada): aquele depende do alvo de
-- bancada roteirizado (2o jogador em t+8s, linhas "TARGET NOW pos=" como fonte independente). Aqui:
-- cada leitura/servico e' testado com pcall e, quando falha, imprime o NOME do servico e o ERRO exato
-- (nunca verde). Prefixos: READ / CANAL / LATENCY.
--
-- Uso (contra o cliente vivo):  mo-rbx-host.exe --attach <pid> --run roblox/tool/baits/v129_client_check.luau
local function try(name, f)
  local ok, v = pcall(f)
  if ok then
    print(string.format("READ %s ok=true v=%s", name, tostring(v)))
  else
    print(string.format("READ %s ok=false err=%s", name, tostring(v)))
  end
  return ok, v
end

local B = hv1.bridge
print("CANAL pid=" .. tostring(hv1.execname and "up" or "?") .. " env=" .. tostring(getgenv() ~= nil))

-- 1. leitura de estado do cliente
local _, pid = try("game.PlaceId", function() return game.PlaceId end)
try("game.JobId", function() return tostring(game.JobId) end)
try("workspace.Name", function() return workspace.Name end)
try("Color3.R", function() return Color3.new(1, 0, 0).R end)

-- 2. service router pelo DataModel do cliente. ATENCAO MEDIDA (v1.29): o discriminador NAO e' um tag
-- "heap=client" (objetos do alvo saem sem tag: "Players (0x1C51A199FE0)"); o tag "heap=host" aparece
-- SO' quando o servico caiu no heap local do host -> falso verde. Criterio: ok E NAO heap=host.
local svc, svc_ok = {}, 0
for _, n in ipairs({ "Players", "Workspace", "ReplicatedStorage", "RunService" }) do
  local ok, s = pcall(function() return B.get_service(n) end)
  local txt = ok and tostring(s) or "?"
  local host_heap = txt:find("heap=host", 1, true) ~= nil
  local good = ok and not host_heap
  if good then svc_ok = svc_ok + 1 end
  svc[n] = good and s or nil
  print(string.format("READ SERVICE %s ok=%s host_heap=%s v=%s", n, tostring(good), tostring(host_heap), txt))
end
print(string.format("V129 SUMMARY servicos_no_heap_do_cliente=%d/4", svc_ok))

-- 3. event bus do cliente: conecta no PlayerAdded real e conta handlers registrados
local st0 = hv1.signal.stats()
local conn = 0
if svc.Players and svc.Players.PlayerAdded and svc.Players.PlayerAdded.Connect then
  svc.Players.PlayerAdded:Connect(function() conn = conn + 1 end)
  print("CANAL connect PlayerAdded ok=true")
else
  print("CANAL connect PlayerAdded ok=false err=Players.PlayerAdded indisponivel")
end

-- 4. latencia: evento do PROPRIO cliente se houver, senao forcer local (deterministico) para medir
--    o caminho do dispatcher (nao depende de servidor).
local st1 = hv1.signal.stats()
local f = 0
B.sig_connect("V129Probe", 1, function() f = f + 1 end)
B.fire("V129Probe")
local st2 = hv1.signal.stats()
print(string.format("LATENCY pid_note=cliente probe_invocado=%d samples_before=%d samples_after=%d max_ms=%.3f",
  f, st1.latency_samples, st2.latency_samples, st2.latency_max_ms))

-- 5. pump curto: deixa o dispatcher processar eventos reais do cliente (se houver)
for i = 1, 20 do B.pump(50) end
local st3 = hv1.signal.stats()
print(string.format("LATENCY REAL samples_total=%d max_ms=%.3f avg_ms=%.3f (eventos do cliente contados aqui)",
  st3.latency_samples, st3.latency_max_ms, st3.latency_avg_ms))
