#!/usr/bin/env bash
# v123_bench.sh — bancada DETERMINISTICA do v1.23 (itens A/B/C/D da spec), sem cliente real.
#
#   bash roblox/tool/v123_bench.sh [--no-build]
#
# Mede, com numero em cada assercao:
#   1. resolver de exports (B)      : PEB_LDR walk + IMAGE_EXPORT_DIRECTORY x GetProcAddress
#   2. CONTEXT (A)                  : escrita integral com Rip trocado -> readback exato
#   3. Win32k (A)                   : NtUserMessageCall(0x04D3) NAO executa o stub (com controle POSITIVO)
#   4. execucao remota de 56 B      : stub no alvo -> NtSetEvent -> evento sinalizado
#   5. Event Forcer + latencia (D)  : sig_connect/fire local -> handler invocado, delta_ms > 0
#   6. PlayerRemoving (C)           : add>=1, rem==1, nome==Jogador2, lat_samples>0
#
# Isolamento de ambiente (C.1/C.2): RB / HV_PATH / HV1_BRIDGE_WAIT_MS vem de env; se vazios, de um
# JSON de configuracao; se o JSON tambem faltar, dos defaults. O subprocesso e' sempre iniciado por
# `env VAR=...` (nao herda meia-configuracao do shell).
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
CFG=${HV_BENCH_CONFIG:-$HV/hv_bench_config.json}
jget() { sed -n 's/.*"'"$1"'"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$CFG" 2>/dev/null | head -1; }
jnum() { sed -n 's/.*"'"$1"'"[[:space:]]*:[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$CFG" 2>/dev/null | head -1; }

# ---- C.1/C.2: env -> JSON -> default ----
RB=${RB:-$(jget rb_path)}
HV_PATH=${HV_PATH:-$(jget hv_path)}
WAIT=${HV1_BRIDGE_WAIT_MS:-$(jnum bridge_wait_ms)}
RB=${RB:-$HV/mo-rbx-host.exe}
HV_PATH=${HV_PATH:-$HV}
WAIT=${WAIT:-30000}
INJ="$HV_PATH/injector_apc.exe"
BENCH="$HV_PATH/win32k_bench.exe"
echo "V123BENCH config rb=$RB hv_path=$HV_PATH wait_ms=$WAIT cfg=$CFG ($([ -f "$CFG" ] && echo presente || echo ausente))"

PASS=0; FAIL=0
ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "V123BENCH PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "V123BENCH FAIL $1 got=[$2] want=[$3]"; fi; }
num() { echo "$1" | grep -oE "$2" | head -1 | sed 's/.*=//'; }

if [ "${1:-}" != "--no-build" ]; then
  # binario de bancada travado (execucao anterior) faz o LINK falhar com LNK1104 -> encerra antes
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  for b in build-injector-apc.bat build-win32k-bench.bat; do
    O=$(cmd.exe /c "roblox\build\\$b" 2>&1); RC=$?
    ck "build $b exit" "$RC" 0
  done
fi
[ -x "$INJ" ]   || { echo "V123BENCH FATAL: $INJ ausente";  exit 2; }
[ -x "$BENCH" ] || { echo "V123BENCH FATAL: $BENCH ausente"; exit 2; }

# ============================================================ 1. resolver (B)
echo "== 1. resolver PEB_LDR + exports =="
SE=$("$INJ" --selftest-exports 2>&1)
echo "$SE" | grep -E "V123 SELFTEST (cited|cross|RESULT)" | sed 's/^/    /'
SEL=$(echo "$SE" | grep 'V123 SELFTEST cited')
S_RES=$(num "$SEL" 'resolved=[0-9]+')
S_CROSS=$(num "$SEL" 'cross=[0-9]+')
S_EQ=$(num "$SEL" 'eq=[0-9]+')
ck "selftest: RESULT ok=1" "$(num "$(echo "$SE" | grep 'V123 SELFTEST RESULT')" 'ok=[01]')" 1
ck "selftest: resolved >= 3" "$( [ "${S_RES:-0}" -ge 3 ] 2>/dev/null && echo sim )" sim
ck "selftest: cross > 0 (nao-vacuo)" "$( [ "${S_CROSS:-0}" -gt 0 ] 2>/dev/null && echo sim )" sim
ck "selftest: eq == cross (PEB == GetProcAddress)" "$( [ "${S_EQ:-0}" -eq "${S_CROSS:-1}" ] 2>/dev/null && [ "${S_CROSS:-0}" -gt 0 ] && echo igual )" igual

# ============================================================ 2-4. CONTEXT, Win32k e execucao remota
echo "== 2-4. CONTEXT / Win32k / execucao remota (alvo de bancada com janela) =="
WBLOG="${TMPDIR:-/tmp}/v123_wb.log"
: > "$WBLOG"
( "$BENCH" 120000 > "$WBLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
BPID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
BHW=$(grep -o "hwnd=0x[0-9A-F]*" "$WBLOG" | head -1 | cut -d= -f2)
[ -n "${BPID:-}" ] || { echo "V123BENCH FATAL: alvo de bancada nao subiu"; exit 2; }
echo "    alvo pid=$BPID hwnd=$BHW"

CTX=$("$INJ" --pid "$BPID" --mode ctx 2>&1)
echo "$CTX" | grep -E "V123 CTX(A|B|C|F|VERDICT)" | sed 's/^/    /'
ck "CONTEXT integral: Rip de 64 bits aceito" "$(num "$(echo "$CTX" | grep VERDICT)" 'full_ok=[01]')" 1

PRE_CUSTOM=$(grep -c "WB CUSTOM" "$WBLOG")
"$BENCH" --send "$BHW" > /dev/null 2>&1
sleep 0.4
POST_CUSTOM=$(grep -c "WB CUSTOM" "$WBLOG")
ck "controle positivo: SendMessage entrega 0x04D3" "$((POST_CUSTOM - PRE_CUSTOM))" 1

MSG=$("$INJ" --pid "$BPID" --mode msg --fnid 1 2>&1 | grep -E "V123 MSG (NtUser|NTSTATUS|wait)")
echo "$MSG" | sed 's/^/    /'
ck "Win32k: syscall devolve STATUS_SUCCESS" "$(num "$(echo "$MSG" | grep NTSTATUS)" 'NTSTATUS=0x[0-9A-F]+')" "0x00000000"
ck "Win32k: stub NAO executa" "$(num "$(echo "$MSG" | grep 'V123 MSG wait')" 'stub_executou=[01]')" 0
sleep 0.4
ck "Win32k: WndProc NAO recebe 0x04D3 pelo syscall" "$(( $(grep -c 'WB CUSTOM' "$WBLOG") - POST_CUSTOM ))" 0

POKE=$("$INJ" --pid "$BPID" --mode poke --stage 1 2>&1 | grep -E "POKE try|POKE RESULT")
echo "$POKE" | sed 's/^/    /'
if ! echo "$POKE" | grep -q "executou=1"; then
  # alvo preso/corrompido por uma rodada anterior: alvo NOVO e uma segunda tentativa (declarado)
  echo "    (stage1 sem execucao na 1a tentativa: reiniciando o alvo e repetindo)"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  : > "$WBLOG"
  ( "$BENCH" 120000 > "$WBLOG" 2>&1 & )
  for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
  BPID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
  POKE=$("$INJ" --pid "$BPID" --mode poke --stage 1 2>&1 | grep -E "POKE try|POKE RESULT")
  echo "$POKE" | sed 's/^/    /'
fi
ck "execucao remota stage1 (56 B)" "$(num "$(echo "$POKE" | grep 'POKE RESULT')" 'executou=[01]')" 1

taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1

# ============================================================ 5-6. Forcer + PlayerRemoving (C/D)
echo "== 5-6. Event Forcer + PlayerRemoving (bancada acoplada) =="
taskkill.exe /F /IM bridge_target.exe > /dev/null 2>&1
TLOG="${TMPDIR:-/tmp}/v123_tgt.log"
: > "$TLOG"
( "$HV_PATH/bridge_target.exe" 1200 > "$TLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "pid=" "$TLOG" && break; sleep 0.4; done
TPID=$(grep -o "pid=[0-9]*" "$TLOG" | head -1 | cut -d= -f2)
[ -n "${TPID:-}" ] || { echo "V123BENCH FATAL: bridge_target nao subiu"; exit 2; }

OUT=$(env RB="$RB" HV_PATH="$HV_PATH" HV1_BRIDGE_WAIT_MS="$WAIT" "$RB" --attach "$TPID" --exec '
local B = hv1.bridge
local st0 = hv1.signal.stats()
-- (D) Event Forcer: evento local deterministico, sem depender de alvo/timing
local firc = 0
B.sig_connect("HvForcer", 1, function() firc = firc + 1 end)
B.fire("HvForcer")
local st1 = hv1.signal.stats()
-- (D) Event Forcer material: cria/destroi Part no workspace
local ws = B.get_service("Workspace")
local cadd = 0
if ws and ws.ChildAdded and ws.ChildAdded.Connect then ws.ChildAdded:Connect(function() cadd = cadd + 1 end) end
local okp, part = pcall(function() return B.create_instance("Part", ws) end)
local created = (okp and part) and 1 or 0
-- (C) PlayerRemoving determinístico: bombeia ATÉ a condição (não depende do relógio do alvo)
local P = B.get_service("Players")
local addN, remN, nome = 0, 0, "?"
if P.PlayerAdded and P.PlayerAdded.Connect then P.PlayerAdded:Connect(function() addN = addN + 1 end) end
if P.PlayerRemoving and P.PlayerRemoving.Connect then P.PlayerRemoving:Connect(function(p) remN = remN + 1; nome = (p and p.Name) or "?" end) end
local pumps = 0
for i = 1, 400 do
  B.pump(50); pumps = pumps + 1
  if addN >= 2 and remN >= 1 then break end
end
local st2 = hv1.signal.stats()
print(string.format("V123BENCH forcer invocado=%d lat0=%d lat1=%d delta=%.3f", firc, st0.latency_samples, st1.latency_samples, st1.latency_max_ms))
print(string.format("V123BENCH part created=%d child_added_handlers=%d", created, cadd))
print(string.format("V123BENCH removing add=%d rem=%d nome=%s lat=%d pumps=%d", addN, remN, nome, st2.latency_samples, pumps))
' 2>&1 | grep -E "^V123BENCH|LATENCY: signal=HvForcer")
echo "$OUT" | sed 's/^/    /'
ck "forcer: handler invocado" "$(num "$(echo "$OUT" | grep 'forcer invocado')" 'invocado=[0-9]+')" 1
ck "forcer: QPC de emissao (latency_samples +1)" \
   "$(( $(num "$(echo "$OUT" | grep 'forcer invocado')" 'lat1=[0-9]+') - $(num "$(echo "$OUT" | grep 'forcer invocado')" 'lat0=[0-9]+') ))" 1
ck "forcer: delta_ms medido (>0)" "$(echo "$OUT" | grep -q "LATENCY: signal=HvForcer, .*delta_ms=0\.000" && echo 0 || echo 1)" 1
ck "forcer material: Part criada no workspace" "$(num "$(echo "$OUT" | grep 'BENCH part')" 'created=[0-9]+')" 1
ck "PlayerRemoving: rem == 1" "$(num "$(echo "$OUT" | grep 'BENCH removing')" 'rem=[0-9]+')" 1
ck "PlayerRemoving: nome == Jogador2" "$(echo "$OUT" | grep -q 'nome=Jogador2' && echo Jogador2 || echo "$(num "$(echo "$OUT" | grep 'BENCH removing')" 'nome=[^ ]+')")" Jogador2
ck "latencia com amostras (>0)" "$( [ "$(num "$(echo "$OUT" | grep 'BENCH removing')" 'lat=[0-9]+')" -gt 0 ] 2>/dev/null && echo sim)" sim

taskkill.exe /F /IM bridge_target.exe > /dev/null 2>&1
# ============================================================ 7. v1.24: manual PE mapping
echo "== 7. v1.24: manual PE mapping (DLL sem assinatura, sem loader) =="
[ "${1:-}" = "--no-build" ] || { O=$(cmd.exe /c "roblox\build\build-maptest.bat" 2>&1); ck "build maptest.dll" "$?" 0; }
[ -f "$HV_PATH/maptest.dll" ] || { echo "V123BENCH FATAL: maptest.dll ausente"; exit 2; }
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
: > "$WBLOG"
( "$BENCH" 120000 > "$WBLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
MPID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
MAP1=$("$INJ" --pid "$MPID" --mode map --dll "$HV_PATH/maptest.dll" 2>&1 | grep -E "V124 (MAP dll|RESULT)")
echo "$MAP1" | sed 's/^/    /'
ck "map: DllMain executou" "$(num "$(echo "$MAP1" | grep RESULT)" 'dllmain_retornou=[01]')" 1
ck "map: evento criado pela DLL mapeada" "$(num "$(echo "$MAP1" | grep RESULT)" 'sinalizado=[01]')" 1
ck "map: IAT resolvida pelo PEB do alvo" "$(num "$(echo "$MAP1" | grep 'MAP dll')" 'imports=[0-9]+')" 3

MAP2=$("$INJ" --pid "$MPID" --mode map --dll "$HV_PATH/maptest.dll" --base 0x20000000000 2>&1 | grep -E "V124 (RELOC|MAP dll|RESULT)")
echo "$MAP2" | sed 's/^/    /'
ck "map: relocations aplicadas (delta != 0)" "$( [ "$(num "$(echo "$MAP2" | grep RELOC)" 'patches=[0-9]+')" -ge 1 ] 2>/dev/null && echo sim )" sim
ck "map: DllMain via ponteiro realocado" "$(num "$(echo "$MAP2" | grep RESULT)" 'sinalizado=[01]')" 1
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1

# ============================================================ 8. v1.25: hook-aware + score-only
echo "== 8. v1.25: hook-aware dispatch + SSN validada + score-only (bancada) =="
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
: > "$WBLOG"
( "$BENCH" 90000 > "$WBLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
HPID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
HSC=$("$INJ" --pid "$HPID" --score-only 2>&1 | grep -E "V125 (HOOK_DETECT RESUMO|SSN_CHECK|SCORE RESUMO)")
echo "$HSC" | sed 's/^/    /'
ck "hook-aware: censo roda e conta os 5 criticos" "$(echo "$HSC" | grep -q "V125 HOOK_DETECT RESUMO hooks=[0-9]* limpos=[0-9]* (de 5 criticos)" && echo sim)" sim
ck "SSN validada por efeito (NtSetEvent)" "$(num "$(echo "$HSC" | grep SSN_CHECK)" 'ok=[01]')" 1
ck "score-only percorre as threads" "$(echo "$HSC" | grep -q "V125 SCORE RESUMO threads=[0-9]* com_score=[0-9]*" && echo sim)" sim
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1

# ============================================================ 9. v1.26: censo diretivo + map da hv1_native
echo "== 9. v1.26: --dump-deps (decisoes do mapper) + map da hv1_native.dll =="
DEPS=$("$INJ" --dump-deps --dll "$HV_PATH/hv1_native.dll" 2>&1 | grep -E "V126 DEPS (CRT|TLS|DELAY|PDATA|SELFREF|DECISION)")
echo "$DEPS" | sed 's/^/    /'
ck "deps: hv1_native e' CRT estatico (spec diz /MT)" "$(echo "$DEPS" | grep -q "crt=estatico" && echo sim)" sim
ck "deps: TLS sem callbacks -> tls_exec=0 (medido)" "$(echo "$DEPS" | grep -q "tls_exec=0" && echo sim)" sim
ck "deps: auto-descoberta -> peb_register=1" "$(echo "$DEPS" | grep -q "peb_register=1" && echo sim)" sim
DEPM=$("$INJ" --dump-deps --dll "$HV_PATH/maptest.dll" 2>&1 | grep "V126 DEPS DECISION")
ck "deps: maptest -> peb_register=0 (controle negativo)" "$(echo "$DEPM" | grep -q "peb_register=0" && echo sim)" sim

taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
: > "$WBLOG"
( "$BENCH" 300000 > "$WBLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
MPID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
# M5: --peb-register esta' FORA do caminho padrao (auto-descoberta por PEB nao suportada: a entrada
# LDR sintetica quebra a enumeracao do Toolhelp — medido: module_base_in(ntdll)=0x0 com o PEB intacto).
# A medicao do mapper no caminho padrao e' UMA so', no probe (M1: 3/3).
MAPS=$(bash roblox/tool/probes/hv127_telemetry.sh 3 2>&1 | grep -E "HV127 MAP")
echo "$MAPS" | sed 's/^/    /'
ck "mapper verde 3/3 no caminho padrao (probe hv127_telemetry)" \
   "$(echo "$MAPS" | grep -oE 'verdes=[0-9]+' | tail -1 | cut -d= -f2)" 3
# v1.40: 214 era o DLL ANTIGO (o build do nativo estava quebrado e nao substituia o binario em disco);
# com rbx_anchored.h compilando, o modulo importava 216 em 3/3 rodadas (medido).
# v1.59: o renderer (GDI) NAO entra no DLL — medido: com ele linkado o mapper caiu (verde=0, host_alive=0)
# e imports ia a 219; com o renderer registrado por ponteiro (so' host/UI), o DLL volta a 216 e verde=1.
ck "mapper: 216 imports em todas as rodadas" "$(echo "$MAPS" | grep -c 'imports=216')" 3
# v1.51 D4: pin exato ("3 de 3") era flaky sob contencao (o probe do mapper roda 3 processos e um deles
# perde a corrida). Aceita 2 de 3 e PUBLICA qual rodada faltou -- gate que pisca ensina a ignorar vermelho.
CANDS_OK=$(echo "$MAPS" | grep -c 'cands=4')
echo "    V123BENCH cands=4 em $CANDS_OK/3 rodadas"
ck "mapper: cands=4 em pelo menos 2 de 3 rodadas" "$([ "${CANDS_OK:-0}" -ge 2 ] && echo sim)" sim

# e, com --peb-register, o criterio e' cands permanecer > 0 (a base da ntdll vem do PEB, nao do Toolhelp)
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
: > "$WBLOG"
( "$BENCH" 120000 > "$WBLOG" 2>&1 & )
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$WBLOG" && break; sleep 0.4; done
PBID=$(grep -o "pid=[0-9]*" "$WBLOG" | head -1 | cut -d= -f2)
PEBR=$("$INJ" --pid "$PBID" --mode map --dll "$HV_PATH/hv1_native.dll" --peb-register 2>&1 | grep -E "V127 (PEB_DIAG|SEH_REGISTERED)|V124 (MAP cands|DLLMAIN_RET|RESULT)|V127 STUB_OBS")
echo "$PEBR" | sed 's/^/    /'
ck "com --peb-register: cands >= 1 (base da ntdll vem do PEB)" \
   "$( [ "$(grep -oE 'cands=[0-9]+' <<<"$PEBR" | head -1 | cut -d= -f2)" -ge 1 ] 2>/dev/null && echo sim )" sim
ck "com --peb-register: Toolhelp quebrado mas PEB intacto (evidencia)" \
   "$(grep -qE "ntdll_toolhelp=0x0 ntdll_peb=0x7" <<<"$PEBR" && echo sim)" sim
ck "SEH registrado no alvo (RtlAddFunctionTable)" "$(grep -oE 'SEH_REGISTERED table=0x[0-9A-F]+ count=[0-9]+ ret=0x[0-9A-F]+ ok=[01]' <<<"$PEBR" | grep -oE 'ok=[01]' | cut -d= -f2)" 1
echo "    V127BENCH TELEMETRIA desfecho: $(grep -oE 'observado=[0-9-]+' <<<"$PEBR" | head -1) $(grep -oE 'alive_after=[01]' <<<"$PEBR" | head -1) $(grep -oE 'exit=0x[0-9A-F]+' <<<"$PEBR" | head -1) (nao e' criterio: instavel por thread escolhida)"
ck "mapper fecha a IAT/relocs mesmo com --peb-register" "$(grep -cE 'imports=216' <<<"$PEBR")" 1
taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1

RATE=$(bash roblox/tool/probes/hv126_death_rate.sh 1 40 2>&1 | grep -E "HV126 RATE (run|VERDICT)")
echo "$RATE" | sed 's/^/    /'
ck "hv1_native: bancada MORRE pos-map (probe, janela 40 s)" \
   "$(echo "$RATE" | grep -oE 'morreu em [0-9]+/[0-9]+')" "morreu em 1/1"

# v1.27d) desfecho pos-alinhamento e' INSTAVEL: medido com probes/hv127_outcome_rate.sh. Entra no gate
# como TELEMETRIA (linha impressa, sem assercao de valor) — assercao de desfecho flaky seria um gate
# que se move junto com o artefato.
OUTC=$(bash roblox/tool/probes/hv127_outcome_rate.sh 2 2>&1 | grep -E "HV127 OUTCOME (run|total)")
echo "$OUTC" | sed 's/^/    /'
ck "probe de desfecho executou (instrumento presente)" "$(echo "$OUTC" | grep -c 'HV127 OUTCOME total=2')" 1

TOTAL=$((PASS+FAIL))
# v1.26c: pino o TAMANHO da suite. Um teste removido por engano nao pode deixar verde com rotulo
# mentiroso (o rotulo antigo no verify-compat dizia "checks=19" com 36 rodando).
# v1.40: o TOTAL depende do RAMO. Com --no-build (modo do canonico anterior) sao 38 checagens antes
# desta; sem --no-build o ramo de build acrescenta 3 (2 de "build <b> exit" + "build maptest.dll"),
# logo 41. Medido: --no-build -> checks=39 pass=39 fail=0 (pin 38 OK); com build -> checks=42 e o pin
# de 38 reprovava por MEDICAO ERRADA do gate, nao por defeito de produto.
PINTOT=41
[ "${1:-}" = "--no-build" ] && PINTOT=38
ck "suite com o tamanho esperado (38 sem build / 41 com build)" "$TOTAL" "$PINTOT"
TOTAL=$((PASS+FAIL))
echo "V123BENCH RESULT checks=$TOTAL pass=$PASS fail=$FAIL"
[ "$FAIL" -eq 0 ]