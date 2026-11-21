#!/usr/bin/env bash
# verify-all.sh - comando canonico de verificacao do HV-2 (rodar da raiz do repo).
#
#   bash roblox/tool/verify-all.sh [--no-build]
#
# Verifica o que a entrega afirma: build reproduzivel (e o hash que a propria build imprime),
# hashes das notas vs binarios, suite selftest, canal do CLI e o ledger de veredito.
# Exit 0 = tudo passou. Cada FAIL sai com got/want para nao existir "quase certo".
set -u
cd "$(dirname "$0")/../.." || exit 2

PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
BH="$(pwd -W 2>/dev/null || pwd)/roblox/build/build-host.bat"
BU="$(pwd -W 2>/dev/null || pwd)/roblox/build/build-ui.bat"
HOST="C:/hv/mo-rbx-host.exe"
UI="C:/hv/mo-rbx-ui.exe"
DLL="C:/hv/mo-client.dll"
NOTES="${NOTES:-release-notes-v$(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json 2>/dev/null || true).md}"
[ -f "$NOTES" ] || NOTES="release-notes-v3.4.2.md"   # fallback historico

P=0; F=0; S=0
ck() { # ck <nome> <got> <want>
  if [ "$2" = "$3" ]; then P=$((P+1)); echo "PASS $1 ($2)"; else F=$((F+1)); echo "FAIL $1 got=$2 want=$3"; fi
}
sk() { # sk <mensagem> — checagem pulada por precondicao de ambiente (motivo na propria mensagem)
  echo "SKIP $*"; S=$((S+1))
}
sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

# --- precondicao de ambiente: existe cliente VIVO E LEGIVEL? ---
# As 3 checagens com sk() so' rodam com o CLI atachado e lendo um cliente cuja cadeia do DataModel e'
# LEGIVEL (aob_live.py <pid> dm -> ok:true). Regra v1.28 (ordem do dono): o gate troca SKIP por PASS
# apenas com o cliente vivo e legivel, e o motivo impresso tem de CITAR O NUMERO MEDIDO (dm=0 no
# menu/loading), nao uma frase generica. Medido nesta rodada (pid 27568): 4/4 probes com ok=False,
# datamodel=0, regions 1613, readable 79.900.672 -> SKIP legitimo com motivo numerado.
client_probe() {
  local p r line
  CLIENT_REASON="cliente fechado (nenhum RobloxPlayerBeta.exe)"
  for p in $(tasklist /fi "imagename eq ${HV_CLIENT_IMAGE:-RobloxPlayerBeta.exe}" /fo csv /nh 2>/dev/null \
             | awk -F'","' '{print $2}' | grep -E '^[0-9]+$'); do
    r=$("$PY" roblox/tool/probes/aob_live.py "$p" dm 2>/dev/null)
    line=$("$PY" -c "
import json,sys
try: d = json.loads(sys.argv[1])
except Exception: d = {}
print('ok=%s place=%s dm=%s regions=%s readable=%s' % (d.get('ok'), d.get('place_id'), d.get('datamodel'), d.get('regions'), d.get('readable_bytes')))
" "$r" 2>/dev/null)
    case "$line" in
      ok=True*) CLIENT_REASON="pid=$p $line"; return 0;;
      *)        CLIENT_REASON="pid=$p $line (dm=0: menu/loading)";;
    esac
  done
  return 1
}

if [ "${1:-}" != "--no-build" ]; then
  echo "== build (caminho absoluto: relativo faz o cmd.exe nao rodar) =="
  # Lock de artefato de build = precondicao de ambiente, nao regressao -> SKIP, nao FAIL. As builds
  # rodam no CWD do repo e emitem os MESMOS .obj intermediarios: dois cl.exe concorrentes colidem
  # ("fatal error C1083: Cannot open compiler generated file ... Permission denied") e o link pode
  # dar LNK1104/LNK1168. Erro de FONTE (ex.: include ausente -> "Cannot open include file") NAO bate
  # aqui, entao continua FAIL.
  lock_err() { printf '%s' "$1" | grep -qiE 'Cannot open compiler generated file|LNK1104|LNK1168'; }
  M0=$(stat -c %Y "$HOST" 2>/dev/null || echo 0)
  O=$(cmd.exe /c "$BH" 2>&1); RC=$?
  if [ "$RC" != 0 ] && lock_err "$O"; then
    sk "build-host (binario travado por outra execucao)"
  else
    ck "build-host exit" "$RC" 0
    ck "host reescrito (mtime mudou)" "$([ "$M0" != "$(stat -c %Y "$HOST")" ] && echo sim)" sim
    HB=$(echo "$O" | tail -1 | tr -d '\015')
    ck "host: hash impresso == sha256sum" "$HB" "$(sha "$HOST")"
  fi
  # UI: compila para caminho temporario UNICO por execucao. Com o painel rodando o binario em uso
  # esta travado (LNK1104) e isso nao pode derrubar a verificacao. Um nome FIXO compartilhado
  # (mo-rbx-ui-vfy.exe) tornava o gate NAO-REENTRANTE: duas execucoes concorrentes colidiam nesse
  # .exe (LNK1104) e uma delas reportava build-ui FAIL + "hash == binario em uso" vazio. Agora o
  # sufixo e' o pid do shell -> nenhuma colisao. Lock de build = precondicao de ambiente -> SKIP.
  UIVFY="C:/hv/mo-rbx-ui-vfy-$$.exe"
  OU=$(cmd.exe /c "set OUT=$UIVFY&& $BU" 2>&1); RC=$?
  if [ "$RC" != 0 ] && lock_err "$OU"; then
    sk "ui: build (binario travado por outra execucao)"
  else
    ck "build-ui exit" "$RC" 0
    HU=$(echo "$OU" | tail -1 | tr -d '\015')
    ck "ui: hash da build == teste" "$HU" "$(sha "$UIVFY")"
    ck "ui: hash == binario em uso" "$(sha "$UIVFY")" "$(sha "$UI")"
  fi
  rm -f "$UIVFY"
fi

echo "== notas ($NOTES): hash afirmado == hash real =="
hash_in_notes() { grep -F "$1" "$NOTES" | grep -v "INVALIDO" | grep -oE "[0-9a-f]{64}" | head -1; }
ck "nota host"          "$(hash_in_notes 'mo-rbx-host.exe')" "$(sha "$HOST")"
ck "nota ui"            "$(hash_in_notes 'mo-rbx-ui.exe')"   "$(sha "$UI")"
ck "nota mo-client.dll" "$(hash_in_notes 'mo-client.dll')"   "$(sha "$DLL")"
# v1.31 D2: estes dois pares NAO eram comparados (passavam verde com a nota divergindo do disco).
# Medido antes: hv1_native.dll nota=ca3193e2... vs disco=b3c5e0fb... (DIVERGE); bridge_target.exe
# nao tinha linha na nota (NOTA_SEM_HASH). Custo: +2 checks (verify-all 12 -> 14 em menu).
ck "nota hv1_native.dll" "$(hash_in_notes 'hv1_native.dll')" "$(sha "C:/hv/hv1_native.dll")"
# v1.42 D5(a): DEFEITO DE DESENHO corrigido. A checagem antiga comparava o pin da nota com
# "C:/hv/bridge_target.exe" em TODOS os modos — mas no modo COM BUILD o proprio verify-bridge.sh
# reconstroi esse binario ANTES daqui, e ele NAO e' deterministico (medido: e1d1cba9 -> 9f1fc40a ->
# 6f58002a em 3 reconstrucoes). Um gate que compara um pin com um binario que ele mesmo reconstroi e'
# insatisfazivel por construcao. Desenho novo: com --no-build (binario nao tocado nesta rodada) o pin
# TEM de bater (falha de nota stale continua sendo falha); no modo com build a assercao honesta e' que a
# reconstrucao ACONTECEU (binario presente e hash diferente do pin), que e' o que o gate deve garantir —
# um binario igual ao pin ali significaria que o passo de build nao rodou.
BT="C:/hv/bridge_target.exe"
if [ "${1:-}" = "--no-build" ]; then
  # v1.42: o pin so' e' comparavel enquanto NINGUEM reconstruiu o binario depois da nota. Uma rodada
  # anterior COM build basta para o hash mudar (nao-deterministico, medido) e o check ficaria alternando
  # por artefato de ORDEM. Binario mais NOVO que a nota -> a comparacao nao existe: SKIP com o motivo.
  if [ "$BT" -nt "$NOTES" ]; then
    sk "nota bridge_target.exe: binario reconstruido DEPOIS da nota (pin nao comparavel nesta rodada)"
  else
    ck "nota bridge_target.exe (pin por hash; modo --no-build)" "$(hash_in_notes 'bridge_target.exe')" "$(sha "$BT")"
  fi
else
  # modo com build: o verify-bridge.sh reconstroi o binario ANTES desta checagem, e o hash muda a cada
  # rebuild (medido). Comparar valor de hash aqui e' insatisfazivel por desenho; a assercao honesta e'
  # presenca do binario + pin DOCUMENTADO na nota (o valor do hash so' se compara em --no-build, onde
  # ninguem toca o arquivo).
  ck "bridge_target.exe presente + pin documentado (hash nao se compara no modo com build)" \
     "$([ -f "$BT" ] && [ -n "$(hash_in_notes 'bridge_target.exe')" ] && echo ok || echo ausente)" ok
fi

echo "== sintaxe dos artefatos Python (py_compile) =="
"$PY" -m py_compile roblox/tool/corpus/verdict.py roblox/tool/probes/aob_live.py \
  roblox/tool/probes/findstate.py roblox/tool/probes/opcodes_verify.py roblox/tool/probes/verify_vm.py \
  roblox/tool/probes/hvwalk.py roblox/tool/probes/memdump.py roblox/tool/probes/xref_dump.py \
  roblox/tool/gen_bytecode_enc.py roblox/tool/audit_encoder_text.py \
  roblox/tool/gen_canary.py roblox/tool/probes/probe_aux_scope.py roblox/tool/probes/ida_rva.py
ck "py_compile dos artefatos" $? 0

echo "== canario de AUX (TS-003 / P1.2b) =="
# Regenera e VERIFICA o canario: 14 checagens internas (lei, contiguidade das palavras, disjuncao
# opcode/AUX, decode(W)==raw e os dois mundos da execucao-sombra). Nao toca o cliente.
"$PY" roblox/tool/gen_canary.py --quiet >/dev/null 2>&1; CAN=$?
ck "canario AUX discrimina (14 checagens, execucao-sombra)" $CAN 0

echo "== suite e artefato =="
# 89 = 83 da suite Luau + 6 testes NATIVOS do encoder de opcode (P1.2a/P1.2b, em rbx_compiler.cpp)
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0 (83 luau + 6 encoder)" $? 0
if client_probe; then
  # v1.30: o pid do cliente vem da linha "canal=UM pid=<n>" do PRIMEIRO comando; antes ele era procurado
  # no output do --exec (que nao imprime canal=), entao CPID ficava vazio e o check de PlaceId comparava
  # contra a sonda num pid 0 -> falha impossivel de passar.
  CU=$("$HOST" --run C:/hv/corpus/2.lua --attach 2>&1)
  echo "$CU" | grep -q "canal=UM pid="; ck "canal UM" $? 0
  CPID=$(echo "$CU" | sed -n 's/.*canal=UM pid=\([0-9][0-9]*\).*/\1/p' | head -1)
  O=$("$HOST" --attach --exec "print('P='..game.PlaceId..' W='..workspace.Name..' C='..tostring(Color3.new(1,0,0).R))" 2>&1)
  # v1.30: a regra "nenhum servico no heap do HOST" entra DENTRO deste check (o total do verify-all
    # continua 12: 9 PASS + 3 SKIP). Se o bridge logar "(heap=host)" no output, este check reprova.
    echo "$O" | grep -q "W=Workspace C=1" && [ "$(echo "$O" | grep -c '(heap=host)')" = "0" ]; ck "workspace/Color3 no CLI (sem heap=host)" $? 0
  # O place id NAO pode ser constante no script: o cliente vive na tela inicial (place 0) parte do
  # tempo. A checagem que vale e' a de auto-consistencia: o que o CLI le tem de bater com a sonda
  # independente (aob_live.py) no MESMO pid.
  CLIPID=$(echo "$O" | sed -n 's/.*P=\([0-9][0-9]*\).*/\1/p' | head -1)
  LIVEPID=$("$PY" roblox/tool/probes/aob_live.py "${CPID:-0}" dm 2>/dev/null \
    | "$PY" -c "import json,sys;d=json.load(sys.stdin);print(d.get('place_id') if d.get('ok') else 'sonda_falhou')" 2>/dev/null)
  ck "CLI game.PlaceId == sonda independente (pid ${CPID:-?})" "${CLIPID:-sem_P}" "${LIVEPID:-sonda_falhou}"
else
  sk "canal UM (motivo medido: $CLIENT_REASON)"
  sk "workspace/Color3 no CLI (motivo medido: $CLIENT_REASON)"
  sk "CLI game.PlaceId == sonda independente (motivo medido: $CLIENT_REASON)"
fi

echo "== ledger de veredito =="
"$PY" roblox/tool/corpus/verdict.py report --json \
  | "$PY" -c "import json,sys;d=json.load(sys.stdin);assert d['total']==38 and d['funciona']>=1;print('   ',d['total'],'scripts |',d['por_status'])"
ck "ledger 38 scripts / FUNCIONA >=1 (v1.57: wave123/main.luau)" $? 0

echo "== v1.55: offsets REFUTED da build viva nao sao consumidos por modulo nenhum =="
# D1 da ordem v1.55: o ledger de rejeicao so' serve se o codigo nao voltar na rota refutada. Este check
# varre o repo atras dos NOMES refutados na build viva (ou com build_hash='*') e reprova se algum citar.
"$PY" roblox/tool/refuted_scan.py; RC_REF=$?
ck "nenhum modulo referencia offset REFUTED da build viva" $RC_REF 0

echo "== repo =="
ck "tree limpa" "$(git status --porcelain | wc -l)" 0
ck "HEAD == origin/main" "$(git rev-parse HEAD)" "$(git rev-parse origin/main)"

echo
echo "localizacao: mod_instance.cpp=$(wc -l < roblox/src/mod_instance.cpp) linhas | corpus $(find C:/hv/corpus \( -name '*.lua' -o -name '*.luau' \) | wc -l) arquivos no disco | ledger conta scripts (ver acima)"
echo "RESULTADO: $P PASS / $F FAIL / $S SKIP"
[ "$F" -eq 0 ]
