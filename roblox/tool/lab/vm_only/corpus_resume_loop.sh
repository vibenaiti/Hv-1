#!/usr/bin/env bash
# corpus_resume_loop.sh — v1.70: acumula o corpus em clientes FRESCOS via --resume.
# Cada iteracao: mata o cliente (congelado/morto) -> join novo -> sweep --resume (~3 scripts por janela).
# Para quando: 21/21 com status final (ou MAX iteracoes).
set -u
cd C:/Users/Administrator/work/hv-1 || exit 1
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
OUT=C:/hv/corpus/results_nocrt_v170.json
MAX=${1:-8}
for i in $(seq 1 "$MAX"); do
  echo "==== iteracao $i $(date +%H:%M:%S) ===="
  MSYS2_ARG_CONV_EXCL='*' taskkill.exe /F /IM RobloxPlayerBeta.exe >/dev/null 2>&1
  sleep 3
  J=$(bash roblox/tool/lab/vm_only/join_retry.sh 8 70436455086277 2>&1 | tail -1)
  echo "join: $J"
  echo "$J" | grep -q JOIN_OK || { echo "sem join — parando"; break; }
  "$PY" roblox/tool/lab/vm_only/sweep_corpus.py --sleep 2 --retries 1 --batch 8 --resume --out "$OUT" 2>&1 | tail -6
  # resumo atual
  "$PY" - "$OUT" <<'EOF'
import json,sys
d=json.load(open(sys.argv[1],encoding='utf-8'))
por=d.get('por_verdict',{})
finais=sum(1 for r in d['results'] if r['verdict'] not in ('NAO_MEDIDO',))
print('ACUMULADO:', por, 'com_status=%d/21' % finais)
EOF
  F=$(node -e 'const d=require("C:/hv/corpus/results_nocrt_v170.json"); process.stdout.write(String(d.results.filter(r=>r.verdict!=="NAO_MEDIDO").length))')
  [ "$F" -ge 21 ] && { echo "CORPUS COMPLETO (21/21 com status)"; break; }
done
echo "CORPUS-LOOP-DONE"
