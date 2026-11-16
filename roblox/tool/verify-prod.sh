#!/usr/bin/env bash
# verify-prod.sh — verificação focada do modo PRODUÇÃO (ProductionRunner) sem cliente Roblox.
#
# Cobre: decodificação (unit), regressão do isolador cego, regressão da execução, fluxo completo
# contra o alvo de controle, os dois caminhos de erro (sem Pfunc / alvo morto), o JSON em cada um
# e a integração no hv_dr (--production e --lua-exec --exec-armed --derive-abi).
set -u
HV=${HV:-C:/hv}
# python real (o do PATH no Windows e' o stub da Microsoft Store)
PY=${PY:-/c/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe}
[ -x "$PY" ] || PY=$(command -v python.exe)
SELFTEST=$HV/rcm_selftest.exe
HVDR=$HV/hv_dr.exe
LOG=${LOG:-C:/hv/victim_verify.log}
PASS=0; FAIL=0
ck() { if [ "$1" = "$2" ]; then echo "PASS  $3"; PASS=$((PASS+1)); else echo "FAIL  $3 (veio [$1], esperado [$2])"; FAIL=$((FAIL+1)); fi; }
json_check() { "$PY" -c "
import json,sys
d=json.load(open(r'$1'))
for expr,want in $2:
    got=eval(expr,{'d':d})
    if str(got)!=str(want):
        print('MISMATCH',expr,got,want); sys.exit(1)
" 2>&1; }
start_victim() {
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
  sleep 1
  ( "$SELFTEST" --vm-victim > "$LOG" 2>&1 & )
  sleep 2
  PID=$(grep -o 'pid=[0-9]*' "$LOG" | cut -d= -f2)
  L=$(grep -o 'L=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  GT=$(grep -o 'gt=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  FC=$(grep -o 'fcall=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  FLT=$(grep -o 'fault=0x[0-9A-F]*' "$LOG" | cut -d= -f2)   # candidato que sempre falha (RVA muda com a build)
  ANC=$(grep -o 'anchor=0x[0-9A-F]*' "$LOG" | cut -d= -f2)  # fixture: 16 B do prologo de luaD_throw
  PRF=$(grep -o 'profile=0x[0-9A-F]*' "$LOG" | cut -d= -f2) # fixture: 32 B com perfil CallS
  LD5=$(grep -o 'load5=0x[0-9A-F]*' "$LOG" | cut -d= -f2)   # fixture: "luau_load" de 5 argumentos
  DIE=$(grep -o 'die=0x[0-9A-F]*' "$LOG" | cut -d= -f2)
  AFI=0x1380
}

echo "== 1. build =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
sleep 1
OUT=$(cd /c/Users/Administrator/work/hv-1/roblox/build && MSYS2_ARG_CONV_EXCL='*' cmd.exe /c build-hvdr.bat 2>&1)
ck "$(echo "$OUT" | grep -c 'BUILD-OK')" 3 "build-hvdr produz hv_dr.exe + rcm_selftest.exe + state_scanner.exe"

echo "== 2. decodificação (unidade) =="
ck "$("$SELFTEST" --afi-unit | grep -c 'AFI-UNIT=PASS')" 1 "afi-unit: 7 instruções decodificadas"

start_victim
echo "victim pid=$PID L=$L gt=$GT fcall=$FC die=$DIE"

echo "== 3. regressão: isolador por preenchimento (alvo de ABI conhecida) =="
OUT=$("$SELFTEST" --afi-drive "$PID" "$L" "$AFI" 2>&1)
ck "$(echo "$OUT" | grep -c 'AFI=PASS')" 1 "afi-drive converge nos 2 campos (0x18, 0x28)"
ck "$(echo "$OUT" | grep -c 'AFI iterations=3')" 1 "afi-drive em 3 iterações (medido)"
echo "$OUT" | grep -E 'AFI (iterations|fill\[)' | sed 's/^/    /'

echo "== 3b. scanner estrutural acha o lua_State do alvo de controle =="
OUT=$("$HV/state_scanner.exe" "$PID" --scan --module rcm_selftest.exe 2>&1)
ck "$(echo "$OUT" | grep -c '^STATE=0x')" 1 "state_scanner acha o lua_State pela chave \"typeof\""
echo "$OUT" | grep -E 'SCAN (hist1|STRONG|bytes)' | sed 's/^/    /'

echo "== 4. regressão: execução via f_call =="
ck "$("$SELFTEST" --lx-drive "$PID" "$L" "$GT" "$FC" 2>&1 | grep -c 'LX=PASS')" 1 "lx-drive executa o chunk"

echo "== 5. fluxo de produção (caminho feliz) =="
OUT=$(HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FC" C:/hv/prod_control.json 2>&1)
echo "$OUT" | grep -E 'MEASURE (afi|prod)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PROD=PASS')" 1 "prod-drive termina em PASS"
J=C:/hv/prod_control.json
ck "$(json_check "$J" "[(\"d['production_run']['status']\",'SUCCESS'),(\"d['abi_derivation']['status']\",'DERIVED'),(\"d['abi_derivation']['offsets_derived']>=1\",True),(\"d['lua_exec_status']\",'SUCCESS'),(\"len(d['test_output'])>0\",True),(\"d['production_run']['target_alive']\",True),(\"d['abi_derivation']['stack_intact']\",True)]")" "" "prod_control.json: schema e valores"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));print(d['callinfo_layout'][0]['offset'])")" "0x00" "layout: offset derivado por falha = 0x00"

echo "== 5b. calibração de RVA: alvo de controle não tem âncoras Luau =="
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));print(d['rva_calibration']['status'])")" "SKIPPED" "com RVA explícita a calibração é dispensada (SKIPPED)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));bd=d['build_detection'];print(bd['version_source'],bd['rva_table_loaded'])" 2>&1)" "log False" "alvo não-Roblox: versão só do log (não confiável) e NENHUMA tabela aplicada"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['rva_calibration']['status'],d['rva_calibration']['error'])")" "FAILED ERROR_RVA_CALIBRATION" "sem âncoras: calibração falha com ERROR_RVA_CALIBRATION"

echo "== 5c. reconstrução do gt decide o lua_State (state=0 na entrada) =="
OUT=$(HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" "$FC" C:/hv/prod_gt.json 2>&1)
echo "$OUT" | grep -E 'MEASURE gt: (referencias|TABELA|lua_State|REconstructed)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PROD=PASS')" 1 "prod com state=0: gt reconstruído e chunk executado"
J=C:/hv/prod_gt.json
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));g=d['gt_reconstruction'];print(g['status'],g['anchor_found'],g['keys_found']>=3,g['state_gt_off'])" 2>&1)" "RECONSTRUCTED True True 0x78" "gt_reconstruction: RECONSTRUCTED, 3+ chaves, gt em +0x78"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));g=d['gt_reconstruction'];print(g['method'],g['window_used'],g['ms_nav']<=g['ms'])" 2>&1)" "RESTRICTED True True" "gt com escopo RESTRITO (janela da âncora) e navegação mais barata que o total"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));b=d['bootstrap_wait'];print(b['dm_present'],b['polls']>=1,b['how'])" 2>&1)" "True True gt_chain_game_tt8" "bootstrap_wait: DM detectado pela cadeia do gt (game tt=8)"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));s=d['state_scanner'];print(s['status'],s['source'])" 2>&1)" "VALID gt_reconstructor" "state_scanner: VALID e fonte gt_reconstructor"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));print(d['production_run']['status'],d['lua_exec_status'],d['test_output'])" 2>&1)" "SUCCESS SUCCESS chunk retornou numero 1" "execução do snippet após a reconstrução"

echo "== 5c2. veredito do fingerprint decide o pipeline =="
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));print(d['state_fingerprint']['diagnosis'])" 2>&1)" "VM_COM_ANCORA" "state válido + âncora presente -> VM_COM_ANCORA (não aborta)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));print(d['production_run']['status'])" 2>&1)" "SUCCESS" "VM_COM_ANCORA segue para a execução"
# âncora primária sem TString (com estado válido) = o caso medido do bootstrapping -> aborta
OUT=$(HV_FP_NEEDLE=zzz_nao_existe_xyz "$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FC" C:/hv/prod_noanc.json 2>&1)
ck "$(echo "$OUT" | grep -c 'VM_SEM_ANCORA abort=1')" 1 "VM viva sem âncora -> VM_SEM_ANCORA"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_noanc.json'));p=d['production_run'];print(p['error'],p['target_alive'],d['test_output']=='')" 2>&1)" "ERROR_NO_ANCORA True True" "ERROR_NO_ANCORA, alvo vivo, nenhuma saída de teste"
ck "$(echo "$OUT" | grep -c 'MEASURE lx:')" 0 "nem chega a abrir o motor de chamada (nenhuma chamada feita)"

echo "== 5d. aborto por segurança quando a CallS não valida =="
# f_call apontando para o candidato que sempre falha ($FLT, lido do alvo): a linha de
# base do isolamento falha e o runner NÃO pode chamar f_call com struct não validada.
rm -f C:/hv/none_abi.json
OUT=$(HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FLT" C:/hv/prod_abort.json 2>&1)
ck "$(echo "$OUT" | grep -c 'ABORTA - isolamento nao validou a CallS')" 1 "isolamento que não valida a CallS aborta a chamada"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abort.json'));print(d['exec_aborted'],d['lua_exec_status'].startswith('ERROR: execucao abortada'),d['test_output']=='')" 2>&1)" "True True True" "JSON: exec_aborted=true, sem saída de teste"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abort.json'));print(d['production_run']['target_alive'])" 2>&1)" "True" "alvo sobrevive ao aborto"

echo "== 5e. otimizador: cache de RVAs (validado por leitura) e de estado =="
# cache de RVA apontando para as fixtures do alvo (ancora AOB + perfil CallS)
"$PY" -c "
import json
json.dump({'module':'rcm_selftest.exe','version':'fixture','hash':'','text_size':0,
           'throw_rva':int('$ANC',16),'rawrun_rva':0,'f_call_rva':int('$PRF',16)},
          open(r'C:/hv/rva_cache_test.json','w'))"
rm -f C:/hv/gt_cache_vfy.json
HV_RVA_CACHE=C:/hv/none.json HV_STATE_CACHE=C:/hv/gt_cache_vfy.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" "$FC" C:/hv/prod_opt_cold.json >/dev/null 2>&1
HV_RVA_CACHE=C:/hv/none.json HV_STATE_CACHE=C:/hv/gt_cache_vfy.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" "$FC" C:/hv/prod_opt_warm.json >/dev/null 2>&1
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));o=d['production_optimizer'];print(o['state_cache']['valid'],o['state_cache']['used'])" 2>&1)" "True True" "cache de estado: validado por leitura e usado no mesmo processo"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));t=d['telemetry'];print(t['gt_reconstruction_ms'],t['gt_cache_used'])" 2>&1)" "0 True" "com cache de estado a reconstrução do gt é 0 ms"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));p=d['production_run'];print(p['status'],d['test_output'])" 2>&1)" "SUCCESS chunk retornou numero 1" "mesmo com cache a execução produz a saída do chunk"
OUT=$(HV_RVA_CACHE=C:/hv/rva_cache_test.json HV_STATE_CACHE=C:/hv/gt_cache_vfy.json HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" 0 C:/hv/prod_opt_rva.json 2>&1)
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_rva.json'));o=d['production_optimizer']['rva_cache'];p=d['production_run'];t=d['telemetry'];print(o['valid'],o['used'],o['anchor_ok'],o['profile_ok'],p['f_call_source'],t['calibration_ms'])" 2>&1)" "True True True True rva_cache 0" "cache de RVA aceito por AOB+perfil e a calibração é dispensada (0 ms)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_rva.json'));print(d['exec_aborted'])" 2>&1)" "True" "fixture é dado, não código: a execução aborta (rede de segurança)"
# cache adulterado: a AOB não casa na RVA do cache -> rejeitado
"$PY" -c "
import json
json.dump({'module':'rcm_selftest.exe','version':'fixture','hash':'','text_size':0,
           'throw_rva':int('$ANC',16)+8,'rawrun_rva':0,'f_call_rva':int('$PRF',16)},
          open(r'C:/hv/rva_cache_bad.json','w'))"
OUT=$(HV_RVA_CACHE=C:/hv/rva_cache_bad.json HV_STATE_CACHE=C:/hv/gt_cache_vfy.json HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" 0 C:/hv/prod_opt_bad.json 2>&1)
ck "$(echo "$OUT" | grep -c 'cache rejeitado: ancora=0')" 1 "cache adulterado é rejeitado (AOB não casa)"

echo "== 5f. cenário e telemetria no JSON =="
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));print(d['scenario_handler']['scenario'],d['scenario_handler']['status'])" 2>&1)" "DM_PRESENT SUCCESS" "cenário DM_PRESENT no alvo de controle"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_bad.json'));print(d['scenario_handler']['scenario'])" 2>&1)" "UNKNOWN_BUILD" "sem RVA válida o cenário é UNKNOWN_BUILD"
ck "$("$PY" -c "
import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));t=d['telemetry']
print(t['lua_execution_ms']>0, t['chain_ms']>0, t['latency_sum_ms']>=t['lua_execution_ms'], t['dm_polls']>=0)" 2>&1)" "True True True True" "telemetria coerente (execução/chain/soma/contadores)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_opt_warm.json'));print(d['production_optimizer']['snippet']['src_len']>0, d['production_optimizer']['snippet']['bytecode_available'])" 2>&1)" "True False" "snippet registrado; bytecode marcado como indisponível (motivo no JSON)"

echo "== 5g. cache do layout da ABI (sonda dispensada) e resolução do luau_load =="
rm -f C:/hv/abi_cache_vfy.json
HV_ABI_CACHE=C:/hv/abi_cache_vfy.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" "$FC" C:/hv/prod_abi_c1.json >/dev/null 2>&1
HV_ABI_CACHE=C:/hv/abi_cache_vfy.json "$SELFTEST" --prod-drive "$PID" 0 "$GT" "$FC" C:/hv/prod_abi_c2.json >/dev/null 2>&1
ck "$(grep -c '\"kind\": 1' C:/hv/abi_cache_vfy.json 2>/dev/null)" 1 "cold: a sonda grava o layout com classe medida (kind=1 = ponteiro)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abi_c1.json'));t=d['telemetry'];print(t['abi_derivation_ms']>0)" 2>&1)" "True" "cold: a derivação custou (abi_ms > 0)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abi_c2.json'));a=d['abi_cache_validation'];t=d['telemetry'];print(a['layout_used'],a['derivation_ms'],t['abi_derivation_ms'])" 2>&1)" "True 0 0" "warm: layout do cache validado por classe e sonda dispensada (0 ms)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abi_c2.json'));p=d['production_run'];print(p['status'],d['test_output'])" 2>&1)" "SUCCESS chunk retornou numero 1" "com o cache de layout a execução segue produzindo a saída"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abi_c2.json'));l=d['luau_load_resolution'];print(l['status'] in ('FAILED','CANDIDATE'), len(l['why'])>10)" 2>&1)" "True True" "bloco luau_load_resolution presente com motivo"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_abi_c2.json'));v=d['rva_cache_validation'];print('base_ok' in v,'calibration_ms' in v,'build_version' in v)" 2>&1)" "True True True" "bloco rva_cache_validation com build_version/base_ok/calibration_ms"

echo "== 5h. validacao sintetica offline (bytecode real, sem DataModel) =="
# blob compilado pelo hv_compile (ponte rbx_compiler): 'return 42'
ck "$("$HV/hv_compile.exe" C:/hv/s42.lua C:/hv/s42.luac client 2>&1 | grep -c 'COMPILE=OK')" 1 "hv_compile gera o blob do cliente (return 42)"
OUT=$("$SELFTEST" --bridge-drive "$PID" "$L" "$FC" "$LD5" C:/hv/s42.luac 2>&1)
echo "$OUT" | grep -E 'MEASURE lb: (shim5|luau_load chamado|topo|f_call|OK)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'LB=PASS')" 1 "bridge: luau_load via shim de 5 args + execucao devolve 42"
ck "$(echo "$OUT" | grep -q 'pilha=restaurada' && echo 1 || echo 0)" 1 "disciplina de pilha: topo restaurado"

echo "== 5i. bait de aquecimento: fiacao + medida de .text =="
OUT=$("$SELFTEST" --bait-drive "$PID" "$L" "$FC" 1 "C:/Users/Administrator/work/hv-1/roblox/tool/baits/vm_warm.lua" 2>&1)
echo "$OUT" | grep -E 'MEASURE bait|BAIT status' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'BAIT=PASS')" 1 "bait executa e mede .text antes/depois"

echo "== 6. caminho de erro: f_call não resolvido =="
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" 0 C:/hv/prod_nopfunc.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_PFUNC')" 1 "prod sem RVA -> ERROR_NO_PFUNC"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['error'],d['lua_exec_status']=='')")" "ERROR_NO_PFUNC True" "JSON do ERROR_NO_PFUNC consistente"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['target_alive'])")" "True" "alvo continua vivo após o erro"

echo "== 7. caminho de erro: alvo morre durante a derivação =="
start_victim
OUT=$("$SELFTEST" --afi-death "$PID" "$L" "$DIE" 2>&1)
ck "$(echo "$OUT" | grep -c 'AFI-DEATH=PASS')" 1 "afi-death marca target_dead e não inventa offset"
start_victim
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$DIE" C:/hv/prod_death.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_TARGET_DIED')" 1 "prod com alvo que morre -> ERROR_TARGET_DIED"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_death.json'));print(d['abi_derivation']['target_dead'],d['partial_state']['inflight'],d['production_run']['target_alive'])")" "True True False" "JSON parcial: target_dead/inflight/alive"

echo "== 8. integração no hv_dr =="
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  cd "$HV" && timeout 300 ./hv_dr.exe "$RPID" --production --module RobloxPlayerBeta.exe --state auto --dm-timeout 10000 --dm-poll 5000 --out C:/hv/prod_live.json >/dev/null 2>&1
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live.json'));c=d['rva_calibration'];print(c['status'] in ('CALIBRATED','FAILED'), c['ms']<2000)" 2>&1)" "True True" "cliente vivo: calibração roda e se decide em < 2 s (depende das páginas legíveis)"
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live.json'));p=d['production_run'];print(len(p['error'])>0, p['target_alive'], d['test_output']=='')" 2>&1)" "True True True" "cliente vivo: erro nomeado, alvo vivo, nada executado (estado do boot varia)"
  # espera do DM com teto curto (o default de 60 s já foi medido: 60.234 ms, 6 polls)
  cd "$HV" && timeout 300 ./hv_dr.exe "$RPID" --production --module RobloxPlayerBeta.exe --state auto --dm-timeout 15000 --dm-poll 6000 --out C:/hv/prod_live_bw.json >/dev/null 2>&1
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live_bw.json'));b=d['bootstrap_wait'];p=d['production_run'];print(b['polls']>=1, p['target_alive'], len(p['error'])>0)" 2>&1)" "True True True" "cliente vivo: espera do DM faz poll(s), alvo vivo, erro nomeado"
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live_bw.json'));f=d['state_fingerprint'];print(f['diagnosis'] in ('NO_VM','VM_SEM_ANCORA','GT_LAYOUT'), f['needle_hits']>0, f['valid_tstrings']==0)" 2>&1)" "True True True" "fingerprint diagnostica o estado do cliente (hits>0 e 0 TStrings válidos)"
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live_bw.json'));f=d['state_fingerprint'];print(f['needle_hits']>0,f['valid_tstrings'],f['needle2_hits']>0)" 2>&1)" "True 0 True" "métricas do fingerprint presentes (duas âncoras, 0 válidos)"; cd /c/Users/Administrator/work/hv-1/roblox/tool
  echo "    $("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_live.json'));c=d['rva_calibration'];print('build=%s f_call=%s rawrun=%s throw=%s delta=%s ms=%s'%(d['build_detection']['version'],c['f_call_rva'],c['rawrun_rva'],c['throw_rva'],c['delta_rawrun_throw'],c['ms']))")"
else
  echo "SKIP  cliente Roblox ausente: checagem de build viva não roda"
fi
start_victim
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --production --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_VALID_RVA')" 1 "hv_dr --production: sem RVA válida -> ERROR_NO_VALID_RVA"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/hvdr_prod.json'));print(d['magic'],d['production_run']['armed'],d['rva_calibration']['status'])")" "hv1-production True FAILED" "hv_dr escreve JSON de produção com o laudo da calibração"
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --lua-exec --exec-armed --derive-abi --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod2.json 2>&1)
ck "$(echo "$OUT" | grep -c 'modo=producao')" 1 "hv_dr --lua-exec --exec-armed --derive-abi usa o runner"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail"
[ "$FAIL" -eq 0 ] || exit 1