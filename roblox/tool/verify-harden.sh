#!/usr/bin/env bash
# verify-harden.sh — gate do hv-1 v1.6 ("Hardening e Distribuição"). Rodar da raiz do repo.
#
#   bash roblox/tool/verify-harden.sh [--no-build]
#
# Cobre, com medicao:
#   1. Auto-Update    : delta por chunk, integrity do arquivo montado, swap no proximo start
#   2. Wave Debugger  : breakpoint por node, pausa com estado, retomada, one-shot
#   3. Wave Docs      : help contextual (CLI, API e tooltip do painel)
set -u
cd "$(dirname "$0")/../.." || exit 2

HV=${HV:-C:/hv}
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
[ -x "$PY" ] || PY=$(command -v python.exe)
HOST="$HV/mo-rbx-host.exe"
HVDR="$HV/hv_dr.exe"
UPORT=${UPORT:-8799}
PASS=0; FAIL=0; SKIP=0

ck() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "PASS $1 ($2)"; else FAIL=$((FAIL+1)); echo "FAIL $1 got=[$2] want=[$3]"; fi; }
sk() { echo "SKIP $*"; SKIP=$((SKIP+1)); }
killport() {
  for k in 1 2 3 4 5; do
    P=$(netstat -ano 2>/dev/null | grep "127.0.0.1:$1 " | grep -i LISTENING | awk '{print $5}' | head -1)
    [ -z "${P:-}" ] && break
    MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /PID "$P" >/dev/null 2>&1
  done
}

if [ "${1:-}" != "--no-build" ]; then
  echo "== 1. build (host + hv_dr) =="
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-host.bat" 2>&1); RC=$?
  ck "build-host exit" "$RC" 0
  echo "$O" | grep -q "BUILD-OK"; ck "build-host BUILD-OK" $? 0
  O=$(cmd.exe /c "$(pwd -W)/roblox/build/build-hvdr.bat" 2>&1); RC=$?
  ck "build-hvdr exit (update/docs no CLI)" "$RC" 0
fi
[ -x "$HOST" ] || { echo "FATAL: $HOST ausente"; exit 2; }
[ -x "$HVDR" ] || { echo "FATAL: $HVDR ausente"; exit 2; }

echo "== 2. suite existente (v1.5 nao regride) =="
"$HOST" --selftest roblox/tests/selftest.luau 2>&1 | grep -q "89 pass, 0 fail"; ck "selftest 89/0" $? 0
PV=$(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' version.json | head -1)
ck "produto se identifica com a versao do version.json" "$("$HOST" --version)" "HV-2 $PV"
ck "manifesto lista update/wavedbg/docs" "$("$HOST" --status 2>&1 | grep -cE '^(update|wavedbg|docs)')" 3

# ------------------------------------------------------------------ 3. Auto-Update
echo "== 3. Auto-Update (delta + integrity + swap) =="
UPD="$HV/v16_upd"; rm -rf "$UPD"; mkdir -p "$UPD"
cp "$HVDR" "$UPD/hv_dr.exe"                      # "instalacao" do usuario: copia do binario
# a versao do candidato e' DERIVADA: pega a versao que o binario reporta e sobe o ultimo digito.
# (literal digitado no gate quebra na proxima release — medido quando a versao saiu de 1.6)
DVER=$("$UPD/hv_dr.exe" --version | awk '{print $2}')
NVER=$("$PY" -c "v='$DVER'.split('.'); print(v[0]+'.'+str(int(v[1])+1))")
echo "    versao do binario=$DVER candidato=$NVER"
"$PY" - "$UPD/hv_dr.exe" "$UPD/candidate.exe" "$DVER" "$NVER" <<'PYEOF'
import sys, shutil
src, dst, cur, new = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
shutil.copyfile(src, dst)
d = bytearray(open(dst, 'rb').read())
off = d.find(cur.encode() + b'\x00')
if off < 0: print("MEASURE candidato: literal %s nao encontrado" % cur); sys.exit(1)
d[off:off+len(cur)] = new.encode()               # mesmo tamanho: delta MINIMO (1 chunk)
open(dst, 'wb').write(bytes(d))
print("MEASURE candidato: %s -> %s no offset %d" % (cur, new, off))
PYEOF
killport "$UPORT"
rm -rf "$HV/v16_upd_origin"
"$PY" roblox/tool/gen_update_origin.py "$UPD/candidate.exe" "$HV/v16_upd_origin" --version "$NVER" --base "$UPD/hv_dr.exe" > "$HV/v16_origin.log" 2>&1
ck "origin gerado (manifesto + chunks)" "$(grep -c '^MANIFEST' "$HV/v16_origin.log")" 1
grep '^DELTA' "$HV/v16_origin.log" | sed 's/^/    /'
( "$PY" roblox/tool/cloud_server.py "$UPORT" "$HV/v16_upd_origin" >"$HV/v16_upd_server.log" 2>&1 & )
URL="http://127.0.0.1:$UPORT/"
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "${URL}update/manifest.txt" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "origin do update no ar" "${CODE:-000}" 200

# 3a) dry-run: verifica e NAO escreve
rm -f "$UPD/hv_dr.exe.new"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --check-update --dry-run --update-origin "$URL" 2>&1)
echo "$OUT" | grep -q "^UPDATE_OK: -> $NVER, delta=4KB, integrity=OK"; ck "UPDATE_OK com delta medido" $? 0
echo "    $(echo "$OUT" | head -1)"
ck "dry-run nao escreve .new" "$([ -f "$UPD/hv_dr.exe.new" ] && echo existe || echo ausente)" ausente

# 3b) check real: monta + verifica + grava .new
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --check-update --update-origin "$URL" 2>&1)
echo "$OUT" | grep -q "integrity=OK"; ck "check com integrity=OK" $? 0
echo "$OUT" | grep -qE "chunks=1/[0-9]+"; ck "delta = 1 chunk (o manifesto tem N chunks = tamanho do binario)" $? 0
ck ".new preparado" "$([ -s "$UPD/hv_dr.exe.new" ] && echo sim)" sim
ck "sha do .new == candidato" "$(sha256sum "$UPD/hv_dr.exe.new" | cut -d' ' -f1)" "$(sha256sum "$UPD/candidate.exe" | cut -d' ' -f1)"
# o binario INSTALADO ainda e' o antigo (o .new esta' parado ao lado) — comparado por HASH, porque
# rodar o binario ja' aplicaria o update (medido: `--version` consumia o .new e o teste seguinte falhava)
ck "binario antes do swap == original" "$(sha256sum "$UPD/hv_dr.exe" | cut -d' ' -f1)" "$(sha256sum "$HVDR" | cut -d' ' -f1)"

# 3c) O SWAP ACONTECE NA PROXIMA EXECUCAO (a imagem mapeada nao pode ser substituida): qualquer start
# aplica o .new antes de qualquer modo — e' o criterio do briefing ("substituido na proxima execucao")
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --version 2>&1)
echo "$OUT" | grep -q "^UPDATE_APPLY: swap concluido"; ck "startup aplica o .new" $? 0
# a execucao que FAZ o swap roda a imagem antiga (a nova esta' no disco) — a versao nova aparece no
# start SEGUINTE; e' o "substituido na proxima execucao" do briefing, medido em dois starts.
echo "$OUT" | grep -q "UPDATE_APPLIED: esta execucao continua o binario antigo"; ck "startup avisa que a troca vale no proximo start" $? 0
ck "start seguinte ja' e' a versao nova" "$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --version)" "hv_dr $NVER"
ck "binario == candidato apos o swap" "$(sha256sum "$UPD/hv_dr.exe" | cut -d' ' -f1)" "$(sha256sum "$UPD/candidate.exe" | cut -d' ' -f1)"
# 3c2) caminho explicito (--apply-update) tambem funciona, para quem nao quer esperar o start
cp "$HVDR" "$UPD/hv_dr.exe"; rm -f "$UPD/hv_dr.exe.new"
MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --check-update --update-origin "$URL" >/dev/null 2>&1
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --apply-update 2>&1)
echo "$OUT" | grep -q "^UPDATE_APPLY: swap concluido"; ck "swap explicito (--apply-update)" $? 0
ck "versao DEPOIS do swap explicito" "$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --version)" "hv_dr $NVER"

# 3e) chunk corrompido -> SECURITY_VIOLATION e nada escrito
cp "$HVDR" "$UPD/hv_dr.exe"; rm -f "$UPD/hv_dr.exe.new"
# o chunk corrompido tem de ser um que o updater VA BAIXAR (o que contem o literal alterado);
# corromper um chunk igual ao local nao seria transferido e o teste nao mediria nada (medido)
CH=$("$PY" -c "
import json,os
d=json.load(open(r'$HV/v16_panel.json')) if os.path.exists(r'$HV/v16_panel.json') else {}
off=$("$PY" -c "
data=open(r'$UPD/candidate.exe','rb').read(); base=open(r'$UPD/hv_dr.exe','rb').read()
print([i for i in range(min(len(data),len(base))) if data[i]!=base[i]][0])" )
print(off//4096)")
printf 'X' | dd of="$HV/v16_upd_origin/update/chunk/$CH" bs=1 seek=100 conv=notrunc >/dev/null 2>&1
echo "    chunk adulterado: $CH"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$UPD/hv_dr.exe" --check-update --update-origin "$URL" 2>&1)
echo "$OUT" | grep -q "SECURITY_VIOLATION: UPDATE_INTEGRITY_FAILED"; ck "chunk adulterado -> SECURITY_VIOLATION" $? 0
ck "nada escrito com chunk adulterado" "$([ -f "$UPD/hv_dr.exe.new" ] && echo existe || echo ausente)" ausente
killport "$UPORT"

# ------------------------------------------------------------------ 4. Wave Debugger
echo "== 4. Wave Debugger =="
OUT=$("$HOST" --exec "
hv1.telemetry.reset(); hv1.wavedbg.reset()
hv1.wavedbg.breakpoint('teleport')
local c = hv1.composer.load('{\"name\":\"d\",\"primitives\":[{\"kind\":\"teleport\",\"target\":[0,100,0],\"lock\":true},{\"kind\":\"afk\",\"interval\":5,\"action\":\"jump\"}]}', 'd')
c:tick(0.016)
print('paused='..tostring(hv1.wavedbg.paused())..' node='..tostring(hv1.wavedbg.paused_kind()))
print('state='..tostring(hv1.wavedbg.state()))
print('teleport_executou='..tostring(hv1.telemetry.report().teleport or 0))
hv1.wavedbg.resume()
c:tick(0.016)
print('depois paused='..tostring(hv1.wavedbg.paused())..' teleport='..tostring(hv1.telemetry.report().teleport or 0))
c:tick(0.016)
print('oneshot teleport='..tostring(hv1.telemetry.report().teleport or 0))
" 2>&1)
echo "$OUT" | grep -q "DEBUGGER: paused at node 'teleport', state={x=0, y=100, z=0, lock=true}"; ck "pausa com estado do node" $? 0
echo "$OUT" | grep -q "paused=true node=teleport"; ck "estado pausado consultavel" $? 0
echo "$OUT" | grep -q "teleport_executou=0"; ck "node pausado NAO executou" $? 0
echo "$OUT" | grep -q "depois paused=false teleport=1"; ck "resume executa o node" $? 0
echo "$OUT" | grep -q "oneshot teleport=2"; ck "breakpoint one-shot (nao para de novo)" $? 0
# a cada tick conta 1 teleport por tick executado
OUT=$("$HOST" --exec "
hv1.wavedbg.reset(); hv1.wavedbg.breakpoint('afk')
local c = hv1.composer.load('{\"name\":\"d2\",\"primitives\":[{\"kind\":\"afk\",\"interval\":5,\"action\":\"jump\"}]}', 'd2')
c:tick(0.016)
print('pausa_afk='..tostring(hv1.wavedbg.paused_kind()))
hv1.wavedbg.rearm()
print('rearm='..tostring(hv1.wavedbg.paused() == false))
" 2>&1)
echo "$OUT" | grep -q "pausa_afk=afk"; ck "breakpoint em outro node" $? 0

# ------------------------------------------------------------------ 5. Wave Docs
echo "== 5. Wave Documentation =="
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --docs 2>&1)
ck "docs lista as 3 primitivas" "$(echo "$OUT" | grep -c '^DOCS_OK: ')" 3
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --docs afk 2>&1)
echo "$OUT" | grep -q 'DOCS_OK: afk primitive, params={interval, action}, example={"kind":"afk","interval":5,"action":"jump"}'
ck "linha de docs do afk no contrato" $? 0
echo "    $(echo "$OUT" | head -1)"
OUT=$(MSYS2_ARG_CONV_EXCL='*' "$HVDR" --docs flying 2>&1)
echo "$OUT" | grep -q "DOCS_FAIL"; ck "primitiva desconhecida -> DOCS_FAIL" $? 0
OUT=$("$HOST" --exec "
local a = hv1.docs.all()
print('n='..#a..' kinds='..table.concat(a, ','))
print('tooltip_linhas='..(select(2, hv1.docs.tooltip('mirror'):gsub('\n','\n')) + 1))
local l, p, e, h = hv1.docs.for_node('mirror')
print('params='..tostring(p))
" 2>&1)
echo "$OUT" | grep -q "n=3 kinds=teleport,afk,mirror"; ck "API lista as 3" $? 0
echo "$OUT" | grep -q "tooltip_linhas=3"; ck "tooltip do painel tem 3 linhas" $? 0
# tooltip no painel: a selecao de um node loga o DOCS_OK (mesma fonte)
MSYS2_ARG_CONV_EXCL='*' "$HVDR" --panel --script --out "$HV/v16_panel.json" > "$HV/v16_panel.log" 2>&1
echo "$(cat "$HV/v16_panel.log")" | grep -q "^DOCS_OK: teleport primitive"; ck "painel exibe o help do node (tooltip)" $? 0

# ------------------------------------------------------------------ 6. Ace
echo "== 6. Ace v1.6 (test_wave_hardening_v16.luau) =="
ACE=roblox/tool/baits/test_wave_hardening_v16.luau
"$HV/hv_compile.exe" "$ACE" "$HV/ace_v16.luac" client > "$HV/ace_v16.log" 2>&1
ck "Ace compila (encoder do cliente)" "$(grep -c 'COMPILE=OK' "$HV/ace_v16.log")" 1
grep -oE 'blob=[0-9]+ B' "$HV/ace_v16.log" | head -1 | sed 's/^/    /'
# origin com o candidato do HOST (o Ace roda DENTRO do host; dry-run evita staging cruzado)
rm -rf "$HV/v16_ace_origin"
cp "$HOST" "$HV/v16_host_candidate.exe"
"$PY" - "$HV/v16_host_candidate.exe" "$PV" <<'PYEOF'
import sys
p, cur = sys.argv[1], sys.argv[2]
d = bytearray(open(p, 'rb').read())
off = d.find(cur.encode() + b'\x00')
if off < 0: print("MEASURE host candidato: literal %s nao encontrado" % cur); sys.exit(1)
d[off:off+len(cur)] = (cur[:-1] + str(int(cur[-1]) + 1)).encode()
open(p, 'wb').write(bytes(d))
print("MEASURE host candidato: %s -> %s+1" % (cur, cur))
PYEOF
"$PY" roblox/tool/gen_update_origin.py "$HV/v16_host_candidate.exe" "$HV/v16_ace_origin" --version 1.7 --base "$HOST" >/dev/null 2>&1
killport "$UPORT"
( "$PY" roblox/tool/cloud_server.py "$UPORT" "$HV/v16_ace_origin" >"$HV/v16_ace_server.log" 2>&1 & )
CODE=000
for i in $(seq 1 40); do
  CODE=$(curl -s -m 2 -o /dev/null -w "%{http_code}" "http://127.0.0.1:$UPORT/update/manifest.txt" 2>/dev/null)
  [ "$CODE" = "200" ] && break
  sleep 0.25
done
ck "origin do Ace no ar" "${CODE:-000}" 200
OUT=$(HV1_UPDATE_ORIGIN="http://127.0.0.1:$UPORT/" "$HOST" --run "$ACE" 2>&1)
echo "$OUT" | grep -E "^ACE (PASS|FAIL)" | sed 's/^/    /'
DONE=$(echo "$OUT" | sed -n 's/.*ACE DONE pass=\([0-9]*\) fail=\([0-9]*\).*/\1 \2/p' | head -1)
ck "Ace: fail == 0" "$(echo "$DONE" | cut -d' ' -f2)" 0
ck "Ace: pass >= 18" "$([ "${DONE%% *}" -ge 18 ] 2>/dev/null && echo sim)" sim
echo "$OUT" | grep -q "^ACE UPDATE "; ck "Ace: update com delta" $? 0
echo "$OUT" | grep -q "^ACE DEBUGGER paused at node 'teleport'"; ck "Ace: debugger pausou" $? 0
echo "$OUT" | grep -q "^ACE DOCS DOCS_OK: afk primitive"; ck "Ace: docs" $? 0
ck "Ace nao encenou update do host (dry-run)" "$([ -f "$HOST.new" ] && echo existe || echo ausente)" ausente
killport "$UPORT"

echo
echo "TOTAL: $PASS pass, $FAIL fail, $SKIP skip"
[ "$FAIL" -eq 0 ]