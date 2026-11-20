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
PASS=0; FAIL=0; SKIP=0
ck_real() { if [ "$1" = "$2" ]; then echo "PASS  $3"; PASS=$((PASS+1)); else echo "FAIL  $3 (veio [$1], esperado [$2])"; FAIL=$((FAIL+1)); fi; }
ck() { if [ -n "${SKIP_CLIENT:-}" ]; then sk "$3 [skip: $SKIP_CLIENT]"; else ck_real "$@"; fi; }
sk() { echo "SKIP  $1"; SKIP=$((SKIP+1)); }
json_check() { "$PY" -c "
import json,sys
d=json.load(open(r'$1'))
for expr,want in $2:
    got=eval(expr,{'d':d})
    if str(got)!=str(want):
        print('MISMATCH',expr,got,want); sys.exit(1)
" 2>&1; }

# Precondicao "cliente VIVO" — a MESMA definicao que o verify-all.sh usa: processo RobloxPlayerBeta cuja
# cadeia do DataModel e' LEGIVEL. Cliente aberto no menu/tela de carregamento tem datamodel=0 e nao serve
# para as checagens que dependem do JOGO ABERTO; elas SKIPam com o motivo em vez de falhar (medido:
# pid 9224, {"ok":false,"datamodel":0}). O gate nao fica verde por omissao — a checagem continua rodando
# e tendo de passar sempre que houver jogo aberto.
AOB_LIVE="$(cd "$(dirname "$0")" && pwd)/probes/aob_live.py"
client_dm_readable() {
  local p
  p=$(tasklist 2>/dev/null | grep -i 'RobloxPlayerBeta' | head -1 | awk '{print $2}')
  [ -n "${p:-}" ] || return 1
  "$PY" "$AOB_LIVE" "$p" dm 2>/dev/null \
    | "$PY" -c "import json,sys;sys.exit(0 if json.load(sys.stdin).get('ok') else 1)" 2>/dev/null
}
start_victim() {
  # $1 (opcional) = HV_LATE_LP_MS: apaga pai/userId do LocalPlayer e popula depois de N ms
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
  # health check em vez de espera cega: o fixture publica 'pid=' assim que sobe (~0,3 s medido);
  # espera no maximo 6 s e segue (se nao subir, as checagens falham alto e claro).
  : > "$LOG"
  if [ -n "${1:-}" ]; then
    ( HV_LATE_LP_MS="$1" "$SELFTEST" --vm-victim > "$LOG" 2>&1 & )
  else
    ( "$SELFTEST" --vm-victim > "$LOG" 2>&1 & )
  fi
  VER_WAIT=0
  until grep -q 'pid=' "$LOG" 2>/dev/null || [ "$VER_WAIT" -ge 60 ]; do
    VER_WAIT=$((VER_WAIT + 1)); sleep 0.05
  done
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
# idempotência: o caminho feliz tem de rodar com cache de ABI FRIO. A 5d grava neste mesmo arquivo
# (a derivação salva o layout), então sem este rm a segunda execução da suíte mede o caminho quente
# e duas asserções de "cold" reprovam — defeito de ordem da suíte, não do produto (medido: 2 FAILs).
rm -f C:/hv/none_abi.json
OUT=$(HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FC" C:/hv/prod_control.json 2>&1)
echo "$OUT" | grep -E 'MEASURE (afi|prod)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PROD=PASS')" 1 "prod-drive termina em PASS"
J=C:/hv/prod_control.json
ck "$(json_check "$J" "[(\"d['production_run']['status']\",'SUCCESS'),(\"d['abi_derivation']['status']\",'DERIVED'),(\"d['abi_derivation']['offsets_derived']>=1\",True),(\"d['lua_exec_status']\",'SUCCESS'),(\"len(d['test_output'])>0\",True),(\"d['production_run']['target_alive']\",True),(\"d['abi_derivation']['stack_intact']\",True)]")" "" "prod_control.json: schema e valores"
ck "$("$PY" -c "import json;d=json.load(open(r'$J'));print(d['callinfo_layout'][0]['offset'])")" "0x00" "layout: offset derivado por falha = 0x00"

echo "== 5b. calibração de RVA: alvo de controle não tem âncoras Luau =="
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));print(d['rva_calibration']['status'])")" "SKIPPED" "com RVA explícita a calibração é dispensada (SKIPPED)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_control.json'));bd=d['build_detection'];print(bd['version_source'],bd['rva_table_loaded'])" 2>&1)" "log False" "alvo não-Roblox: versão só do log (não confiável) e NENHUMA tabela aplicada"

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

echo "== 5i2. modo --pin: censo por pagina com hash antes/depois =="
ck "$("$SELFTEST" --pin-unit 2>&1 | grep -c 'PIN-UNIT=PASS')" 1 "pin-unit: classificacao (5 casos) + agregacao (4) + diff (2)"
OUT=$("$SELFTEST" --pin-drive "$PID" "$L" "$FC" "$FC,$LD5" "C:/Users/Administrator/work/hv-1/roblox/tool/baits/vm_pin.lua" 2>&1)
echo "$OUT" | grep -E 'MEASURE pin|^PIN status' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PIN=PASS')" 1 "pin-drive: bait executa, censo antes/depois e alvos classificados"
ck "$(echo "$OUT" | grep -m1 '^PIN bait=' | grep -c 'mudaram=0')" 1 ".text do alvo de controle: 0 pagina mudou de conteudo"
PINLINE=$(echo "$OUT" | grep -m1 '^PIN bait=')
PAGES=$(echo "$PINLINE" | grep -oE 'paginas=[0-9]+' | cut -d= -f2)
BYTES=$(echo "$PINLINE" | grep -oE 'bytes=[0-9]+' | head -1 | cut -d= -f2)
ck "$([ "${PAGES:-0}" -gt 0 ] && [ "${BYTES:-0}" -gt 100000 ] && echo 1 || echo 0)" 1 "censo leu paginas de verdade (paginas=$PAGES bytes=$BYTES)"

echo "== 5j. validacao semantica offline do luau_load (blob real, sem DataModel) =="
OUT=$("$SELFTEST" --sem-drive "$PID" "$L" "$FC" "$LD5" C:/hv/s42.luac 42 2>&1)
echo "$OUT" | grep -E 'MEASURE lv|^SEM status' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'SEM=PASS')" 1 "sem-drive: luau_load rax=0 e chunk devolve 42"
ck "$(echo "$OUT" | grep -m1 '^SEM=PASS' | grep -c 'valor=42')" 1 "sem-drive: valor medido=42 (nao e' so' rax==0)"
ck "$(echo "$OUT" | grep -m1 '^SEM ok=' | grep -E 'slots=1 .*gt=1' | wc -l)" 1 "sem-drive: janela de slots e cabecalho da gt intactos"
ck "$(echo "$OUT" | grep -m1 '^SEM ok=' | grep -c 'janela=64B')" 1 "sem-drive: janela padrao de 64 B REALMENTE lida (nao so' pedida)"
# janela grande: 4 KB abaixo do topo (256 TValues) — mede se "intacto" vale alem dos 4 slots do CallS
OUT=$("$SELFTEST" --sem-drive "$PID" "$L" "$FC" "$LD5" C:/hv/s42.luac 42 4096 2>&1)
ck "$(echo "$OUT" | grep -m1 '^SEM ok=' | grep -c 'janela=4096B(cap=4096)')" 1 "sem-drive: janela de 4096 B intacta em torno da chamada"
# controle negativo 1: esperado errado (41) tem de REPROVAR
OUT=$("$SELFTEST" --sem-drive "$PID" "$L" "$FC" "$LD5" C:/hv/s42.luac 41 2>&1)
ck "$(echo "$OUT" | grep -c 'SEM=FAIL')" 1 "controle negativo: esperado 41 reprova (valor medido 42)"
# controle negativo 2: blob curto demais -> a guarda recusa ANTES de chamar (0 chamadas ao alvo)
head -c 4 C:/hv/s42.luac > C:/hv/s42_short.luac
OUT=$("$SELFTEST" --sem-drive "$PID" "$L" "$FC" "$LD5" C:/hv/s42_short.luac 42 2>&1)
ck "$(echo "$OUT" | grep -c 'SEM=FAIL')" 1 "controle negativo: blob de 4 B reprova"
ck "$(echo "$OUT" | grep -c 'luau_load chamado')" 0 "blob curto nem chega a chamar luau_load (guarda antes da chamada)"
ck "$(tasklist | grep -c 'rcm_selftest')" 1 "alvo de controle sobrevive aos tres cenarios"

echo "== 5k. LOCAL_BOOTSTRAP: probe read-only do loader de place (fail-closed) =="
printf '<roblox!\211\255\r\n\032\n\000\000' > C:/hv/synthetic.rbxl
OUT=$(HV_ABI_CACHE=C:/hv/none_abi.json "$SELFTEST" --prod-drive "$PID" "$L" "$GT" "$FC" C:/hv/prod_lb.json C:/hv/synthetic.rbxl 2>&1)
echo "$OUT" | grep -E 'MEASURE po: local_bootstrap|PROD local_bootstrap' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'PROD local_bootstrap attempted=1')" 1 "fase local_bootstrap rodou"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_lb.json'));b=d['local_bootstrap'];print(b['ready'],b['status'] in ('NO_SYMBOL','STRINGS_ONLY','SYMBOL_UNVALIDATED','REF_ORPHAN','REF_UNVALIDATED'),b['place_file_ok'],'role' in b,'target' in b)" 2>&1)" "False True True True True" "local_bootstrap: ready=false, status nomeado, .rbxl reconhecido, role/target no JSON"
ck "$(echo "$OUT" | grep -m1 'PROD local_bootstrap' | grep -c 'ready=0')" 1 "fail-closed: ready=0 (nenhuma chamada ao loader)"
ck "$(echo "$OUT" | grep -c 'PROD=PASS')" 1 "a fase nao quebra o resto do pipeline (execucao segue)"

echo "== 5l. cliente vivo: censo por pagina READ-ONLY (sem escrita, sem chamada) =="
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  "$SELFTEST" --mem-census "$RPID" RobloxPlayerBeta.exe > C:/hv/census_live.txt 2>&1
  grep -E 'CENSUS' C:/hv/census_live.txt | sed 's/^/    /'
  ck "$(grep -c 'CENSUS=PASS' C:/hv/census_live.txt)" 1 "censo no cliente vivo terminou"
  LB=$(grep -oE 'legiveis_bytes=[0-9]+' C:/hv/census_live.txt | head -1 | cut -d= -f2)
  [ "${LB:-0}" -lt 10000000 ] && SKIP_CLIENT="cliente sem DataModel em jogo (menu/loading) - entre num jogo e re-rode"
  ck "$("$PY" -c "
import re
t=open(r'C:/hv/census_live.txt').read()
m=re.search(r'CENSUS antes: paginas=(\d+) legiveis_bytes=(\d+)',t)
p,b=int(m.group(1)),int(m.group(2))
n=re.search(r'estaveis=(\d+) mudaram=(\d+) novas=(\d+) perdidas=(\d+)',t)
print(p>20000, b>10000000, int(n.group(1))>1000, n.group(2)=='0')
" 2>&1)" "True True True True" "cliente: paginas>20k, >10 MB legiveis, >1000 estaveis, 0 paginas mudaram"
  SKIP_CLIENT=""
  ck "$(grep -c 'loadplace status=' C:/hv/census_live.txt)" 1 "varredura de LoadPlace publicou status (ascii+utf16)"
  ck "$(grep -m1 'loadplace status=' C:/hv/census_live.txt | grep -c 'role=')" 1 "censo de referencias: papel do texto publicado (role)"
  ck "$(grep -m1 'loadplace status=' C:/hv/census_live.txt | grep -cE 'status=(REF_ORPHAN|REF_UNVALIDATED|STRINGS_ONLY|NO_SYMBOL)')" 1 "censo: veredito nomeado do texto encontrado"
  ck "$(grep -m1 'loadplace status=' C:/hv/census_live.txt | grep -c 'xref=')" 1 "censo: contagem de referencias (xref lea/qword) publicada"
else
  sk "cliente Roblox ausente: censo por pagina nao roda"
fi

echo "== 5m. pipeline --run (arquivo -> blob -> luau_load -> f_call) e a fronteira do cliente =="
BAITDIR=C:/Users/Administrator/work/hv-1/roblox/tool/baits
TOOLPROBES=C:/Users/Administrator/work/hv-1/roblox/tool/probes
CLOG=$(ls -t "$HOME/AppData/Local/Roblox/logs"/*Player*.log 2>/dev/null | head -1)
LOGVER=$(basename "$CLOG" 2>/dev/null | cut -d_ -f1); LOGVER=${LOGVER:-0.747.0.7471481}   # versao que o bd_detect tira do log
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  "$SELFTEST" --svc-scan "$RPID" RobloxPlayerBeta.exe > C:/hv/svc_live.txt 2>&1
  grep -E '^SVC ' C:/hv/svc_live.txt | sed 's/^/    /'
  ck "$(grep -c '^SVC .*hits=' C:/hv/svc_live.txt)" 6 "svc-scan: 6 nomes de servico varridos no .text vivo"
  ck "$(grep -c 'hits=0 ' C:/hv/svc_live.txt)" 0 "svc-scan: nenhum dos 6 nomes ausente do .text"
  # fronteira: --run no cliente TEM de recusar antes de abrir handle
  "$HVDR" "$RPID" --run "$BAITDIR/wave_test.luau" --module RobloxPlayerBeta.exe --out C:/hv/wave_refused.json >/dev/null 2>&1
  ck "$?" 3 "--run contra o cliente protegido: exit 3 (ERROR_PROTECTED_TARGET)"
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/wave_refused.json'));print(d['status'],d['error'],d['opened_handle'])" 2>&1)" "REFUSED ERROR_PROTECTED_TARGET False" "JSON da recusa: opened_handle=false (nao tocou o alvo)"
  ck "$(tasklist | grep -c 'RobloxPlayerBeta')" 1 "cliente intacto depois da recusa"
else
  sk "sem cliente vivo: svc-scan e a recusa do --run nao rodam"
fi
OUT=$("$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
      --load-rva "$LD5" --f-call-rva "$FC" --out C:/hv/wave_control.json 2>&1)
echo "$OUT" | grep -E '^RUN|MEASURE lv: (blob|OK)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'hv_compile exit=0 blob=')" 1 "--run: compilou o .luau para blob do cliente (byte0=0x0D)"
ck "$(echo "$OUT" | grep -c 'RUN status=SUCCESS')" 1 "--run no alvo de CONTROLE: SUCCESS"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/wave_control.json'));print(d['load_rax'],d['stack_restored'],d['slots_restored'],d['gt_intact'],d['target_alive'])" 2>&1)" "0 True 1 1 True" "--run: load rax=0, topo/slots/gt intactos, alvo vivo"
# O valor 42 e' da FIXTURE (o stub do controle devolve 42 para qualquer blob): nao e' o retorno do
# wave_test.luau (que sem API devolve 55). Esta checagem fixa essa verdade em vez de esconder.
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/wave_control.json'));print(d['ret_tt'],d['ret_num'])" 2>&1)" "3 42" "--run: valor=42 e' o da fixture (blob nao e' interpretado pelo stub)"

echo "== 5n. CENSUS_VALIDATION: DataModel -> Players -> LocalPlayer (READ-ONLY) =="
# No cliente: o censo comeca no lua_State. Sem state validado ele para em NO_STATE — e e' isso que o
# JSON de producao publica (diagnosis NO_VM). A prova de que o state nao foi encontrado vem do
# state_scanner (candidatos x strong) e do proprio log de sessao do cliente.
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  "$SELFTEST" --census "$RPID" RobloxPlayerBeta.exe > C:/hv/census_gate_live.txt 2>&1
  CENSRC=$?
  grep -E '^CENSUS' C:/hv/census_gate_live.txt | sed 's/^/    /'
  ck "$CENSRC" 2 "censo no cliente: No-Go (exit 2), nao erro de ferramenta"
  ck "$(grep -c 'status=NO_STATE' C:/hv/census_gate_live.txt)" 1 "censo parou em NO_STATE (sem lua_State validado)"
  ck "$(grep -c 'gate_allow=0' C:/hv/census_gate_live.txt)" 1 "gate do censo FECHADO no cliente"
  # --run consulta o gate: recusa por contexto, nao por modulo (exit 4), e nao chama nada
  "$HVDR" "$RPID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state 0x10 \
      --load-rva 0x10 --f-call-rva 0x10 --out C:/hv/wave_gate.json >/dev/null 2>&1
  ck "$?" 4 "--run com contexto ausente: exit 4 (ERROR_CENSUS_GATE)"
  ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/wave_gate.json'));print(d['error'],d['census_status'],d['gate_status'])" 2>&1)" \
       "ERROR_CENSUS_GATE NO_GT DENY_NO_GT" "JSON do gate: estado invalido -> NO_GT -> DENY (nenhuma chamada)"
else
  sk "sem cliente vivo: CENSUS_VALIDATION no cliente nao roda"
fi
# Alvo de CONTROLE: a fixture agora tem hierarquia DataModel->Players->LocalPlayer (controle POSITIVO)
"$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 > C:/hv/census_ctl.txt 2>&1
grep -E '^CENSUS' C:/hv/census_ctl.txt | sed 's/^/    /'
ck "$(grep -c 'status=GO' C:/hv/census_ctl.txt)" 1 "controle: caminhada completa DM->Players->LocalPlayer = GO"
ck "$(grep -c 'dm_class="DataModel"' C:/hv/census_ctl.txt)" 1 "controle: classe do objeto game = DataModel"
ck "$(grep -c 'parent_off=+0x40 ok=1 unico=1 hits=1' C:/hv/census_ctl.txt)" 1 "controle: ponteiro de pai UNICO medido em +0x40 (1 hit)"
ck "$(grep -c 'user_off=+0x48 ok=1 hits=1' C:/hv/census_ctl.txt)" 1 "controle: userId da sessao medido em +0x48 (1 hit)"
ck "$(grep -c 'gate_allow=1 gate_status=ALLOW_GO' C:/hv/census_ctl.txt)" 1 "controle: gate ABERTO com censo GO"
ck "$(grep -oE 'CENSUS dump64=[0-9A-F ]{8}' C:/hv/census_ctl.txt | wc -l)" 1 "controle: dump de 64 B do LocalPlayer publicado"
# identidade negativa: userId errado tem de FECHAR o gate (prova que a checagem nao e' decorativa)
"$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 999 > C:/hv/census_ctl_bad.txt 2>&1
ck "$(grep -c 'status=LOCALPLAYER_UNVERIFIED' C:/hv/census_ctl_bad.txt)" 1 "userId errado -> LOCALPLAYER_UNVERIFIED"
ck "$(grep -c 'gate_allow=0' C:/hv/census_ctl_bad.txt)" 1 "userId errado -> gate FECHADO"
# gt inexistente -> NO_GT (ramo distinto, com motivo proprio)
"$SELFTEST" --census "$PID" rcm_selftest.exe 0x10 > C:/hv/census_gate_nogt.txt 2>&1
ck "$(grep -c 'status=NO_GT' C:/hv/census_gate_nogt.txt)" 1 "gt ilegivel -> NO_GT"

echo "== 5o. Identity Debounce: ALLOW_BY_VM_STATUS -> ALLOW_GO com prova de identidade =="
# (a) GO imediato: fixture com LocalPlayer pronto -> 1 tentativa, debounce 0
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --user-id 4242424242 --vm-status VM_COM_ANCORA \
    --out C:/hv/db_go.json >/dev/null 2>&1
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/db_go.json'));print(d['gate_status'],d['census_attempts'],d['debounce_ms'],d['census_promoted'])" 2>&1)" \
   "ALLOW_GO 1 0 False" "GO imediato: 1 tentativa, sem debounce"

# (b) PROMOCAO: LocalPlayer tardio -> o debounce re-caminha o censo e promove
start_victim 1200   # LP tardio DENTRO do orcamento do debounce (2000 ms): promove com ~800 ms de folga
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --user-id 4242424242 --vm-status VM_COM_ANCORA \
    --out C:/hv/db_promo.json 2>&1 | grep -E 'CENSUS (DEBOUNCING tentativa=1 |PROMOVIDO|debounce)' | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/db_promo.json'));print(d['status'],d['gate_status'],d['census_promoted'],d['census_attempts']>1,d['debounce_ms']>500,d['census_us']>0)" 2>&1)" \
   "SUCCESS ALLOW_GO True True True True" "promocao: ALLOW_BY_VM_STATUS -> ALLOW_GO com N tentativas e census_us>0"

# (c) TIMEOUT: LocalPlayer nunca chega -> DENY_TIMEOUT e nenhuma chamada ao alvo
start_victim 60000
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --user-id 4242424242 --vm-status VM_COM_ANCORA \
    --debounce-ms 1200 --out C:/hv/db_timeout.json >/dev/null 2>&1
ck "$?" 4 "timeout do debounce: exit 4 (nao executa)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/db_timeout.json'));print(d['error'],d['gate_status'],d['census_attempts']>=8,d['census_promoted'])" 2>&1)" \
   "ERROR_CENSUS_TIMEOUT DENY_TIMEOUT True False" "timeout: erro nomeado, >=8 tentativas, sem promocao"
ck "$(tasklist | grep -c 'rcm_selftest')" 1 "alvo vivo apos o timeout"

# (d) FALLBACK: sem LocalPlayer, --no-player-dep aceita contexto minimo (DM+Workspace+ReplicatedStorage)
start_victim 60000
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --vm-status VM_COM_ANCORA --no-player-dep \
    --debounce-ms 1500 --out C:/hv/db_minctx.json 2>&1 | grep -E 'CENSUS (fallback|min_context)' | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/db_minctx.json'));print(d['status'],d['gate_status'],d['min_context'],d['census_promoted'],d['parent_off']=='0x0')" 2>&1)" \
   "SUCCESS ALLOW_MIN_CONTEXT 1 False True" "fallback: ALLOW_MIN_CONTEXT com identidade AUSENTE (parent_off=0)"
# sem a flag o mesmo cenario NAO passa (o fallback tem de ser opt-in)
start_victim 60000
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --vm-status VM_COM_ANCORA --debounce-ms 800 \
    --out C:/hv/db_nofallback.json >/dev/null 2>&1
ck "$?" 4 "sem --no-player-dep o mesmo cenario e' recusado"

echo "== 5p. CI dinamico (version.json), place_id e oraculo de dependencia =="
# (a) version.json -> nome da nota montado por template (nada de versao fixa no script)
VJ=$(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' /c/Users/Administrator/work/hv-1/version.json | head -1)
ck "$([ -n "$VJ" ] && echo 1 || echo 0)" 1 "version.json legivel (version=$VJ)"
ck "$(ls /c/Users/Administrator/work/hv-1/release-notes-v$VJ.md 2>/dev/null | wc -l)" 1 "nota da versao corrente existe (v$VJ)"
ck "$(grep -c 'notes_template' /c/Users/Administrator/work/hv-1/version.json)" 1 "version.json traz o template do nome da nota"
ck "$(grep -c 'NOTES=release-notes-v' /c/Users/Administrator/work/hv-1/scripts/run_tests.sh)" 0 "run_tests.sh sem versao fixa de nota"

# (b) place_id: leitura pelo log do cliente + politica (0 -> 5000, >0 -> 2000, desconhecido -> 5000)
if client_dm_readable; then
  "$SELFTEST" --place-id > C:/hv/place_live.txt 2>&1
  grep -E '^PLACE' C:/hv/place_live.txt | sed 's/^/    /'
  ck "$(grep -c 'known=1' C:/hv/place_live.txt)" 1 "place_id lido do log da sessao viva (known=1)"
  ck "$("$PY" -c "
import re;t=open(r'C:/hv/place_live.txt').read()
p=int(re.search(r'place_id=(\d+)',t).group(1)); to=int(re.search(r'timeout_ms=(\d+)',t).group(1))
print((p>0 and to==2000) or (p==0 and to==5000))" 2>&1)" "True" "politica: place_id>0 -> timeout 2000 ms"
else
  sk "cliente sem DataModel legivel (menu/loading): leitura de place_id pelo log nao roda"
fi
ck "$("$SELFTEST" --place-id C:/hv/dir_que_nao_existe 2>&1 | grep -c 'known=0 timeout_ms=5000')" 1 "log ausente -> desconhecido -> 5000 ms (conservador)"

# (c) oraculo de dependencia: tabela de CONSTANTES, nao texto (blobs gerados aqui, suite auto-contida)
printf 'return 42\n' > C:/hv/s_dep_no.lua
printf 'local lp = game:GetService("Players").LocalPlayer\nreturn lp and 1 or 0\n' > C:/hv/s_dep_yes.lua
"$HV/hv_compile.exe" C:/hv/s_dep_no.lua C:/hv/s_dep_no.luac client >/dev/null 2>&1
"$HV/hv_compile.exe" C:/hv/s_dep_yes.lua C:/hv/s_dep_yes.luac client >/dev/null 2>&1
"$SELFTEST" --dep-scan C:/hv/s_dep_no.luac > C:/hv/dep_no.txt 2>&1
"$SELFTEST" --dep-scan C:/hv/s_dep_yes.luac > C:/hv/dep_yes.txt 2>&1
grep -E '^DEP ' C:/hv/dep_no.txt C:/hv/dep_yes.txt | sed 's/^/    /'
ck "$(grep -c 'DEP=NO' C:/hv/dep_no.txt)" 1 "blob 'return 42': sem dependencia (0 constantes)"
ck "$(grep -c 'DEP=YES' C:/hv/dep_yes.txt)" 1 "blob com LocalPlayer: dependencia detectada"
ck "$(grep -m1 '^DEP ' C:/hv/dep_yes.txt | grep -c 'keys="Players,LocalPlayer"')" 1 "chaves identificadas na tabela de constantes"
# a mesma varredura tem de valer para o blob CRU (constantes identicas) e nao pode casar texto solto
"$HV/hv_compile.exe" C:/hv/s_dep_yes.lua C:/hv/s_dep_yes_raw.luac raw >/dev/null 2>&1
ck "$("$SELFTEST" --dep-scan C:/hv/s_dep_yes_raw.luac 2>&1 | grep -c 'DEP=YES')" 1 "blob RAW: mesma dependencia (constantes, nao bytes de opcode)"
printf 'local s = "isto nao e Players nem LocalPlayer"\nreturn #s\n' > C:/hv/s_dep_txt.lua
"$HV/hv_compile.exe" C:/hv/s_dep_txt.lua C:/hv/s_dep_txt.luac client >/dev/null 2>&1
ck "$("$SELFTEST" --dep-scan C:/hv/s_dep_txt.luac 2>&1 | grep -c 'DEP=NO')" 1 "string que so' PARECE chave nao dispara dependencia"

# (d) override: --no-player-dep + bytecode dependente -> WARNING e modo estrito
#     (victim novo: a identidade tem de estar pronta, senao o regime estrito nem chega a GO)
start_victim
# a identidade agora tem de ser CERTIFICADA pelo registro de instancias (UserId + Parent) alem do censo
DMFX=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
OUT=$("$HVDR" "$PID" --run "$BAITDIR/wave_player.luau" --module rcm_selftest.exe --state "$L" \
      --load-rva "$LD5" --f-call-rva "$FC" --user-id 4242424242 --vm-status VM_COM_ANCORA \
      --dm-va "$DMFX" --dm-place-off 0x1A0 --dm-children-off 0x70 --place-id 987654321 \
      --no-player-dep --out C:/hv/dep_override.json 2>&1)
echo "$OUT" | grep -E 'WARNING|RUN dep|CENSUS (status|debounce)' | sed 's/^/    /'
ck "$(echo "$OUT" | grep -c 'WARNING: Player dependency detected in bytecode; overriding --no-player-dep')" 1 "override avisado no stdout"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/dep_override.json'));print(d['dependency_override'],d['dependency_keys'],d['gate_status'])" 2>&1)" \
   "True Players,LocalPlayer,Character,PlayerGui ALLOW_GO" "JSON: override=true, chaves e regime estrito (ALLOW_GO)"
# ... e SEM prova de identidade (sem --dm-va/--uid) o dep=1 tem de ser RECUSADO com motivo nomeado
start_victim
"$HVDR" "$PID" --run "$BAITDIR/wave_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --vm-status VM_COM_ANCORA \
    --no-player-dep --out C:/hv/dep_nocert.json > C:/hv/dep_nocert.log 2>&1
ck "$?" 4 "dep=1 sem prova de identidade: exit 4"
ck "$(grep -m1 -c 'DENY_NO_PLAYER' C:/hv/dep_nocert.log)" 1 "motivo nomeado: DENY_NO_PLAYER"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/dep_nocert.json'));print(d['error'],d['player_required'],d['player_certified'])" 2>&1)" \
   "ERROR_NO_PLAYER True False" "JSON: ERROR_NO_PLAYER com player_required/certified"
# ... e com o script sem dependencia o fallback continua valendo (flag preservada)
start_victim 60000
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --vm-status VM_COM_ANCORA --no-player-dep \
    --debounce-ms 1500 --out C:/hv/dep_nodep.json >/dev/null 2>&1
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/dep_nodep.json'));print(d['dependency_override'],d['gate_status'],d['dependency_keys'])" 2>&1)" \
   "False ALLOW_MIN_CONTEXT -" "script sem dependencia: --no-player-dep preservado (ALLOW_MIN_CONTEXT)"

# (e) overhead medido do scanner (blobs de ~10 KB e ~100 KB gerados agora)
for pair in "10:300" "100:2700"; do
  KB=${pair%%:*}; N=${pair##*:}
  "$PY" -c "
n=$N
open(r'C:/hv/b_scan.lua','w').write('local t = {}\n' + ''.join('t[%d] = \"hv_pad_%05d\"\n' % (i,i) for i in range(n)) + 'return #t\n')"
  "$HV/hv_compile.exe" C:/hv/b_scan.lua C:/hv/b_scan.luac client >/dev/null 2>&1
  "$SELFTEST" --dep-scan C:/hv/b_scan.luac > C:/hv/b_scan_$KB.txt 2>&1
  echo "    $(grep -E '^DEP ' C:/hv/b_scan_$KB.txt)"
done
ck "$("$PY" -c "
import re
a=open(r'C:/hv/b_scan_10.txt').read(); b=open(r'C:/hv/b_scan_100.txt').read()
ua=int(re.search(r'us=(\d+)',a).group(1)); ub=int(re.search(r'us=(\d+)',b).group(1))
sa=int(re.search(r'blob=(\d+)',a).group(1)); sb=int(re.search(r'blob=(\d+)',b).group(1))
print(ua>=1, ub>=ua, ub<5000, sb>5*sa)" 2>&1)" "True True True True" "scanner: us>0, cresce com o blob e fica abaixo de 5 ms"

echo "== 5q. place_id por memoria, oraculo de concatenacao e localizacao de erro =="
# (a) place_id da MEMORIA: descoberta do offset por igualdade com a referencia, depois leitura direta
rm -f C:/hv/place_off.json
start_victim
"$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 > C:/hv/pid_mem.txt 2>&1
grep -E '^CENSUS place_mem' C:/hv/pid_mem.txt | sed 's/^/    /'
ck "$(grep -c 'ok=1 value=987654321 off=0x1A0' C:/hv/pid_mem.txt)" 1 "place_id lido da memoria do DataModel (offset +0x1A0 medido)"
ck "$(grep -c 'timeout_ms=2000' C:/hv/pid_mem.txt)" 1 "mem_place_id>0 -> timeout 2000 ms"
ck "$(test -f C:/hv/place_off.json && echo 1 || echo 0)" 1 "offset medido foi cacheado (place_off.json)"
# divergencia: hint diferente do valor da memoria -> memoria vence e div=1
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --user-id 4242424242 --place-id 111 \
    --out C:/hv/pid_div.json 2>&1 | grep -E 'RUN place_id=' | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/pid_div.json'));print(d['place_id'],d['mem_place_id'],d['place_id_source'],d['place_id_divergence'],d['applied_timeout_ms'])" 2>&1)" \
   "987654321 987654321 memory True 2000" "memoria vence o hint e a divergencia e' publicada"
# (b) oraculo de CONCATENACAO: unit test com blob sintetico (LOADK+CONCAT) e controle negativo
"$SELFTEST" --concat-unit > C:/hv/concat_unit.txt 2>&1; CU=$?
grep -E 'CONCAT-UNIT' C:/hv/concat_unit.txt | sed 's/^/    /'
ck "$CU" 0 "concat-unit: LOADK+CONCAT casa 'concat:LocalPlayer' e o controle negativo nao casa"
# achado medido: o compilador DOBRA concatenacao de literais -> vira constante (o scanner de constantes ja' pega)
printf 'local a, b = "Lo", "calPlayer"\nif #a > 0 then return a .. b end\nreturn 0\n' > C:/hv/fold.lua
"$HV/hv_compile.exe" C:/hv/fold.lua C:/hv/fold.luac client >/dev/null 2>&1
ck "$("$SELFTEST" --dep-scan C:/hv/fold.luac 2>&1 | grep -m1 '^DEP ' | grep -c 'dep=1 parse_error=0 keys="LocalPlayer"')" 1 "literal 'Lo'..'calPlayer' e' dobrado: aparece como CONSTANTE LocalPlayer"
ck "$("$SELFTEST" --concat-scan C:/hv/fold.luac 2>&1 | grep -m1 '^CONCAT ' | grep -c 'sites=0')" 1 "literal dobrado nao gera LOP_CONCAT (sites=0)"
# (c) erro de sintaxe: linha/coluna do Parser do Luau, JSON valido
printf 'local a = 1\nlocal b = = a\nreturn b\n' > C:/hv/bad_syn.luau
"$HVDR" "$PID" --run C:/hv/bad_syn.luau --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --out C:/hv/parse_loc.json >/dev/null 2>&1
ck "$?" 1 "erro de sintaxe: exit 1"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/parse_loc.json'));print(d['error'],d['parse_error_line'],d['parse_error_col'],len(d['parse_error_msg'])>10)" 2>&1)" \
   "ERROR_COMPILE 2 10 True" "JSON valido com linha=2 coluna=10 e mensagem"
# (d) overhead do scanner de concatenacao (blob ~100 KB gerado aqui)
"$PY" -c "
n=2700
open(r'C:/hv/big_concat.lua','w').write('local t = {}\n' + ''.join('t[%d] = \"hv_pad_%05d\"\n' % (i,i) for i in range(n)) + 'return #t\n')"
"$HV/hv_compile.exe" C:/hv/big_concat.lua C:/hv/big_concat.luac client >/dev/null 2>&1
ck "$("$SELFTEST" --concat-scan C:/hv/big_concat.luac 2>&1 | grep -cE 'us=[0-9]+')" 1 "concat-scan roda em blob de 100 KB"
CONCAT_US=$("$SELFTEST" --concat-scan C:/hv/big_concat.luac 2>&1 | grep -oE 'us=[0-9]+' | cut -d= -f2)
CONST_US=$("$SELFTEST" --dep-scan C:/hv/big_concat.luac 2>&1 | grep -oE 'us=[0-9]+' | cut -d= -f2)
echo "    concat_us=$CONCAT_US const_us=$CONST_US (blob $(stat -c%s C:/hv/big_concat.luac) B)"
ck "$([ "${CONCAT_US:-0}" -ge 1 ] && [ "${CONCAT_US:-0}" -lt 5000 ] && echo 1 || echo 0)" 1 "overhead do concat < 5 ms em 100 KB"

echo "== 5r. DM_FUNCIONAL por conteudo (sem teste de classe) e timeout pela memoria =="
rm -f C:/hv/place_off.json
start_victim
DMV=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
ck "$([ -n "$DMV" ] && echo 1 || echo 0)" 1 "DM da fixture resolvido pelo censo (dm=$DMV)"
"$SELFTEST" --dm-functional "$PID" "$DMV" 987654321 0x1A0 0x70 Players > C:/hv/dmf_fix.txt 2>&1
grep -E '^DMFUNC ' C:/hv/dmf_fix.txt | sed 's/^/    /'
ck "$(grep -m1 '^DMFUNC dm=' C:/hv/dmf_fix.txt | grep -c 'filhos=3 servico=Players')$(grep -m1 '^DMFUNC dm=' C:/hv/dmf_fix.txt | grep -c 'functional=1')" 11 "DM_FUNCIONAL: selo + vetor (3 filhos) + filho Players = YES"
ck "$("$SELFTEST" --dm-functional "$PID" "$DMV" 4242 0x1A0 0x70 Players 2>&1 | grep -m1 '^DMFUNC why' | grep -c 'selo=0')" 1 "place esperado errado -> selo=0 (refuta)"
ck "$("$SELFTEST" --dm-functional "$PID" "$DMV" 987654321 0x1A0 0x70 NaoExiste 2>&1 | grep -m1 '^DMFUNC why' | grep -c 'nao achei o filho')" 1 "servico inexistente -> refuta por conteudo"
# timeout EXCLUSIVAMENTE pela memoria (dm_funcional), sem depender do log
"$HVDR" "$PID" --run "$BAITDIR/wave_test.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --dm-va "$DMV" --dm-place-off 0x1A0 --dm-children-off 0x70 \
    --place-id 987654321 --out C:/hv/dmf_mem.json 2>&1 | grep -E 'RUN (dm_func|place_id=)' | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/dmf_mem.json'));print(d['place_id_source'],d['place_id'],d['applied_timeout_ms'])" 2>&1)" \
   "memory 987654321 2000" "place_id e timeout vem da memoria (fonte=memory, 2000 ms)"
ck "$("$PY" -c "print(__import__('json').load(open(r'C:/hv/dmf_mem.json'))['applied_timeout_ms']==2000)" 2>&1)" "True" "mem_place_id>0 -> 2000 ms"

# cliente vivo: DERIVA o endereco do DM (cadeia por execucao) e valida por conteudo
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  CLOG=$(ls -t "$HOME/AppData/Local/Roblox/logs"/*Player*.log 2>/dev/null | head -1)
  PLACE="${HV_PLACE:-$(grep -oE 'placeid:[0-9]+' "$CLOG" 2>/dev/null | tail -1 | cut -d: -f2)}"
  UIDS="${HV_UID:-$(grep -oE 'userid:[0-9]+' "$CLOG" 2>/dev/null | tail -1 | cut -d: -f2)}"
  echo "    cliente pid=$RPID place=$PLACE user=$UIDS"
  if [ -n "${PLACE:-}" ] && [ -n "${UIDS:-}" ]; then
    # v1.45: teto de 200 s era um sorteio — medido 199 s de wall para dm_derive.py nesta sessao (rc=0 por
    # 1 s de margem; na rodada anterior estourou com rc=124 e derrubou o check "derivacao terminou"). 400 s
    # da' ~2x de folga sobre a medicao. O DM_FUNCIONAL nao depende mais desta derivacao sozinha (v1.42:
    # functional=1 testado tambem no DM do `hv2ctl probe`, que e' certificado por conteudo).
    timeout 400 "$PY" "$TOOLPROBES/dm_derive.py" "$RPID" "$PLACE" "$UIDS" RobloxPlayerBeta.exe C:/hv/derive.json > C:/hv/derive.log 2>&1
    DERR=$?
    grep -E 'cadeia:' C:/hv/derive.log | sed 's/^/    /'
    LOFF=$(grep -oE 'off_placeId=0x[0-9A-Fa-f]+' C:/hv/derive.log | head -1 | cut -d= -f2); LOFF=${LOFF:-0x368}
    echo "    offset do placeId desta build: $LOFF"
    LIVE_DM=$("$PY" -c "import json;d=json.load(open(r'C:/hv/derive.json'));print(d.get('sc',''))" 2>&1)
    ck "$DERR" 0 "derivacao da cadeia no cliente vivo terminou (exit 0)"
    ck "$([ -n "$LIVE_DM" ] && echo 1 || echo 0)" 1 "endereco do DM derivado por execucao ($LIVE_DM)"
    if [ -n "$LIVE_DM" ]; then
      # v1.42 D5: este check estava vermelho por DOIS erros de instrumento, medidos nesta build:
      #   (a) o offset dos FILHOS no cliente vivo e' 0x70 (medido: filhos=298, Players idx=32 no DM
      #       certificado por conteudo); 0x280 devolvia filhos=0 nos DOIS candidatos;
      #   (b) a derivacao pode eleger um FALSO POSITIVO — objeto com o placeId em +0x58 mas 0 filhos — e o
      #       selo isolado nao distingue (place=70436455086277 selo=1, filhos=0). Agora um DM so' vale com
      #       functional=1, testado em DUAS fontes independentes: o derivado e o do `hv2ctl probe`
      #       (certificado por conteudo). O offset do placeId que vale e' o que PRODUZIU functional=1 (0x1A0
      #       no DM real, medido; 0x58 no falso positivo, que nao tem filhos).
      OUT=""
      DMP=$("$HV/hv2ctl.exe" probe "$RPID" 2>/dev/null | grep -oE '"datamodel":"0x[0-9A-Fa-f]+"' | cut -d'"' -f4)
      for CAND in "$LIVE_DM" "${DMP:-}"; do
        [ -n "$CAND" ] || continue
        O=$("$SELFTEST" --dm-functional "$RPID" "$CAND" "$PLACE" 0x1A0 0x70 Players 2>&1)
        OUT="$O"
        case "$O" in
          *functional=1*)
            echo "    DM certificado por conteudo: $CAND (fonte=$([ "$CAND" = "$LIVE_DM" ] && echo derivacao || echo hv2ctl-probe))"
            LIVE_DM="$CAND"; LOFF=0x1A0; break;;
        esac
      done
      echo "$OUT" | grep -E '^DMFUNC dm=' | sed 's/^/    /'
      ck "$(echo "$OUT" | grep -m1 '^DMFUNC dm=' | grep -c 'functional=1')" 1 "cliente vivo: DM_FUNCIONAL YES (selo placeId + vetor de filhos + filho Players; offsets medidos 0x1A0/0x70)"
      ck "$(echo "$OUT" | grep -m1 '^DMFUNC dm=' | grep -c "off_place=$LOFF")" 1 "cliente vivo: offset do placeId medido (desta build)"
      "${SELFTEST}" --dm-functional "$RPID" "$LIVE_DM" "$PLACE" "$LOFF" 0x70 Players 2>&1            | grep -oE 'servico_va=0x[0-9A-F]+' | head -1 | cut -d= -f2 > C:/hv/live_svc.txt
      echo "$LIVE_DM" > C:/hv/live_dm.txt
      echo "$PLACE" > C:/hv/live_place.txt
      echo "$UIDS" > C:/hv/live_uid.txt
    fi
  else
    sk "log do cliente sem placeid/userid: derivacao no cliente nao rodou"
  fi
else
  sk "sem cliente vivo: derivacao da cadeia no cliente nao roda"
fi

echo "== 5s. LocalPlayer pelo REGISTRO DE INSTANCIAS (varredura do PlayerList/campos) =="
start_victim
DMF=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
SVCF=$("$SELFTEST" --dm-functional "$PID" "$DMF" 987654321 0x1A0 0x70 Players 2>&1 | grep -oE 'servico_va=0x[0-9A-F]+' | head -1 | cut -d= -f2)
"$SELFTEST" --find-player "$PID" "$SVCF" 4242424242 > C:/hv/pl_fix.txt 2>&1
grep -E '^PLAYER ' C:/hv/pl_fix.txt | sed 's/^/    /'
ck "$(grep -m1 '^PLAYER certified' C:/hv/pl_fix.txt | grep -c 'certified=1')" 1 "fixture: LocalPlayer CERTIFICADO (UserId + Parent)"
ck "$(grep -m1 '^PLAYER certified' C:/hv/pl_fix.txt | grep -c 'off_uid=0x48 off_parent=0x40')" 1 "fixture: offsets medidos (uid +0x48, parent +0x40)"
ck "$(grep -m1 '^PLAYER why' C:/hv/pl_fix.txt | grep -c 'campos=24')" 1 "fixture: varredura por campos (24 campos do servico)"
ck "$("$SELFTEST" --find-player "$PID" "$SVCF" 999 2>&1 | grep -m1 '^PLAYER why' | grep -c 'NAO CERTIFICADO')" 1 "fixture: uid errado -> NAO CERTIFICADO (o selo e' o UserId)"
# fail-closed: script dep=1 com uid errado NAO roda (mesmo na bancada) e o JSON sai com os campos
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L"     --load-rva "$LD5" --f-call-rva "$FC" --dm-va "$DMF" --dm-place-off 0x1A0 --dm-children-off 0x70     --uid 999 --place-id 987654321 --out C:/hv/pl_deny2.json > C:/hv/pl_deny2.log 2>&1
ck "$?" 4 "dep=1 + uid errado -> RUN=REFUSED (exit 4)"
ck "$(grep -c 'DENY_NO_PLAYER' C:/hv/pl_deny2.log)" 1 "gate DENY_NO_PLAYER impresso"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/pl_deny2.json'));print(d['error'],d['player_required'],d['player_certified'])" 2>&1)"    "ERROR_NO_PLAYER True False" "JSON de recusa valido com player_required/player_certified"
# positivo: uid correto -> roda e o JSON registra a certificacao
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L"     --load-rva "$LD5" --f-call-rva "$FC" --dm-va "$DMF" --dm-place-off 0x1A0 --dm-children-off 0x70     --uid 4242424242 --place-id 987654321 --out C:/hv/pl_ok2.json > C:/hv/pl_ok2.log 2>&1
ck "$(grep -c 'RUN status=SUCCESS' C:/hv/pl_ok2.log)" 1 "dep=1 + uid correto -> chunk executado (valor=42)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/pl_ok2.json'));print(d['player_certified'],d['player_off_uid'],d['player_off_parent'],d['ret_num'])" 2>&1)"    "True 0x48 0x40 42" "JSON de sucesso: player_certified + offsets + retorno 42"
# cliente vivo: certifica o LocalPlayer do jogo ABERTO (derivacao + varredura no pid real)
if [ -f C:/hv/live_dm.txt ] && client_dm_readable; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  LDM=$(cat C:/hv/live_dm.txt); LSVC=$(cat C:/hv/live_svc.txt); LUID=$(cat C:/hv/live_uid.txt)
  echo "    cliente pid=$RPID dm=$LDM players=$LSVC uid=$LUID"
  "$SELFTEST" --find-player "$RPID" "$LSVC" "$LUID" 0x8000 > C:/hv/pl_live.txt 2>&1
  grep -E '^PLAYER ' C:/hv/pl_live.txt | sed 's/^/    /'
  ck "$(grep -m1 '^PLAYER certified' C:/hv/pl_live.txt | grep -c 'certified=1')" 1 "cliente vivo: LocalPlayer CERTIFICADO (UserId + Parent + nome)"
  ck "$(grep -m1 '^PLAYER why' C:/hv/pl_live.txt | grep -c 'com_uid=1')" 1 "cliente vivo: exatamente 1 objeto com o UserId na janela do servico"
else
  sk "cliente sem DataModel legivel (menu/loading): certificacao do LocalPlayer no cliente nao rodou"
fi

echo "== 5t. Sistema de Gestao de Assinaturas (mapa por build, derivacao por throw, uid da memoria) =="
SIGREAL=/c/Users/Administrator/work/hv-1/build_signatures.json
"$SELFTEST" --builds C:/Users/Administrator/work/hv-1/build_signatures.json > C:/hv/sigs.txt 2>&1
grep -E '^BUILD id=' C:/hv/sigs.txt | sed 's/^/    /'
ck "$(grep -m1 '^BUILDS ' C:/hv/sigs.txt | grep -oE 'n=[0-9]+')" "n=5" "mapa carrega 5 entradas (0.748 + alias + 0.747 + alias do log + 0.746)"
ck "$(grep -m1 '^BUILD id=0.747.0.377' C:/hv/sigs.txt | grep -c 'throw=0x266A470 rawrun=0x266A440 f_call=0x268D6F0')" 1 "entrada 0.747 traz os RVAs medidos no mapa"
ck "$(grep -m1 '^BUILD id=0.746.0.55699' C:/hv/sigs.txt | grep -c 'off_uid=?0x0 off_parent=?0x0')" 1 "0.746 publica null no que NAO foi medido (nao inventa offset)"
# mapa de teste sem a build do cliente + mapa de bancada com os offsets da fixture
"$PY" -c "
import json,io
d=json.load(open(r'C:/Users/Administrator/work/hv-1/build_signatures.json'))
d['builds']=[b for b in d['builds'] if b['build_id']=='0.746.0.55699']
io.open(r'C:/hv/sig_sem_747.json','w',encoding='utf-8').write(json.dumps(d,indent=2))
fix={'builds':[{'build_id':'$LOGVER','hash':'fixture','off_place_id':416,'off_children':112,'off_uid':72,'off_parent':64,'throw_rva':None,'rawrun_rva':None,'f_call_rva':None,'measured':'entrada de BANCADA (offsets da fixture)'}]}
io.open(r'C:/hv/sig_fix.json','w',encoding='utf-8').write(json.dumps(fix,indent=2))
print('mapas de teste criados')" 2>&1 | sed 's/^/    /'
start_victim
DMFS=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
# (a) build fora do mapa -> fail-closed nomeado, nada chamado no alvo
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_sem_747.json --sig-strict-build \
    --out C:/hv/unk.json > C:/hv/unk.log 2>&1
RC=$?
ck "$RC" 5 "build desconhecida -> exit 5 (fail-closed)"
grep -E 'RUN=REFUSED ERROR_UNKNOWN_BUILD' C:/hv/unk.log | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/unk.json'));print(d['error'],d['gate_status'])" 2>&1)" \
   "ERROR_UNKNOWN_BUILD DENY_UNKNOWN_BUILD" "JSON nomeia ERROR_UNKNOWN_BUILD"
# (b) mapa manda nos offsets + uid da MEMORIA vence o --uid errado
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_fix.json --sig-strict-build \
    --dm-va "$DMFS" --uid 999 --out C:/hv/vmw.json > C:/hv/vmw.log 2>&1
grep -E 'RUN sig: off_place|MEASURE uid|WARNING_UID_MISMATCH|RUN status' C:/hv/vmw.log | sed 's/^/    /'
ck "$(grep -c 'RUN sig: off_place=0x1A0 off_children=0x70' C:/hv/vmw.log)" 1 "offsets aplicados PELO MAPA (0x1A0/0x70)"
ck "$(grep -c 'WARNING_UID_MISMATCH' C:/hv/vmw.log)" 1 "--uid errado -> WARNING_UID_MISMATCH"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/vmw.json'));print(d['player_uid_memory'],d['player_uid_hint'],d['uid_mismatch'])" 2>&1)" \
   "4242424242 999 True" "uid da MEMORIA (4242424242) venceu o hint (999) e ficou no JSON"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/vmw.json'));print(d['status'],d['player_certified'],d['signature_source'],d['ret_num'])" 2>&1)" \
   "SUCCESS True map 42" "com o uid da memoria o chunk roda (mapa como fonte das assinaturas)"
# (c) cliente vivo: derivacao pela ancora do throw (proximidade + xref), comparada com o mapa
if tasklist | grep -qi 'RobloxPlayerBeta'; then
  RPID=$(tasklist | grep -i RobloxPlayerBeta | head -1 | awk '{print $2}')
  timeout 600 "$SELFTEST" --derive-vm "$RPID" RobloxPlayerBeta.exe C:/Users/Administrator/work/hv-1/build_signatures.json > C:/hv/derivevm.txt 2>&1
  grep -E '^DERIVE' C:/hv/derivevm.txt | sed 's/^/    /'
  [ "${LB:-0}" -lt 10000000 ] && SKIP_CLIENT="cliente sem DataModel em jogo (menu/loading) - entre num jogo e re-rode"
  ck "$(grep -c '^DERIVE=OK' C:/hv/derivevm.txt)" 1 "throw/rawrun/f_call derivados no cliente vivo"
  ck "$(grep -m1 '^DERIVE throw=' C:/hv/derivevm.txt | grep -cE 'throw=0x[0-9A-F]+\(hits=1\) rawrun=0x[0-9A-F]+\(hits=[0-9]')" 1 "throw com 1 hit; rawrun resolvido (unicidade ou delta)"
  ck "$(grep -m1 '^DERIVE throw=' C:/hv/derivevm.txt | grep -c 'delta=-48')" 1 "rawrun a throw-0x30 (delta do mapa)"
  ck "$(grep -m1 '^DERIVE throw=' C:/hv/derivevm.txt | grep -c 'aob_hits=3 xref=1')" 1 "f_call desambiguado por xref (AOB tinha 3 hits)"
  ck "$(grep -m1 '^DERIVE throw=' C:/hv/derivevm.txt | grep -c 'mapa=IGUAL')" 1 "derivacao == mapa (fail-closed se divergir)"
  SKIP_CLIENT=""
else
  sk "sem cliente vivo: derivacao por ancora nao rodou"
fi

echo "== 5u. Day-1: auto-calibracao, persistencia do mapa, alias de build e stress de reboot =="
# (a) persistencia: entrada nova entra no mapa e o mapa continua JSON valido
cp /c/Users/Administrator/work/hv-1/build_signatures.json C:/hv/sig_persist.json
"$SELFTEST" --sig-append C:/hv/sig_persist.json 0.999.0.test 0x111 0x222 0x333 -48 > C:/hv/sigapp.txt 2>&1
grep -E 'SIGAPPEND' C:/hv/sigapp.txt | sed 's/^/    /'
ck "$(grep -m1 'SIGAPPEND=' C:/hv/sigapp.txt)" "SIGAPPEND=OK" "entrada nova gravada e recarregada (persistencia)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/sig_persist.json'));print(len(d['builds']),d['builds'][-1]['build_id'],d['builds'][-1]['throw_rva'])" 2>&1)" \
   "6 0.999.0.test 273" "mapa apos append: 6 builds, JSON valido, RVAs derivados dentro"
# (b) auto-calibracao que FALHA (alvo sem as AOBs) -> erro nomeado + exit 5
start_victim
DMA=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_sem_747.json --sig-strict-build \
    --dm-va "$DMA" --out C:/hv/d1_autocal.json > C:/hv/d1_autocal.log 2>&1
RC=$?
ck "$RC" 5 "auto-calibracao falhou -> exit 5 (nao executa)"
grep -E 'RUN auto-calib' C:/hv/d1_autocal.log | sed 's/^/    /'
ck "$(grep -c 'auto-calibracao falhou: ERROR_DERIVE_INCOMPLETE' C:/hv/d1_autocal.log)" 1 "o log nomeia a etapa que falhou"
ck "$(grep -m1 'RUN auto-calib: throw=' C:/hv/d1_autocal.log | grep -cE 'throw=0x0\(hits=[2-9]')" 1 "AOB do throw repete na bancada (hits>=2) -> unicidade recusa (fail-closed)"
# (c) alias de build: a versao do log resolve para o hash REAL da build (lido do mapa)
HASHLOG=$("$PY" -c "import json;d=json.load(open(r'C:/Users/Administrator/work/hv-1/build_signatures.json'));print(next((x['hash'] for x in d['builds'] if x['build_id']=='$LOGVER' and x.get('hash')), 'desconhecido'))" 2>&1)
"$PY" -c "
import json,io
m={'builds':[{'build_id':'$LOGVER','hash':'$HASHLOG','off_place_id':416,'off_children':112,
              'off_uid':72,'off_parent':64,'throw_rva':None,'rawrun_rva':None,'f_call_rva':None,
              'measured':'alias de teste (offsets da bancada, hash real do cliente)'}]}
io.open(r'C:/hv/sig_alias.json','w',encoding='utf-8').write(json.dumps(m,indent=2))" 2>&1 | sed 's/^/    /'
start_victim
DMB=$("$SELFTEST" --census "$PID" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
"$HVDR" "$PID" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_alias.json --sig-strict-build \
    --dm-va "$DMB" --out C:/hv/alias.json > C:/hv/alias.log 2>&1
grep -E 'RUN sig: build=|RUN sig: off_place' C:/hv/alias.log | sed 's/^/    /'
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/alias.json'));print(d['signature_build'],d['signature_hash'],d['signature_source'])" 2>&1)" \
   "$LOGVER $HASHLOG map" "alias resolve para o hash do cliente e a fonte e' o mapa"
# (d) stress REBOOT: PID muda, certificacao e place_id continuam
start_victim
P1=$PID; L1=$L
"$HVDR" "$P1" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L1" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_fix.json --sig-strict-build \
    --dm-va "$DMA" --stress-test 999999 --out C:/hv/stress1.json > C:/hv/stress1.log 2>&1
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
start_victim
P2=$PID
DM2=$("$SELFTEST" --census "$P2" rcm_selftest.exe "$L" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
"$HVDR" "$P2" --run "$BAITDIR/dep_player.luau" --module rcm_selftest.exe --state "$L" \
    --load-rva "$LD5" --f-call-rva "$FC" --signatures C:/hv/sig_fix.json --sig-strict-build \
    --dm-va "$DM2" --stress-test "$P1" --out C:/hv/stress2.json > C:/hv/stress2.log 2>&1
echo "    pid_antes=$P1 pid_depois=$P2"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/stress2.json'));print(d['stress_test_result'],d['stress_prev_pid'],d['player_certified'],d['place_id'],d['ret_num'])" 2>&1)" \
   "REBOOT_OK $P1 True 987654321 42" "reboot: PID novo, LocalPlayer certificado, place_id e retorno 42"

echo "== 5v. Wave Runtime: ancora contra GC, resolver de modulos e o Ace (test_wave) =="
WAVE=C:/Users/Administrator/work/hv-1/roblox/tool/baits/test_wave.luau
MODS=C:/Users/Administrator/work/hv-1/roblox/tool/modules
WT=${HV_WAVE_TICKS:-150}; "$SELFTEST" --wave-runtime "$WAVE" "$MODS" $WT 100 > C:/hv/wave.txt 2>&1
grep -E '^WAVE |^MEASURE (module|anchor|wave)' C:/hv/wave.txt | sed 's/^/    /'
ck "$(grep -c 'modulo: cframe_lock = ' C:/hv/wave.txt)$(grep -c 'modulo: telemetry = ' C:/hv/wave.txt)" 11 "os dois modulos do namespace compilam (cframe_lock + telemetry)"
ck "$(grep -m1 '^WAVE requires:' C:/hv/wave.txt)" "WAVE requires: sites=2 modulos=2 ligados=2" \
   "require(\"_hv1_modules.x\") resolvido para o blob certo (2 sites, 2 ligados)"
ck "$(grep -m1 '^MEASURE wave:' C:/hv/wave.txt | grep -cE "ticks=$WT estaveis=[0-9]+ gc=2 reinjecoes=2")" 1 \
   "monitor da ancora: $WT ticks, 2 GCs, 2 re-injecoes"
ck "$(grep -c '^WAVE=OK' C:/hv/wave.txt)" 1 "Wave Runtime OK (ancora + resolver)"
# o Ace tem dependencia de jogador (Players/Character) -> o gate tem de trata-lo como dep=1
"$SELFTEST" --dep-scan C:/hv/wave_main.luac > C:/hv/wave_dep.txt 2>&1
grep -E '^DEP ' C:/hv/wave_dep.txt | sed 's/^/    /'
ck "$(grep -c 'DEP=YES' C:/hv/wave_dep.txt)" 1 "o Ace e' dep=1 (usa Players/Character) -> exige LocalPlayer certificado"
ck "$(grep -oE 'keys="[^"]*"' C:/hv/wave_dep.txt | head -1)" "keys=\"Character,Players,LocalPlayer,PlayerGui\"" "chaves de dependencia identificadas no bytecode do Ace"

echo "== 5w. Mataria de arestas: drift tolerante, Session FSM e Zero-Config =="
# (a) DRIFT: o certificador por POSICAO falha e o por CONTEUDO (janela +-16) certifica
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
HV_DRIFT=8 "$SELFTEST" --vm-victim > C:/hv/d8.log 2>&1 &
sleep 4
PD=$(grep -oE 'pid=[0-9]+' C:/hv/d8.log | cut -d= -f2 | head -1)
LD=$(grep -oE 'L=0x[0-9A-F]+' C:/hv/d8.log | cut -d= -f2)
PLD=$(printf '0x%X' $(( LD + 0xA00 )))
grep -E 'VM-DRIFT' C:/hv/d8.log | sed 's/^/    /'
ck "$(grep -c 'VM-DRIFT=8 uid_off=0x50 parent_off=0x48' C:/hv/d8.log)" 1 "bancada com drift de +8 B no uid/parent"
"$SELFTEST" --session-uid "$PD" "$PLD" 4242424242 C:/Users/Administrator/work/hv-1/build_signatures.json > C:/hv/d8_pos.txt 2>&1
ck "$(grep -c '^UID=FAIL' C:/hv/d8_pos.txt)" 1 "certificador por POSICAO recusa com drift (fail-closed)"
"$SELFTEST" --fuzzy-uid "$PD" "$PLD" 4242424242 0x48 0x40 16 > C:/hv/d8_fz.txt 2>&1
grep -E '^MEASURE fuzzy|^FUZZY ' C:/hv/d8_fz.txt | sed 's/^/    /'
ck "$(grep -m1 '^FUZZY ok=' C:/hv/d8_fz.txt | grep -c 'ok=1 drifted=1')" 1 "certificador por CONTEUDO certifica com drift (janela +-16)"
ck "$(grep -m1 '^FUZZY ok=' C:/hv/d8_fz.txt | grep -c 'off_uid=0x50 off_parent=0x48')" 1 "offsets descobertos: uid +0x50, parent +0x48"
# (b) drift de +16 B: janela de 16 aceita, janela de 8 falha, uid errado falha
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
HV_DRIFT=16 "$SELFTEST" --vm-victim > C:/hv/d16.log 2>&1 &
sleep 4
PD2=$(grep -oE 'pid=[0-9]+' C:/hv/d16.log | cut -d= -f2 | head -1)
LD2=$(grep -oE 'L=0x[0-9A-F]+' C:/hv/d16.log | cut -d= -f2)
PLD2=$(printf '0x%X' $(( LD2 + 0xA00 )))
ck "$("$SELFTEST" --fuzzy-uid "$PD2" "$PLD2" 4242424242 0x48 0x40 16 2>&1 | grep -c 'ok=1 drifted=1')" 1 "drift +16 B tolerado (banda 32)"
ck "$("$SELFTEST" --fuzzy-uid "$PD2" "$PLD2" 4242424242 0x48 0x40 8 2>&1 | grep -c 'FUZZY=FAIL')" 1 "janela menor que o drift -> recusa (fail-closed)"
ck "$("$SELFTEST" --fuzzy-uid "$PD2" "$PLD2" 999 0x48 0x40 16 2>&1 | grep -c 'FUZZY=FAIL')" 1 "uid errado -> recusa (o selo e' o conteudo)"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
# (c) SESSION FSM: 3 mundos, reset+recert+reinject a cada troca
"$SELFTEST" --session-fsm 2 111222333 999888777 > C:/hv/fsm.txt 2>&1
grep -E '^MEASURE session|^FSM tick|^FSM resets|^FSM=' C:/hv/fsm.txt | sed 's/^/    /'
ck "$(grep -c '^MEASURE session: RESET_OK' C:/hv/fsm.txt)" 2 "duas mudancas de mundo -> RESET_OK nas duas"
ck "$(grep -m1 '^FSM resets=' C:/hv/fsm.txt | grep -c 'resets=2 recerts=3 reinjects=2 ancoras_limpas=2 estado=3')" 1 "FSM: 2 resets, 3 recerts, 2 reinjects, 2 ancoras limpas"
ck "$(grep -c '^FSM=OK' C:/hv/fsm.txt)" 1 "Session State Machine OK"
# (d) ZERO-CONFIG: o Ace ja usa o Core Runtime; a onda nua recebe injecao
B2=C:/Users/Administrator/work/hv-1/roblox/tool/baits
"$HV/hv_compile.exe" "$B2/test_wave_prod.luau" C:/hv/wave_prod.luac client > C:/hv/wp.log 2>&1
ck "$(grep -c 'COMPILE=OK' C:/hv/wp.log)" 1 "Ace de producao compila (Terraform/Teleport/AFK/Server Change)"
"$SELFTEST" --preproc C:/hv/wave_prod.luac > C:/hv/pp_prod.txt 2>&1
"$SELFTEST" --preproc C:/hv/wave_naked.luac > C:/hv/pp_naked.txt 2>&1
grep -E '^MEASURE preproc' C:/hv/pp_prod.txt C:/hv/pp_naked.txt | sed 's/^/    /'
ck "$(grep -m1 '^PREPROC blob=' C:/hv/pp_prod.txt | grep -c 'core_injected=0')" 1 "Ace ja tem o Core Runtime -> nada a injetar"
ck "$(grep -m1 '^PREPROC blob=' C:/hv/pp_naked.txt | grep -c 'core_injected=1')" 1 "onda nua -> Core Runtime injetado automaticamente"
start_victim   # devolve um alvo vivo para a secao 6 (a 5w matou os seus proprios)

echo "== 5x. Live-Resilient: Safe-Mode, injection scheduler, burst-free e fallback chain =="
# alvo dedicado (precisa do scratch de 256 KB exposto pelo fixture)
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
"$SELFTEST" --vm-victim > C:/hv/pv5x.log 2>&1 &
sleep 4
XPID=$(grep -oE 'pid=[0-9]+' C:/hv/pv5x.log | cut -d= -f2 | head -1)
XL=$(grep -oE 'L=0x[0-9A-F]+' C:/hv/pv5x.log | cut -d= -f2)
XSC=$(grep -oE 'scratch=0x[0-9A-F]+' C:/hv/pv5x.log | cut -d= -f2)
XAN=$(grep -oE 'anchor=0x[0-9A-F]+' C:/hv/pv5x.log | cut -d= -f2)
echo "    alvo=$XPID L=$XL scratch=$XSC anchor_rva=$XAN"
# (a) crash-sim
"$SELFTEST" --crash-sim "$XPID" "$XL" 0x100000000 > C:/hv/crash.txt 2>&1
grep -E '^CRASHSIM' C:/hv/crash.txt | sed 's/^/    /'
ck "$(grep -c 'fault=NOT_COMMITTED' C:/hv/crash.txt)" 1 "endereco invalido -> safe null com MEMORY_FAULT NOT_COMMITTED"
ck "$(grep -c 'PTR_IMPLAUSIVEL' C:/hv/crash.txt)" 1 "cadeia de ponteiros quebra no salto ruim (sem AV)"
ck "$(grep -c '^CRASHSIM alvo_vivo=1' C:/hv/crash.txt)" 1 "alvo sobreviveu a leitura invalida"
ck "$(grep -c '^CRASHSIM=OK' C:/hv/crash.txt)" 1 "Crash Simulation OK (nenhum AV)"
# (b) injection scheduler
"$SELFTEST" --inject-sched 20 5 > C:/hv/sched1.txt 2>&1
"$SELFTEST" --inject-sched 5 99 > C:/hv/sched2.txt 2>&1
grep -E '^MEASURE inject|^INJECT ' C:/hv/sched1.txt C:/hv/sched2.txt | sed 's/^/    /'
ck "$(grep -m1 '^INJECT ok=' C:/hv/sched1.txt | grep -c 'pulos=5 janela=5')" 1 "5 frames ocupados pulados, injecao na janela limpa (frame 5)"
ck "$(grep -c 'nao injeta (fail-closed)' C:/hv/sched2.txt)" 1 "sem janela limpa -> NAO injeta (fail-closed)"
# (c) burst-free writing
"$SELFTEST" --burst-write "$XPID" "$XSC" 65536 4096 100 > C:/hv/b1.txt 2>&1
"$SELFTEST" --burst-write "$XPID" "$XSC" 65536 65536 0 > C:/hv/b2.txt 2>&1
grep -E '^BURST ok' C:/hv/b1.txt C:/hv/b2.txt | sed 's/^/    /'
ck "$(grep -m1 '^BURST ok' C:/hv/b1.txt | grep -c 'bursts=16 max_burst=4096')" 1 "fatia de 4 KB: 16 bursts de 4096 B (sem rajada unica)"
ck "$(grep -m1 '^BURST ok' C:/hv/b2.txt | grep -c 'bursts=1 max_burst=65536')" 1 "controle: rajada unica de 65536 B (o padrao que a fatia evita)"
ck "$(grep -c 'readback_igual=1' C:/hv/b1.txt)$(grep -c 'readback_igual=1' C:/hv/b2.txt)" 11 "readback identico nos dois modos (a fatia nao corrompe)"
# (d) fallback chain (na bancada a AOB exata repete -> degrau 3)
"$SELFTEST" --sig-chain "$XPID" rcm_selftest.exe "$XAN" > C:/hv/chain.txt 2>&1
grep -E '^SIGCHAIN' C:/hv/chain.txt | sed 's/^/    /'
ck "$(grep -c 'tier=3' C:/hv/chain.txt)" 1 "AOB exata falhou na bancada -> degrau 3 (anchored guess) com prologo plausivel"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
# (e) o Ace de resistencia compila e ja traz o Core Runtime
B3=C:/Users/Administrator/work/hv-1/roblox/tool/baits
"$HV/hv_compile.exe" "$B3/test_wave_resilient.luau" C:/hv/wave_resilient.luac client > C:/hv/wr.log 2>&1
ck "$(grep -c 'COMPILE=OK' C:/hv/wr.log)" 1 "test_wave_resilient.luau compila (Lock + Stress 100 + Server Jump)"
"$SELFTEST" --preproc C:/hv/wave_resilient.luac > C:/hv/pp_res.txt 2>&1
grep -E '^PREPROC blob' C:/hv/pp_res.txt | sed 's/^/    /'
ck "$(grep -m1 '^PREPROC blob' C:/hv/pp_res.txt | grep -c 'core_injected=0')" 1 "o Ace de resistencia ja usa o Core Runtime"
start_victim

echo "== 5y. v1.0: Signature Drift Detector (auto-healing) + escrita alinhada a pagina =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
"$SELFTEST" --vm-victim > C:/hv/pv5y.log 2>&1 &
sleep 4
YPID=$(grep -oE 'pid=[0-9]+' C:/hv/pv5y.log | cut -d= -f2 | head -1)
YL=$(grep -oE 'L=0x[0-9A-F]+' C:/hv/pv5y.log | cut -d= -f2)
YSC=$(grep -oE 'scratch=0x[0-9A-F]+' C:/hv/pv5y.log | cut -d= -f2)
YDM=$("$SELFTEST" --census "$YPID" rcm_selftest.exe "$YL" 4242424242 987654321 2>&1 | grep -oE 'dm=0x[0-9A-F]+' | head -1 | cut -d= -f2)
YSVC=$("$SELFTEST" --dm-functional "$YPID" "$YDM" 987654321 0x1A0 0x70 Players 2>&1 | grep -oE 'servico_va=0x[0-9A-F]+' | cut -d= -f2)
echo "    alvo=$YPID dm=$YDM players=$YSVC scratch=$YSC"
# (a) drift: mapa de bancada com +8 B em placeId/uid/parent -> detector mede -8 e grava overlay
"$PY" -c "
import json,io
d=json.load(open(r'C:/hv/sig_fix.json'))
for b in d['builds']:
    b['off_place_id']=416+8; b['off_uid']=72+8; b['off_parent']=64+8
io.open(r'C:/hv/sig_fix_drift.json','w',encoding='utf-8').write(json.dumps(d,indent=2))" 2>&1 | sed 's/^/    /'
rm -f C:/hv/overlay_fix.json
"$SELFTEST" --drift "$YPID" "$YDM" 987654321 "$YSVC" 4242424242 C:/hv/sig_fix_drift.json C:/hv/overlay_fix.json rcm_selftest.exe > C:/hv/drift_fix.txt 2>&1
grep -E 'MEASURE drift|^DRIFT' C:/hv/drift_fix.txt | sed 's/^/    /'
ck "$(grep -c 'WARNING_SIGNATURE_DRIFT' C:/hv/drift_fix.txt)" 1 "drift +8 detectado com WARNING_SIGNATURE_DRIFT"
ck "$(grep -m1 '^DRIFT detectado=' C:/hv/drift_fix.txt | grep -c 'd_place=-8')" 1 "delta medido do placeId: -8"
ck "$(grep -m1 '^DRIFT detectado=' C:/hv/drift_fix.txt | grep -c 'd_uid=-8 d_parent=-8')" 1 "delta medido do LocalPlayer: uid/parent -8"
ck "$(grep -c '^DRIFT=CALIBRATED' C:/hv/drift_fix.txt)" 1 "overlay aplicado e certificacao refeita (CALIBRATED)"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/overlay_fix.json'));print(d['off_place_id'],d['off_uid'],d['off_parent'],d['delta']['max'])" 2>&1)"    "416 72 64 8" "overlay local tem os offsets corrigidos (0x1A0/0x48/0x40) e o delta max"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/Users/Administrator/work/hv-1/build_signatures.json'));print(all(b.get('off_place_id')==904 for b in d['builds'] if b['build_id']=='0.748.0.10422'))" 2>&1)"    "True" "o mapa de ORIGEM nao foi tocado (0.748 continua com 0x388)"
# (b) escrita alinhada a pagina: 10 KB -> 3 chunks, 0 misaligned, faults = paginas novas
"$SELFTEST" --aligned-write "$YPID" "$YSC" 10240 0 > C:/hv/al1.txt 2>&1
YSC2=$(printf '0x%X' $(( YSC + 100 )))
"$SELFTEST" --aligned-write "$YPID" "$YSC2" 10240 0 > C:/hv/al2.txt 2>&1
grep -E '^ALIGNED ok' C:/hv/al1.txt C:/hv/al2.txt | sed 's/^/    /'
ck "$(grep -m1 '^ALIGNED ok' C:/hv/al1.txt | grep -c 'chunks=3 head=0')" 1 "10 KB page-aligned -> 3 chunks com head=0"
ck "$(grep -m1 '^ALIGNED ok' C:/hv/al1.txt | grep -c 'misaligned=0 line_cross=0')" 1 "0 chunk fora de pagina e 0 borda de cache line"
ck "$(grep -m1 '^ALIGNED ok' C:/hv/al1.txt | grep -cE 'faults=[1-4] ')" 1 "page_fault_count minimo (<=4 para 10 KB = 3 paginas)"
ck "$(grep -m1 '^ALIGNED ok' C:/hv/al2.txt | grep -c 'head=3996')" 1 "inicio desalinhado -> head de 3996 B ate' a pagina"
ck "$(grep -c 'readback=1' C:/hv/al1.txt)$(grep -c 'readback=1' C:/hv/al2.txt)" 11 "readback identico nos dois casos"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1
# (c) Ace v1.0 com HUD de FPS/drift
B4=C:/Users/Administrator/work/hv-1/roblox/tool/baits
"$HV/hv_compile.exe" "$B4/test_wave_resilient.luau" C:/hv/wave_res_v1.luac client > C:/hv/wr_v1.log 2>&1
ck "$(grep -c 'COMPILE=OK' C:/hv/wr_v1.log)" 1 "Ace v1.0 compila (HUD FPS + drift_status)"
grep -oE 'blob=[0-9]+ B' C:/hv/wr_v1.log | sed 's/^/    /'
start_victim

echo "== 6. caminho de erro: f_call não resolvido =="
OUT=$("$SELFTEST" --prod-drive "$PID" "$L" "$GT" 0 C:/hv/prod_nopfunc.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_PFUNC')" 1 "prod sem RVA -> ERROR_NO_PFUNC"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['error'],d['lua_exec_status']=='')")" "ERROR_NO_PFUNC True" "JSON do ERROR_NO_PFUNC consistente"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['production_run']['target_alive'])")" "True" "alvo continua vivo após o erro"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/prod_nopfunc.json'));print(d['rva_calibration']['status'],d['rva_calibration']['error'])")" "FAILED ERROR_RVA_CALIBRATION" "sem âncoras: calibração falha com ERROR_RVA_CALIBRATION"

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
  sk "cliente Roblox ausente: checagem de build viva não roda"
fi
start_victim
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --production --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod.json 2>&1)
ck "$(echo "$OUT" | grep -c 'error=ERROR_NO_VALID_RVA')" 1 "hv_dr --production: sem RVA válida -> ERROR_NO_VALID_RVA"
ck "$("$PY" -c "import json;d=json.load(open(r'C:/hv/hvdr_prod.json'));print(d['magic'],d['production_run']['armed'],d['rva_calibration']['status'])")" "hv1-production True FAILED" "hv_dr escreve JSON de produção com o laudo da calibração"
OUT=$(cd "$HV" && MSYS2_ARG_CONV_EXCL='*' ./hv_dr.exe "$PID" --lua-exec --exec-armed --derive-abi --module rcm_selftest.exe --state "$L" --out C:/hv/hvdr_prod2.json 2>&1)
ck "$(echo "$OUT" | grep -c 'modo=producao')" 1 "hv_dr --lua-exec --exec-armed --derive-abi usa o runner"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM rcm_selftest.exe >/dev/null 2>&1

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ] || exit 1