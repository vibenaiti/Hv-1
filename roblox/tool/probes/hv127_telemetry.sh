#!/usr/bin/env bash
# hv127_telemetry.sh - v1.27: medicao UNICA do mapper na bancada (M1: 3/3) no CAMINHO PADRAO.
#
#   bash roblox/tool/probes/hv127_telemetry.sh [N=3]
#
# Nao usa --peb-register: a auto-descoberta por PEB esta' FORA do caminho padrao (M5) porque a entrada
# LDR sintetica quebra a enumeracao do Toolhelp (medido: cands 4 -> 0). Cada rodada sobe um alvo novo
# (a bancada morre dentro do DllMain mapeado, que e' o fato medido do v1.26/1.27).
#
# Saida por rodada: HV127 MAP run=<i> imports=.. relocs=.. cands=.. tls=.. protect=.. dllmain_ret=.. host=..
# (v1.27c: dllmain_ret_observado=2 = o stub executou, o DllMain retornou e o evento foi sinalizado)
# Saida final:      HV127 MAP total=<N> verdes=<M>   (+ exit 2 se nao conseguiu medir, exit 1 se <N verdes)
set -u
cd "$(dirname "$0")/../../.." || exit 2
HV=${HV:-C:/hv}
INJ="$HV/injector_apc.exe"
BENCH="$HV/win32k_bench.exe"
DLL="$HV/hv1_native.dll"
N=${1:-3}
LOG="${TMPDIR:-/tmp}/hv127_tel"
mkdir -p "$LOG" 2>/dev/null

verdes=0; sem_alvo=0
for i in $(seq 1 "$N"); do
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
  f="$LOG/run$i.log"; : > "$f"
  ( "$BENCH" 300000 > "$f" 2>&1 & )
  for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "WB pid=" "$f" && break; sleep 0.4; done
  pid=$(grep -o "pid=[0-9]*" "$f" | head -1 | cut -d= -f2)
  if [ -z "${pid:-}" ]; then echo "HV127 MAP run=$i SEM_ALVO"; sem_alvo=$((sem_alvo+1)); continue; fi
  o="$LOG/run$i.map"
  "$INJ" --pid "$pid" --mode map --dll "$DLL" > "$o" 2>&1
  imports=$(grep -oE "imports=[0-9]+" "$o" | head -1 | cut -d= -f2)
  relocs=$(grep -oE "relocs=[0-9]+" "$o"  | head -1 | cut -d= -f2)
  cands=$(grep -oE "cands=[0-9]+" "$o"    | head -1 | cut -d= -f2)
  tls=$(grep -cE "TLS_INDEX TlsAlloc=[0-9]+ escrito_em" "$o")
  prot=$(grep -cE "V124 PROTECT .* NTSTATUS=0x00000000" "$o")
  stub=$(grep -oE "observado=[0-9-]+" "$o" | head -1 | cut -d= -f2)
  alive=$(grep -oE "alive_after=[01]" "$o" | head -1 | cut -d= -f2)
  ok=0
  # criterio = trabalho do mapper (estavel). `dllmain_ret_observado` e' TELEMETRIA do desfecho.
  # v1.40: 214 -> 216 (rbx_anchored.h entrou no modulo nativo: +FindFirstFileA/+CompareFileTime).
  if [ "${imports:-0}" = "216" ] && [ "${relocs:-0}" -ge 1000 ] 2>/dev/null && \
     [ "${cands:-0}" -ge 1 ] 2>/dev/null && [ "${tls:-0}" -ge 1 ] && [ "${prot:-0}" -ge 5 ]; then
    ok=1; verdes=$((verdes+1))
  fi
  echo "HV127 MAP run=$i imports=${imports:-?} relocs=${relocs:-?} cands=${cands:-?} tls=$tls protect=$prot dllmain_ret_observado=${stub:-?} host_alive=${alive:-?} verde=$ok"
  taskkill.exe /F /IM win32k_bench.exe > /dev/null 2>&1
done

echo "HV127 MAP total=$N verdes=$verdes sem_alvo=$sem_alvo"
if [ "$sem_alvo" -gt 0 ]; then echo "HV127 MAP FAIL: $sem_alvo de $N rodadas nao mediram (alvo nao subiu)"; exit 2; fi
[ "$verdes" -eq "$N" ] && echo "HV127 MAP VERDICT mapper verde em $verdes/$N" || echo "HV127 MAP VERDICT mapper verde em $verdes/$N (abaixo do esperado)"
[ "$verdes" -eq "$N" ]