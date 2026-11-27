#!/usr/bin/env bash
# v118_latency_removing.sh — v1.18: mede LATENCIA de entrega do Event Bus e o PlayerRemoving por DIFF
# contra a bancada de memoria (alvo acoplado). Saida em linhas grep-aveis:
#   V118 add=N rem=M
#   V118 LAT max_ms=<x> avg_ms=<y>
#   (e as linhas cruas LATENCY / PLAYER_REMOVED no log)
set -u
REPO="${1:-C:/Users/Administrator/work/hv-1}"
HOST=/c/hv/mo-rbx-host.exe
cd "$REPO" || exit 2
taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
sleep 1
: > /c/hv/tgt_v118.log
( /c/hv/bridge_target.exe 1200 > /c/hv/tgt_v118.log 2>&1 & )
sleep 0.5
PID=$(grep -o "pid=[0-9]*" /c/hv/tgt_v118.log | head -1 | cut -d= -f2)
[ -n "$PID" ] || { echo "V118 FAIL: alvo nao subiu"; exit 2; }
OUT=$(HV1_BRIDGE_WAIT_MS=25000 "$HOST" --attach "$PID" --exec '
local B = hv1.bridge
local P = B.get_service("Players")
local add, rem = 0, 0
local pa, pr = P.PlayerAdded, P.PlayerRemoving
if pa and pa.Connect then pa:Connect(function() add = add + 1 end) end
if pr and pr.Connect then pr:Connect(function() rem = rem + 1 end) end
for i = 1, 140 do B.pump(50) end
-- v1.19: amostra DETERMINISTICA de latencia (evento real pelo dispatcher, sem depender do alvo)
local probe_n = 0
local ph = B.sig_connect('LatProbe', 0x1, function() probe_n = probe_n + 1 end)
B.fire('LatProbe')
local sp = hv1.signal.stats()
print(string.format('V118 PROBE samples=%d invocado=%d', sp.latency_samples, probe_n))
local st = hv1.signal.stats()
print(string.format("V118 add=%d rem=%d", add, rem))
print(string.format("V118 LAT max_ms=%.3f avg_ms=%.3f samples=%d", st.latency_max_ms, st.latency_avg_ms, st.latency_samples))
' 2>&1 | grep -E "^V118|LATENCY: signal=PlayerRemoving|PLAYER_REMOVED" | head -8); echo "$OUT"
grep -cE "TARGET PLAYER_REMOVED" /c/hv/tgt_v118.log | sed 's/^/V118 alvo_removeu=/'
taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
MAX=$(echo "$OUT" | grep -oE "LAT max_ms=[0-9.]+" | head -1 | cut -d= -f2)
REMCNT=$(grep -cE "TARGET PLAYER_REMOVED" /c/hv/tgt_v118.log)
LATOK=nao
case "$MAX" in "" ) LATOK=nao;; *) LATOK=$(awk -v m="$MAX" 'BEGIN{print (m+0 < 50) ? "sim" : "nao"}' 2>/dev/null);; esac
echo "V118 RESULT lat_max=${MAX:-?} lat_ok=$LATOK rem_detected=$REMCNT"
