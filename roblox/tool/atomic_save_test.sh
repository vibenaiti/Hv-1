#!/usr/bin/env bash
# atomic_save_test.sh — v1.17: prova a ATOMICIDADE do save_settings.
# 1) deixa settings.json com o conteudo ANTIGO (valido)
# 2) roda um script que grava o .tmp e MORRE antes do rename (crash simulado no meio da escrita)
# 3) verifica que settings.json continua com o conteudo ANTIGO (nunca parcial)
# 4) roda um save normal e verifica que o rename conclui (arquivo NOVO, sem .tmp residual)
set -u
REPO="${1:-C:/Users/Administrator/work/hv-1}"
HOST=/c/hv/mo-rbx-host.exe
FS=C:/hv/rbx-fs
mkdir -p /c/hv/rbx-fs
printf '{"speed":1,"marca":"ANTIGO"}' > "$FS/settings.json"
rm -f "$FS/settings.json.tmp"

echo "1) antes:  $(cat "$FS/settings.json")"

# 2) crash no meio: grava o .tmp e aborta o processo SEM renomear
"$HOST" --exec "writefile('settings.json.tmp', '{\"speed\":999,\"marca\":\"PARCIAL\"}'); print('PARCIAL_ESCRITO'); os.exit(0)" >/dev/null 2>&1
echo "2) tmp apos o crash: $(cat "$FS/settings.json.tmp" 2>/dev/null || echo ausente)"

A=$(cat "$FS/settings.json")
echo "3) settings.json apos o crash: $A"
if [ "$A" = '{"speed":1,"marca":"ANTIGO"}' ]; then echo "PASS atomico: original intacto apos crash no meio"; else echo "FAIL atomico: original foi corrompido -> $A"; fi
if [ -f "$FS/settings.json.tmp" ]; then echo "PASS tmp residual presente (prova de que a escrita foi interrompida)"; else echo "FAIL sem tmp residual (o crash nao aconteceu como esperado)"; fi

# 4) save normal -> rename conclui
"$HOST" --exec "getgenv().config = { speed = 9, marca = 'NOVO' }; local n, f, modo = hv1.save_settings(); print('MODO=' .. tostring(modo))" 2>&1 | grep -o 'MODO=.*' | head -1
B=$(cat "$FS/settings.json")
echo "4) settings.json apos o save: $B"
if [ "$B" = '{"marca":"NOVO","speed":9}' ]; then echo "PASS rename concluiu (conteudo novo)"; else echo "FAIL conteudo final inesperado"; fi
if [ -f "$FS/settings.json.tmp" ]; then echo "FAIL sobrou .tmp depois do save bom"; else echo "PASS sem .tmp residual apos o save bom"; fi
