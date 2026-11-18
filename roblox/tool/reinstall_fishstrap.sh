#!/usr/bin/env bash
# reinstall_fishstrap.sh — reinstalacao COMPLETA do Fishstrap, com backup e verificacao.
#
# Passos: (1) fecha app/cliente; (2) backup da config; (3) afasta a pasta do app PRESERVANDO Versions/
# (o cliente Roblox ja' baixado, ~1.5 GB) e a cache Downloads/; (4) roda o instalador (silencioso /S);
# (5) restaura a config e reaplica os ajustes de rede; (6) verifica e tenta subir o cliente.
#
# Uso:
#   bash roblox/tool/reinstall_fishstrap.sh --dry-run
#   bash roblox/tool/reinstall_fishstrap.sh [--installer C:/hv/fishstrap-installer.exe]
set -u
DRY=0; INST=""
while [ "$#" -gt 0 ]; do
  case "$1" in
    --dry-run) DRY=1; shift;;
    --installer) INST="$2"; shift 2;;
    *) echo "arg desconhecido: $1"; exit 2;;
  esac
done
F="$LOCALAPPDATA/Fishstrap"
TS=$(date +%Y%m%d-%H%M%S)
BAK="C:/hv/fishstrap-backup-$TS"
OLD="$LOCALAPPDATA/Fishstrap.old-$TS"
[ -z "$INST" ] && INST="C:/hv/fishstrap-installer.exe"

echo "== 0) estado =="
ls -1 "$F/Versions" 2>/dev/null | sed 's/^/   cliente: /'
echo "   app: $(stat -c %s "$F/Fishstrap.exe" 2>/dev/null || echo ausente) bytes"

if [ "$DRY" = "1" ]; then
  echo "== dry-run: instalador=${INST} ($(stat -c %s "$INST" 2>/dev/null || echo AUSENTE) bytes) =="
  echo "   plano: fechar app/cliente -> backup em $BAK -> mover $F para $OLD (preservando Versions/ e Downloads/)"
  echo "          -> rodar '$INST /S' -> restaurar config -> reprogramar CheckForUpdates=false -> subir o cliente"
  exit 0
fi

[ -f "$INST" ] || { echo "FAIL: instalador ausente: $INST (rode roblox/tool/fetch_fishstrap.py)"; exit 3; }

echo "== 1) fechando app e cliente =="
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM Fishstrap.exe >/dev/null 2>&1 && echo "   Fishstrap fechado" || echo "   Fishstrap nao estava rodando"
MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM RobloxPlayerBeta.exe >/dev/null 2>&1 && echo "   cliente fechado" || echo "   cliente nao estava rodando"
sleep 2

echo "== 2) backup da config em $BAK =="
mkdir -p "$BAK"
for x in Settings.json State.json Data.json RobloxState.json; do [ -f "$F/$x" ] && cp "$F/$x" "$BAK/"; done
for d in Modifications CustomThemes; do [ -d "$F/$d" ] && cp -r "$F/$d" "$BAK/"; done
echo "   arquivos: $(ls -1 "$BAK" | tr '\n' ' ')"

echo "== 3) afastando o app (preservando Versions/ e Downloads/) =="
mv "$F" "$OLD" || { echo "FAIL: nao consegui mover $F"; exit 4; }
mkdir -p "$F"
for d in Versions Downloads; do
  if [ -d "$OLD/$d" ]; then mv "$OLD/$d" "$F/" && echo "   preservado: $d"; fi
done

echo "== 4) instalador (silencioso) =="
MSYS2_ARG_CONV_EXCL='*' cmd.exe /c start "" /wait "$INST" /S >/dev/null 2>&1
RC=$?
echo "   rc=$RC"
for i in $(seq 1 20); do
  [ -f "$F/Fishstrap.exe" ] && break
  sleep 3
done
if [ -f "$F/Fishstrap.exe" ]; then echo "   app instalado: $(stat -c %s "$F/Fishstrap.exe") bytes"; else
  echo "   app NAO apareceu em $F apos 60s — pode ter instalado em outro caminho ou exigido UI"
  echo "   conteudo de $F: $(ls -1 "$F" 2>/dev/null | tr '\n' ' ')"
fi

echo "== 5) restaurando config + ajustes de rede =="
for x in Settings.json State.json Data.json RobloxState.json; do [ -f "$BAK/$x" ] && cp "$BAK/$x" "$F/$x" && echo "   restaurado: $x"; done
for d in Modifications CustomThemes; do [ -d "$BAK/$d" ] && cp -r "$BAK/$d" "$F/" && echo "   restaurado: $d"; done
SET="$F/Settings.json"
if [ -f "$SET" ]; then
  "/c/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe" - "$SET" <<'PY'
import json, sys
p = sys.argv[1]
# IMPORTANTE: o .NET (System.Text.Json) RECUSA BOM -> abrir/gravar SEM utf-8-sig, em binario.
raw = open(p, 'rb').read()
if raw[:3] == b'ï»¿':
    raw = raw[3:]
j = json.loads(raw.decode('utf-8'))
j['CheckForUpdates'] = False
j['BackgroundUpdatesEnabled'] = False
open(p, 'wb').write(json.dumps(j, indent=2, ensure_ascii=False).encode('utf-8'))
j2 = json.loads(open(p, 'rb').read().decode('utf-8'))
print('   CheckForUpdates =', j2.get('CheckForUpdates'), '| BOM =', open(p, 'rb').read()[:3] == b'ï»¿')
PY
fi

echo "== 6) verificacao =="
echo "   app_bytes=$(stat -c %s "$F/Fishstrap.exe" 2>/dev/null || echo 0)"
echo "   versao(3.x nas strings)=$(grep -a -oE '3\.[0-9]+\.[0-9]+' "$F/Fishstrap.exe" 2>/dev/null | sort | uniq -c | sort -rn | head -1 | awk '{print $2}')"
echo "   clientes preservados=$(ls -1 "$F/Versions" 2>/dev/null | wc -l)"
echo "   config antiga em: $OLD (pode apagar quando validar)"
echo "   backup da config: $BAK"
echo "== reinstall concluido (suba com: bash roblox/tool/start_fishstrap.sh ['roblox-player:1+launchmode:play']) =="
