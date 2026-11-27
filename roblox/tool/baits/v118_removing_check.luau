-- v118_removing_check.luau — v1.18: PlayerRemoving por DIFF da lista de Players.
-- No heap do host o proprio script controla a arvore: cria um Player sob Players (o tick ve' como
-- PlayerAdded), destroi o slot (o jogador "sai") e o diff deve disparar PlayerRemoving.
local B = hv1.bridge
B.install_factory()
local P = B.get_service("Players")
local removidos = {}
local h = nil
if P and P.PlayerRemoving then
    h = syn.connect(P.PlayerRemoving, function(p) removidos[#removidos + 1] = (p and p.Name) or "?" end)
    print("V118REM proxy=" .. tostring(P.PlayerRemoving ~= nil) .. " handle=" .. tostring(h ~= nil))
end

local p = B.create_instance("Player", P)
p.Name = "SaiDaqui"
for i = 1, 8 do B.pump() end                     -- o tick registra o Player (g_seen)
print("V118REM entrou=" .. tostring(#removidos == 0))

p:Destroy()                                       -- o jogador "sai" da lista
for i = 1, 8 do B.pump() end
print("V118REM removidos=" .. #removidos .. " nome=" .. tostring(removidos[1]))
local st = B.signal.stats()
print(string.format("V118REM lat_samples=%d lat_max_ms=%.3f lat_avg_ms=%.3f",
      st.latency_samples, st.latency_max_ms, st.latency_avg_ms))
print("V118REM log_latency=" .. tostring(#removidos >= 1))
