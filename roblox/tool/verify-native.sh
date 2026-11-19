#!/usr/bin/env bash
# verify-native.sh — gate do hv-1 v1.12 ("Native Injection"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-native.sh [--no-build]
#
# Cobre, com medicao:
#   1. Injector (Remote Thread): OpenProcess(PROCESS_ALL_ACCESS) -> VirtualAllocEx ->
#      WriteProcessMemory -> CreateRemoteThread(LoadLibraryA) -> Toolhelp32Snapshot. O log do pedido
#      (INJECT_OK: module=..., remote_base=0x..., thread_id=..., loaded=true) e' asserido, e o modulo
#      tem de aparecer no `tasklist /m` do alvo.
#   2. Lua_State Hijack / Tick Hook: o modulo descobre o DataModel DENTRO do processo
#      (`dm_ok=1`), cria a VM do hv-1 ali e hooka o tick do hospedeiro — o contador de ticks prova que
#      o pump da Ponte rodou DENTRO do loop de render do alvo.
#   3. UI + CFrame in-process: o Ace nativo (test_wave_native.luau) roda pela VM de dentro, resolve o
#      Players/LocalPlayer/HumanoidRootPart do HOSPEDEIRO, cria a HUD e mantem o CFrame Lock.
#      Provas INDEPENDENTES: (a) o proprio alvo relata a posicao; (b) a memoria do objeto criado e'
#      legivel de FORA com hv_mem (o slot do hv-1 vive no espaco de memoria do alvo).
#   4. Cliente protegido: o caminho contra o RobloxPlayerBeta e' fail-closed e documentado
#      (ERROR_PROTECTED_TARGET), nao silencioso.
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
TARGET="$HV/bridge_target.exe"
DLL="$HV/hv1_native.dll"
ACE=roblox/tool/baits/test_wave_native.luau
NDIR="$HV/native"
LOG="$NDIR/target.log"
PASS=0; FAIL=0; SKIP=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (hv_dr + modulo nativo + alvo de bancada) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-hvdr.bat" 2>&1); RC=$?
  ck "build-hvdr exit (injector)" "$RC" 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-native.bat" 2>&1); RC=$?
  ck "build-native exit (hv1_native.dll)" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-native BUILD-OK" $? 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-bridge-target.bat" 2>&1); RC=$?
  ck "build-bridge-target exit" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -f "$DLL" ]  || { echo "FATAL: $DLL ausente"; exit 2; }

# ------------------------------------------------------------------ 2. regressao
echo "== 2. regressao dos gates anteriores =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
ck "host e driver na MESMA versao" "$("$HOST" --version)" "HV-2 $(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)"
ck "driver reporta a versao do produto" "$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --version)" "hv_dr $(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)"
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.9 (ponte) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  B9=$(bash roblox/tool/verify-bridge.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.9 segue verde" "$(echo "$B9" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi
if [ -n "${HV_CANONICAL:-}" ]; then
  sk "gate v1.10 (orquestrador) segue verde (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"
else
  BM=$(bash roblox/tool/verify-master.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)
  ck "gate v1.10 segue verde" "$(echo "$BM" | sed -n 's/.*, \([0-9]*\) fail.*/\1/p')" 0
fi

# ------------------------------------------------------------------ 3. injector + modulo nativo
echo "== 3. Injecao nativa no hospedeiro de bancada =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1
rm -rf "$NDIR"; mkdir -p "$NDIR"
( "$TARGET" 0 "C:/hv/native" > "$LOG" 2>&1 & )
W=0
until grep -q RENDERLOOP "$LOG" 2>/dev/null || [ "$W" -ge 100 ]; do W=$((W+1)); sleep 0.1; done
TPID=$(grep -o 'pid=[0-9]*' "$LOG" | head -1 | cut -d= -f2)
ck "alvo de bancada subiu" "$([ -n "${TPID:-}" ] && echo sim)" sim
grep -q "TARGET RENDERLOOP addr=0x" "$LOG"; ck "alvo publicou o endereco do tick" $? 0

OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --inject "$TPID" 2>&1)
echo "$OUT" | grep -qE "INJECT_OK: module=hv1_native.dll, remote_base=0x[0-9A-F]+, thread_id=[0-9]+, loaded=true"; ck "INJECT_OK (module/remote_base/thread_id/loaded)" $? 0
echo "    $(echo "$OUT" | grep -o 'INJECT_OK.*' | cut -c1-120)"
ck "modulo visivel no tasklist /m" "$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /m /fi "pid eq $TPID" /fo csv /nh 2>/dev/null | tr ',' '\n' | grep -c -i 'hv1_native.dll')" 1

sleep 2
grep -q "^hooked=1" "$NDIR/dll_proof.txt"; ck "tick hook armado no loop do alvo" $? 0
grep -q "^vm=1" "$NDIR/dll_proof.txt";     ck "VM do hv-1 criada DENTRO do processo" $? 0
grep -q "^dm_ok=1" "$NDIR/dll_proof.txt";  ck "DataModel descoberto in-process (dm_ok=1)" $? 0
grep -qE "^hv1_version=[0-9.]+ native" "$NDIR/dll_proof.txt"; ck "hv1.version assinada como native" $? 0
T0=$(sed -n 's/^ticks=\([0-9]*\)/\1/p' "$NDIR/dll_proof.txt" | head -1)
ck "ticks do hook (> 0 no loop do alvo)" "$([ "${T0:-0}" -gt 0 ] 2>/dev/null && echo sim)" sim
echo "    $(grep -E '^(ticks|frames|hooked|dm_ok|hv1_version)=' "$NDIR/dll_proof.txt" | tr '\n' ' ')"

# ------------------------------------------------------------------ 4. Ace nativo (UI + CFrame in-process)
echo "== 4. Ace nativo (test_wave_native.luau) pela VM de dentro =="
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --inject "$TPID" --run "$ACE" 2>&1)
echo "$OUT" | grep -q "NATIVE_RUN_OK"; ck "drop box devolveu a saida da VM in-process" $? 0
DROP="$NDIR/drop.out"
grep -q "^DROP-RESULT rc=0" "$DROP"; ck "script rodou dentro (rc=0)" $? 0
DONE=$(grep -o 'NAT DONE pass=[0-9]* fail=[0-9]*' "$DROP" | head -1)
ck "ace nativo: fail == 0" "$(echo "$DONE" | sed -n 's/.*fail=\([0-9]*\).*/\1/p')" 0
ck "ace nativo: pass >= 15" "$([ "$(echo "$DONE" | sed -n 's/.*pass=\([0-9]*\).*/\1/p')" -ge 15 ] 2>/dev/null && echo sim)" sim
grep -qE "NAT HV1 version=[0-9.]+ native pid=[0-9]+ dm=0x[0-9A-F]+" "$DROP"; ck "hv1 disponivel na VM do alvo" $? 0
grep -q "NAT PASS game.service_players" "$DROP";  ck "Players resolvido no DataModel do alvo" $? 0
grep -q "NAT PASS game.localplayer" "$DROP";      ck "LocalPlayer do alvo acessado" $? 0
grep -q "NAT PASS cframe.alvo_atingido" "$DROP";  ck "CFrame Lock levou o HRP ao alvo" $? 0
grep -q "NAT PASS hud.telemetria_escrita" "$DROP"; ck "HUD com a telemetria escrita" $? 0
ACT=$(grep -o 'pump_ms=[0-9.]*' "$DROP" | head -1 | cut -d= -f2)
ck "latencia do pump in-process < 5 ms" "$(awk -v a="${ACT:-99}" 'BEGIN{exit !(a>0 && a<5)}' && echo sim)" sim

# ---- prova INDEPENDENTE 1: o proprio alvo relata a posicao escrita DENTRO dele ----
sleep 1
NOW=$(grep -c 'TARGET NOW pos=0.00,100.00,0.00' "$LOG")
ck "alvo relata a posicao escrita pela VM de dentro (>=1)" "$([ "${NOW:-0}" -ge 1 ] && echo sim)" sim
ck "alvo nao ficou na posicao original" "$(grep -c 'TARGET NOW pos=12.00,3.00,-7.00' "$LOG")" 0

# ---- prova INDEPENDENTE 2: o objeto criado pela VM vive na memoria do ALVO (leitura de fora) ----
SG=$(grep -o 'ScreenGui, 0x[0-9A-F]*' "$DROP" | grep -o '0x[0-9A-F]*' | head -1)
ck "ace reportou o endereco do ScreenGui" "$([ -n "${SG:-}" ] && echo sim)" sim
HEX=$(MSYS2_ARG_CONV_EXCL='*' "$HV/hv_mem.exe" read "$TPID" "$SG" 8 2>/dev/null | grep -o '"hex":"[0-9a-f]*"' | cut -d'"' -f4)
ck "magic BR_MAGIC (HVRB) na memoria do alvo, lida de FORA" "${HEX:0:8}" "56485242"
echo "    objeto do hv-1 em $SG -> $HEX (magic + live + enabled/visible)"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM bridge_target.exe >/dev/null 2>&1

# ------------------------------------------------------------------ 5. cliente protegido (fail-closed)
echo "== 5. RobloxPlayerBeta: caminho fail-closed (medido) =="
RPID=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /fi "imagename eq RobloxPlayerBeta.exe" /fo csv /nh 2>/dev/null | head -1 | cut -d'"' -f4)
if [ -n "${RPID:-}" ] && [ "$RPID" != "INFO: No tasks are running which match the specified criteria." ]; then
  MSYS2_ARG_CONV_EXCL='*' "$HVDR" "$RPID" --run "$ACE" --module RobloxPlayerBeta.exe --out "C:/hv/native/refused.json" >/dev/null 2>&1
  ck "cliente protegido: recusa com exit 3" "$?" 3
  ck "cliente protegido: opened_handle=false (nao tocou o alvo)" \
     "$("C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe" -c "import json;d=json.load(open(r'C:/hv/native/refused.json'));print(d['error'],d['opened_handle'])" 2>&1)" \
     "ERROR_PROTECTED_TARGET False"
else
  sk "sem RobloxPlayerBeta vivo: recusa do alvo protegido nao roda (medido antes: ERROR_PROTECTED_TARGET)"
fi

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]
