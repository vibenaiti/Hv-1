#!/usr/bin/env bash
# removing_bench.sh — v1.21: prova de PONTA A PONTA do PlayerRemoving na BANCADA (sem servidor real).
#   a) o alvo cria Jogador2                       (PlayerAdded deve disparar)
#   b) o alvo remove Jogador2 da lista de Players (o diff deve disparar PlayerRemoving)
#   c) o handler deve ser chamado com o Name correto
# Saida grep-avel: REMBENCH ... + DEBUG_DISPATCH de cada disparo.
set -u
cd C:/Users/Administrator/work/hv-1 || exit 2
taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
sleep 1
: > /c/hv/tgt_rembench.log
( /c/hv/bridge_target.exe 1200 > /c/hv/tgt_rembench.log 2>&1 & )
sleep 0.5
PID=$(grep -o "pid=[0-9]*" /c/hv/tgt_rembench.log | head -1 | cut -d= -f2)
[ -n "$PID" ] || { echo "REMBENCH FAIL: alvo nao subiu"; exit 2; }
HV1_BRIDGE_WAIT_MS=30000 /c/hv/mo-rbx-host.exe --attach "$PID" --exec '
local B = hv1.bridge
local P = B.get_service("Players")
local pa, pr = P.PlayerAdded, P.PlayerRemoving
print("REMBENCH va_add=" .. tostring(pa and pa.__va) .. " va_rem=" .. tostring(pr and pr.__va))
print("REMBENCH prev_connects=" .. tostring(hv1.signal.stats().connects))
local addN, remN, nome = 0, 0, "?"
if pa and pa.Connect then pa:Connect(function(p) addN = addN + 1 end) end
if pr and pr.Connect then pr:Connect(function(p) remN = remN + 1; nome = (p and p.Name) or "?" end) end
print("REMBENCH pos_connects=" .. tostring(hv1.signal.stats().connects))
for i = 1, 160 do B.pump(50) end
local st = hv1.signal.stats()
print(string.format("REMBENCH add=%d rem=%d nome=%s lat_samples=%d lat_max=%.3f", addN, remN, nome, st.latency_samples, st.latency_max_ms))
' 2>&1 | grep -E "REMBENCH|DEBUG_DISPATCH|PLAYER_REMOVED|EVENT_BRIDGED|SIGNAL_CONNECT" | head -20
taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1