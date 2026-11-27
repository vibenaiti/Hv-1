#!/usr/bin/env bash
# lock_test.sh — v1.20: prova o cenário de ARQUIVO TRAVADO (ponto fraco declarado no v1.19).
#   1) prepara settings.json.tmp com conteudo valido
#   2) OUTRO processo trava o arquivo (msvcrt.locking == LockFileEx byte-range)
#   3) hv1.save_settings() deve FALHAR com mensagem clara (FS_LOCKED) e NAO corromper o settings.json
#   4) confere que o settings.json anterior continua intacto
set -u
HOST=/c/hv/mo-rbx-host.exe
FS=C:/hv/rbx-fs
PY="/c/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"

printf '{"marca":"ANTERIOR","n":1}' > "$FS/settings.json"
printf '{"n":9}' > "$FS/settings.json.tmp"

"$PY" -c "
import msvcrt, time
f = open(r'$FS/settings.json.tmp', 'r+b')
msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
print('LOCKTEST holder ok', flush=True)
time.sleep(20)
" > /c/hv/_locktest_holder.txt 2>&1 &
HPID=$!
for i in 1 2 3 4 5 6; do grep -q "holder ok" /c/hv/_locktest_holder.txt 2>/dev/null && break; sleep 1; done
echo "1) holder: $(cat /c/hv/_locktest_holder.txt 2>/dev/null | head -1)"

OUT=$("$HOST" --exec "
getgenv().config = { marca = 'NOVO', n = 9 }
local ok, err = pcall(hv1.save_settings)
print('LOCKTEST recusado=' .. tostring(not ok))
print('LOCKTEST err=' .. tostring(err))
" 2>&1)
echo "$OUT" | grep -E "^LOCKTEST" | sed 's/^/   /'

A=$(cat "$FS/settings.json")
echo "2) settings.json depois da tentativa: $A"
if [ "$A" = '{"marca":"ANTERIOR","n":1}' ]; then echo "PASS lock: JSON anterior intacto"; else echo "FAIL lock: JSON foi corrompido -> $A"; fi
if echo "$OUT" | grep -q "LOCKTEST recusado=true"; then echo "PASS lock: save_settings recusado"; else echo "FAIL lock: save_settings NAO recusou"; fi
if echo "$OUT" | grep -q "FS_LOCKED"; then echo "PASS lock: mensagem FS_LOCKED presente"; else echo "FAIL lock: mensagem sem FS_LOCKED"; fi
wait $HPID 2>/dev/null
rm -f "$FS/settings.json.tmp"