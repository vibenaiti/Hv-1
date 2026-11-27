#!/usr/bin/env bash
# corpus_recheck_loop2.sh — recheck do corpus com JOIN POR SOFTWARE (hv2_autojoin.py, sem clique humano).
# Ciclo: taskkill cliente -> hv_client start (gamelib) -> autojoin (cua-driver foreground) -> sweep --resume.
# NAO toca results_nocrt_v170.json (OUT separado). Para quando: 21/21 com status final (ou MAX iteracoes).
set -u
cd C:/Users/Administrator/work/hv-1 || exit 1
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
OUT=C:/hv/corpus/results_nocrt_v170_recheck_20261125.json
LOG=C:/hv/hv2out/recheck_loop2_20261125.log
MAX=${1:-12}
echo "RECHECK-LOOP2 start $(date +%H:%M:%S) MAX=$MAX (join POR SOFTWARE)" | tee -a "$LOG"
for i in $(seq 1 "$MAX"); do
  echo "==== iteracao $i $(date +%H:%M:%S) ====" | tee -a "$LOG"
  # matar TUDO do player e ESPERAR a extincao real (o "Roblox Game Client" residual segura 20-30 s;
  # subir antes dele sair = warning do Fishstrap e falso cliente vivo)
  "$PY" C:/Users/Administrator/work/hv-1/roblox/tool/lab/autojoin/kill_client.py --timeout 60 2>&1 | tee -a "$LOG"
  # garante UM cliente no gamelib via hv_client start (binario direto --fast; sem 2a sessao Fishstrap)
  C:/hv/hv2ctl.exe client start >/dev/null 2>&1 || true
  sleep 6
  J=$(C:/hv/lab/join_auto.sh 2>&1 | tail -1)
  echo "autojoin: $J" | tee -a "$LOG"
  echo "$J" | grep -q JOIN_OK || { echo "autojoin falhou em t=$i — parando" | tee -a "$LOG"; break; }
  "$PY" roblox/tool/lab/vm_only/sweep_corpus.py --sleep 2 --retries 1 --batch 8 --resume --out "$OUT" 2>&1 | tail -8 | tee -a "$LOG"
  F=$("$PY" -c "import json;d=json.load(open('$OUT',encoding='utf-8'));print(sum(1 for r in d['results'] if r['verdict'] in ('RUNS','PCALL_ERR','CLIENT_KILLER','AUSENTE')))" 2>/dev/null)
  P=$("$PY" -c "import json;d=json.load(open('$OUT',encoding='utf-8'));print(d.get('por_verdict'))" 2>/dev/null)
  echo "ACUMULADO: $P com_status=${F:-?}/21" | tee -a "$LOG"
  [ "${F:-0}" -ge 21 ] 2>/dev/null && { echo "RECHECK COMPLETO (21/21 com status)" | tee -a "$LOG"; break; }
done
echo "RECHECK-LOOP2-DONE $(date +%H:%M:%S)" | tee -a "$LOG"
