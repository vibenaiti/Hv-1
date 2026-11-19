#!/usr/bin/env bash
# verify-bridge.sh — gate do hv-1 v1.9 ("Ponte de Execucao In-Process"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-bridge.sh [--no-build]
#
# Cobre, com medicao:
#   1. Build do host (com o modulo bridge) e do ALVO DE BANCADA.
#   2. Regressao dos gates anteriores (selftest 89/0, manifesto, porta de falha do Instance.new).
#   3. Ace (test_wave_inprocess.luau) SEM canal: as quatro arestas sobre o heap do host.
#   4. Ace COM canal UM contra OUTRO PROCESSO (bridge_target.exe, mesma tabela de offsets do cliente):
#      Service Router no DataModel dele, CFrame escrito na memoria dele e Event Bus de um jogador novo.
#      Prova independente: o proprio alvo relata a posicao depois da escrita da Ponte.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
HOST="$HV/mo-rbx-host.exe"
TARGET="$HV/bridge_target.exe"
ACE=roblox/tool/baits/test_wave_inprocess.luau
OFF_LOG=${OFF_LOG:-C:/hv/bridge_offline.log}
LIVE_LOG=${LIVE_LOG:-C:/hv/bridge_live.log}
TGT_LOG=${TGT_LOG:-C:/hv/bridge_target.log}
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }

# v1.31 D3: dois perfis explicitos. bench = 34 checks (default, comportamento historico).
# client = subconjunto declarado, SEM nada herdado do roteiro da bancada (nao existe TARGET NOW nem
# 2o jogador em t+late, logo nao ha' como virar SKIP silencioso nem verde por omissao).
PROFILE=bench
case " $* " in *" --profile client "*) PROFILE=client;; esac
[ -n "${HV_BRIDGE_PROFILE:-}" ] && PROFILE="$HV_BRIDGE_PROFILE"

if [ "${1:-}" = "--no-build" ] || [ "${1:-}" = "--profile" ] || [ "${2:-}" = "--no-build" ]; then :; else
  echo "== 1. build (host + alvo de bancada) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-bridge-target.bat" 2>&1); RC=$?
  ck "build-bridge-target exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-bridge-target BUILD-OK" $? 0
fi
[ -x "$HOST" ]   || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$TARGET" ] || { echo "FATAL: $TARGET ausente"; exit 2; }

# ------------------------------------------------------------------ perfil CLIENT (v1.31 D3)
if [ "$PROFILE" = "client" ]; then
  echo "== perfil CLIENT: 6 checks (alvo vivo, canal UM, 4/4 servicos sem heap=host, CFrame+readback, latencia) =="
  TPID=${HV_BRIDGE_TARGET_PID:-}
  echo "    alvo externo pid=${TPID:-AUSENTE} (sem spawn, sem kill)"
  ck "alvo externo vivo" "$(tasklist.exe /fi "pid eq ${TPID:-0}" /fo csv /nh 2>/dev/null | grep -c "${TPID:-0}")" 1
  "$HOST" --attach "$TPID" --run roblox/tool/baits/v131_client_profile.luau > "$LIVE_LOG.client" 2>&1
  grep -q "attach-UM pid=$TPID" "$LIVE_LOG.client";                    ck "client: canal UM no pid do alvo" $? 0
  grep -qE "V131 CLIENTPROF pid=[0-9]+ services=4/4" "$LIVE_LOG.client"; ck "client: 4/4 servicos no heap do alvo (sem heap=host)" $? 0
  grep -qE "V131 CLIENTPROF .*cframe=true readback=true" "$LIVE_LOG.client"; ck "client: CFrame escrito e relido em Part criada pelo bait" $? 0
  LS=$(grep -oE "latency_samples=[0-9]+" "$LIVE_LOG.client" | tail -1 | cut -d= -f2)
  ck "client: latency_samples >= 1" "$([ "${LS:-0}" -ge 1 ] 2>/dev/null && echo sim || echo nao)" sim
  LM=$(grep -oE "delta_ms=[0-9.]+" "$LIVE_LOG.client" | tail -1 | cut -d= -f2)
  ck "client: delta_ms > 0 (origem = evento do alvo)" "$(awk -v v="${LM:-0}" 'BEGIN{print (v>0)?"sim":"nao"}')" sim
  echo
  echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
  [ "$FAIL" -eq 0 ]
  exit $?
fi

# ------------------------------------------------------------------ 2. regressao
echo "== 2. regressao dos gates anteriores =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0 (v1.7 nao regride)" $? 0
"$HOST" --status 2>&1 | grep -q "^bridge"; ck "manifesto lista o bridge" $? 0
ck "bridge declara 17 funcoes" "$("$HOST" --status 2>&1 | grep -c '^bridge.*17 funcs')" 1
ck "manifesto do adapter intacto" "$("$HOST" --status 2>&1 | grep -c '^adapter')" 1

# A porta de falha do Instance.new e' contrato MEDIDO do v1.8 (o cliente nao aceita criacao de
# instancia). A Ponte nao pode ter mudado isso por padrao: o sequestro e' opt-in.
FP=$("$HOST" --exec '
local ok, err = pcall(function() return Instance.new("ScreenGui") end)
print("FAILPORT ok=" .. tostring(ok) .. " err=" .. tostring(err))
' 2>&1)
echo "$FP" | grep -q "FAILPORT ok=false"; ck "Instance.new segue porta de falha (padrao)" $? 0
echo "$FP" | grep -q "in-process"; ck "porta de falha nomeia a causa" $? 0

# fail-closed: alvo invalido nao pode virar "escrita silenciosa"
BV=$("$HOST" --exec '
local ok, err = pcall(function() return hv1.bridge.set_cframe(nil, 0, 0, 0) end)
print("BADTARGET ok=" .. tostring(ok))
' 2>&1)
echo "$BV" | grep -q "BADTARGET ok=false"; ck "set_cframe fail-closed com alvo invalido" $? 0

# ------------------------------------------------------------------ 3. Ace SEM canal
echo "== 3. Ace v1.9 SEM canal (heap do host) =="
"$HOST" --run "$ACE" > "$OFF_LOG" 2>&1
DONE=$(grep -o 'ACE DONE pass=[0-9]* fail=[0-9]*' "$OFF_LOG" | head -1)
ck "offline: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "offline: pass >= 20" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 20 ] 2>/dev/null && echo sim)" sim
grep -q "FACTORY_INSTALLED" "$OFF_LOG";                        ck "offline: factory instalado (opt-in)" $? 0
grep -qE "INSTANCE_CREATED: class=ScreenGui, remote_ref=0x[0-9A-F]+, parent_ref=0x" "$OFF_LOG"; ck "offline: INSTANCE_CREATED com remote_ref+parent_ref" $? 0
grep -q "heap=host" "$OFF_LOG";                                ck "offline: contraparte declarada no heap do host" $? 0
grep -q "INSTANCE_REPARENTED" "$OFF_LOG";                      ck "offline: escrita de Parent (re-parenteio)" $? 0
grep -qE "SERVICE_RESOLVED: name=Players, remote_ref=0x[0-9A-F]+, cached=0 \(heap=host\)" "$OFF_LOG"; ck "offline: SERVICE_RESOLVED (miss)" $? 0
grep -qE "SERVICE_RESOLVED: name=Players, remote_ref=0x[0-9A-F]+, cached=1" "$OFF_LOG";               ck "offline: SERVICE_RESOLVED (cache)" $? 0
grep -qE "CFRAME_BRIDGE: target=0,100,0, remote_ref=0x[0-9A-F]+, write_ok=true \(mode=host, 12 floats, readback=ok\)" "$OFF_LOG"; ck "offline: CFRAME_BRIDGE write_ok+readback" $? 0
grep -q "16 floats" "$OFF_LOG"; ck "offline: NAO escreve 16 floats (layout real = 12)" "$(grep -c '16 floats' "$OFF_LOG")" 0
grep -q "readback_fail=0" "$OFF_LOG";                          ck "offline: nenhuma falha de readback" $? 0
grep -q "EVENT_BRIDGED: signal=PlayerAdded, src=0x[0-9A-F]*, payload=instance, handler_invoked=true" "$OFF_LOG"; ck "offline: EVENT_BRIDGED com handler" $? 0
# invariante do briefing: nenhum objeto na VM sem contraparte no heap
STATS=$(grep -o 'ACE STATS created=[0-9]* slots=[0-9]*' "$OFF_LOG" | head -1)
CRE=$(echo "$STATS" | sed -n 's/.*created=\([0-9]*\).*/\1/p')
SLO=$(echo "$STATS" | sed -n 's/.*slots=\([0-9]*\).*/\1/p')
ck "offline: created == slots (1 slot por objeto)" "$([ -n "$CRE" ] && [ "$CRE" = "$SLO" ] && echo igual)" igual
grep -q "ACE MODE live=false" "$OFF_LOG";                      ck "offline: ace declara modo host" $? 0

# ------------------------------------------------------------------ 4. Ace COM canal (outro processo)
# v1.30: HV_BRIDGE_TARGET_PID=<pid> aponta a suite para um alvo que o CALLER ja' subiu (ex.: o cliente
# vivo). Nesse modo ela nao sobe nem mata o alvo de bancada; TGT_LOG deve apontar para o log desse alvo.
# Default (variavel ausente): comportamento byte a byte igual ao de antes.
echo "== 4. Ace v1.9 com canal UM contra o alvo de bancada =="
EXT_PID=${HV_BRIDGE_TARGET_PID:-}
if [ -n "$EXT_PID" ]; then
  echo "    ALVO EXTERNO pid=$EXT_PID (sem spawn, sem kill; log=$TGT_LOG)"
  TPID=$EXT_PID
  ck "alvo externo vivo" "$(tasklist.exe /fi "pid eq $TPID" /fo csv /nh 2>/dev/null | grep -c "$TPID")" 1
else
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
: > "$TGT_LOG"
# o alvo acrescenta um 2o jogador 8 s depois do start: o Event Bus tem de traduzir ISSO.
( "$TARGET" 8000 > "$TGT_LOG" 2>&1 & )
W=0
until grep -q 'TARGET BEFORE' "$TGT_LOG" 2>/dev/null || [ "$W" -ge 100 ]; do W=$((W+1)); sleep 0.05; done
TPID=$(grep -o 'pid=[0-9]*' "$TGT_LOG" | head -1 | cut -d= -f2)
ck "alvo de bancada subiu" "$([ -n "${TPID:-}" ] && echo sim)" sim
fi

"$HOST" --attach "$TPID" --run "$ACE" > "$LIVE_LOG" 2>&1
LDONE=$(grep -o 'ACE DONE pass=[0-9]* fail=[0-9]*' "$LIVE_LOG" | head -1)
ck "live: fail == 0" "$(echo "$LDONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "live: pass >= 20" "$([ "$(echo "$LDONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 20 ] 2>/dev/null && echo sim)" sim
grep -q "attach-UM pid=$TPID" "$LIVE_LOG";                     ck "live: canal UM aberto no alvo" $? 0
grep -qE "SERVICE_RESOLVED: name=Players, remote_ref=0x[0-9A-F]+, cached=0 \(heap=client\)" "$LIVE_LOG"; ck "live: Service Router no DataModel do alvo" $? 0
# v1.30: regra explicita de aceite — NENHUM servico pode cair no heap do host. O bait v129 roda os 4
# servicos no DataModel do alvo e resume "servicos_no_heap_do_cliente=N/4"; aqui o criterio e' 4.
"$HOST" --attach "$TPID" --run roblox/tool/baits/v129_client_check.luau > "$LIVE_LOG.bait" 2>&1
BH=$(grep -o 'V129 SUMMARY servicos_no_heap_do_cliente=[0-9]*' "$LIVE_LOG.bait" | sed 's/.*=//' | head -1)
ck "live: 4/4 servicos no heap do alvo (regra: nenhum heap=host)" "${BH:-0}" 4
grep -q "ACE MODE live=true" "$LIVE_LOG";                      ck "live: ace confirma modo cliente" $? 0
grep -qE "CFRAME_BRIDGE: target=0,100,0, remote_ref=0x[0-9A-F]+, write_ok=true \(mode=client, 12 floats, readback=ok\)" "$LIVE_LOG"; ck "live: CFrame escrito na memoria do alvo" $? 0
grep -q "EVENT_BRIDGED: signal=PlayerAdded, src=0x[0-9A-F]*, payload=instance, handler_invoked=true" "$LIVE_LOG"; ck "live: evento do alvo traduzido" $? 0
# o handler recebeu EXATAMENTE o objeto que o alvo criou: a VA do payload tem de bater com a do alvo
TREF=$(grep -o 'PLAYER_ADDED name=Jogador2 ref=0x[0-9A-F]*' "$TGT_LOG" | sed 's/.*ref=//')
LREF=$(grep -o 'ACE EVENT got=1 mode=live payload=Jogador2 (0x[0-9A-F]*)' "$LIVE_LOG" | sed 's/.*(//; s/)//')
ck "live: payload do handler == objeto criado pelo alvo" "$LREF" "$TREF"
# ---- prova INDEPENDENTE: o proprio alvo relata o que esta' na memoria dele ----
sleep 2
grep -q "TARGET PLAYER_ADDED name=Jogador2" "$TGT_LOG";        ck "alvo: acrescentou o 2o jogador (fonte do evento)" $? 0
NOW_WRITTEN=$(grep -c 'TARGET NOW pos=0.00,100.00,0.00' "$TGT_LOG")
NOW_ORIG=$(grep -c 'TARGET NOW pos=12.00,3.00,-7.00' "$TGT_LOG")
ck "alvo: relata a posicao escrita pela Ponte (>=1 leitura)" "$([ "$NOW_WRITTEN" -ge 1 ] && echo sim)" sim
ck "alvo: nenhuma leitura posterior na posicao original" "$NOW_ORIG" 0
echo "    alvo: leituras na posicao escrita=$NOW_WRITTEN, na original=$NOW_ORIG"
[ -z "$EXT_PID" ] && MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
