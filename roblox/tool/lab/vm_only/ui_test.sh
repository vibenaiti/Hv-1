#!/usr/bin/env bash
# ui_test.sh -- Builder-B / rodada "UI in-VM" (HV-2). UMA injecao in-client; NAO mata o cliente.
#   a) PID por nome (vazio => CLIENTE MORTO, exit 2 -- nao sobe cliente)
#   b) SHA0 da dll + BASELINE
#   c) poll do rebuild: 40x30s (UI_TEST_POLL_N/UI_TEST_POLL_SLEEP; esgotou => BUILD NAO DETECTADO, exit 3)
#   d) stage=6 + ui_smoke.lua -> vm_in.lua + UMA injecao hv_load --stage 3 --prot-after (rc+stdout em arquivo)
#   e) proof (copia + grep + cliente vivo)   f) captura desktop -> PNG   g) contagem de pixels (counter puro)
#   h) IMPL-uitest.md.   Morte do cliente no meio => registra horario e sai.
# Knobs de ensaio: UI_TEST_MODE=rehearsal (pula c+d; artefatos *-rehearsal) | UI_TEST_NOINJECT=1 (guard, exit 8).
# Exit: 0 ok | 2 sem cliente | 3 build nao detectado | 4 morte durante poll/pre-injecao | 5 morte pos-injecao
#       | 6 proof/load/pcall ruim | 8 guard NOINJECT | 9 ui_smoke.lua ausente
set -u
ROUND='C:/hv/hv2out/ui-round'
VMDIR='C:/Users/Administrator/work/hv-1/roblox/tool/lab/vm_only'
HV='C:/hv'
DLL="$HV/vm-only.dll"
BASELINE='d5f8eb562484c0457796e2cb620e526fa98aa771199108e1f62524947161ec42'
PY='C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe'
CUA='C:/Users/Administrator/AppData/Local/hermes/tools/cua-driver-0.21.0-win32-x64/cua-driver.exe'
EXTRACT='C:/Users/Administrator/AppData/Local/hermes/cache/scratch/extract_shot.py'
LOG="$ROUND/ui_test.log"
MODE=${UI_TEST_MODE:-real}
NOINJ=${UI_TEST_NOINJECT:-0}
POLL_N=${UI_TEST_POLL_N:-40}
POLL_S=${UI_TEST_POLL_SLEEP:-30}
SFX=''
PSUF='-uitest'
[ "$MODE" = rehearsal ] && { SFX='-rehearsal'; PSUF='-uitest-rehearsal'; }
mkdir -p "$ROUND"
cd "$HV" || exit 1
exec > >(tee -a "$LOG") 2>&1

ts() { date '+%F %T %z'; }
shaf() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }
alive() { MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI "PID eq $1" /FO CSV /NH 2>/dev/null | grep -q "\"$1\""; }

T0=$(ts)
echo "===== ui_test.sh INICIO $T0 (modo=$MODE) ====="

# ---- counter (garante o artefato; se ausente, recria do heredoc embutido) ----
CNT="$ROUND/count_red_pixels.py"
if [ ! -f "$CNT" ]; then
  cat > "$CNT" <<'PYEOF'
#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""count_red_pixels.py <png> -- contagem de pixels 'vermelho forte' e 'verde forte'.

Python PURO (somente stdlib: zlib + struct). Suporta PNG 8-bit, color type 2 (RGB) e
6 (RGBA), sem interlace, com os 5 filtros de linha (0=None, 1=Sub, 2=Up, 3=Average, 4=Paeth).

Conta na METADE ESQUERDA da imagem (x < largura/2):
  vermelho forte: R>180 e G<80 e B<80
  verde forte:    G>150 e R<80

Imprime (linha pedida -- os dois numeros):
  esquerda: vermelhos=<N> verdes=<M>
e uma linha extra informativa:
  total(extra): vermelhos=<N> verdes=<M>
"""
import sys, zlib, struct


def _paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def load_png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('nao e um PNG valido: %s' % path)
    pos = 8
    idat = []
    w = h = bitdepth = color = inter = None
    while pos + 8 <= len(data):
        ln, typ = struct.unpack('>I4s', data[pos:pos + 8])
        pos += 8
        body = data[pos:pos + ln]
        pos += ln + 4
        if typ == b'IHDR':
            w, h, bitdepth, color, _comp, _filt, inter = struct.unpack('>IIBBBBB', body)
        elif typ == b'IDAT':
            idat.append(body)
        elif typ == b'IEND':
            break
    if bitdepth != 8:
        raise ValueError('bit depth %s nao suportado (so 8)' % bitdepth)
    if color not in (2, 6):
        raise ValueError('color type %s nao suportado (so 2=RGB e 6=RGBA)' % color)
    if inter != 0:
        raise ValueError('interlace %s nao suportado (so 0)' % inter)
    raw = zlib.decompress(b''.join(idat))
    ch = 3 if color == 2 else 4
    stride = w * ch
    if len(raw) != (stride + 1) * h:
        raise ValueError('IDAT com tamanho inesperado: %d != %d' % (len(raw), (stride + 1) * h))
    rows = []
    pos = 0
    prev = bytearray(stride)
    for y in range(h):
        f = raw[pos]
        pos += 1
        cur = bytearray(raw[pos:pos + stride])
        pos += stride
        if f == 1:
            for i in range(ch, stride):
                cur[i] = (cur[i] + cur[i - ch]) & 0xFF
        elif f == 2:
            for i in range(stride):
                cur[i] = (cur[i] + prev[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                a = cur[i - ch] if i >= ch else 0
                cur[i] = (cur[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif f == 4:
            for i in range(stride):
                a = cur[i - ch] if i >= ch else 0
                b = prev[i]
                c = prev[i - ch] if i >= ch else 0
                cur[i] = (cur[i] + _paeth(a, b, c)) & 0xFF
        elif f != 0:
            raise ValueError('filtro %d desconhecido (linha %d)' % (f, y))
        rows.append(bytes(cur))
        prev = cur
    return w, h, ch, rows


def main():
    if len(sys.argv) != 2:
        print('uso: count_red_pixels.py <png>')
        return 64
    path = sys.argv[1]
    w, h, ch, rows = load_png(path)
    nleft = (w + 1) // 2  # x < largura/2
    t_r_hi = bytes(1 if v > 180 else 0 for v in range(256))   # R>180
    t_g_lo = bytes(1 if v < 80 else 0 for v in range(256))    # G<80 / R<80
    t_b_lo = bytes(1 if v < 80 else 0 for v in range(256))    # B<80
    t_g_hi = bytes(1 if v > 150 else 0 for v in range(256))   # G>150
    red_l = green_l = red_t = green_t = 0
    for row in rows:
        r = row[0::ch]
        g = row[1::ch]
        b = row[2::ch]
        mr_hi = int.from_bytes(r.translate(t_r_hi), 'big')      # R>180
        mr_lo = int.from_bytes(r.translate(t_g_lo), 'big')      # R<80
        mg_lo = int.from_bytes(g.translate(t_g_lo), 'big')      # G<80
        mb_lo = int.from_bytes(b.translate(t_b_lo), 'big')      # B<80
        red = (mr_hi & mg_lo & mb_lo).to_bytes(w, 'big')       # R>180 e G<80 e B<80
        green = (int.from_bytes(g.translate(t_g_hi), 'big') & mr_lo).to_bytes(w, 'big')  # G>150 e R<80
        red_t += red.count(1)
        green_t += green.count(1)
        red_l += red[:nleft].count(1)
        green_l += green[:nleft].count(1)
    print('img: %dx%d ch=%d left=%d' % (w, h, ch, nleft))
    print('esquerda: vermelhos=%d verdes=%d' % (red_l, green_l))
    print('total(extra): vermelhos=%d verdes=%d' % (red_t, green_t))
    return 0


if __name__ == '__main__':
    sys.exit(main())
PYEOF
  echo "g0) counter recriado via heredoc embutido (estava ausente)"
else
  echo "g0) counter presente: $CNT sha=$(shaf "$CNT" | cut -c1-16).."
fi

# ---- (a) PID por nome ----
TL=$(MSYS2_ARG_CONV_EXCL='*' tasklist.exe /FI 'IMAGENAME eq RobloxPlayerBeta.exe' /FO CSV /NH 2>/dev/null | tr -d '\r')
PID=$(printf '%s\n' "$TL" | sed -n '1s/^"[^"]*","\([0-9]*\)".*/\1/p')
if [ -z "${PID:-}" ]; then
  echo "a) CLIENTE MORTO ($(ts)) -- tasklist vazio: [$TL]; NAO subo cliente; exit 2"
  exit 2
fi
echo "a) pid=$PID (tasklist: $TL | $(ts))"

# ---- (b) SHA0 + baseline ----
SHA0=$(shaf "$DLL")
echo "b) sha0=$SHA0 baseline=$BASELINE iguais=$([ "$SHA0" = "$BASELINE" ] && echo sim || echo nao)"

# ---- (c) poll do rebuild ----
NOVO=''
RC=''
if [ "$MODE" = real ]; then
  echo "c) poll: ate ${POLL_N} iteracoes de ${POLL_S}s"
  if [ "$SHA0" != "$BASELINE" ]; then
    NOVO="$SHA0"; echo "c) dll no disco ja difere do baseline no inicio (sha=$SHA0) -- segue sem esperar o poll"
  fi
  for i in $(seq 1 "$POLL_N"); do
    [ -n "$NOVO" ] && break
    sleep "$POLL_S"
    if ! alive "$PID"; then echo "c) i=$i CLIENTE MORTO durante o poll ($(ts)); exit 4"; exit 4; fi
    S=$(shaf "$DLL")
    if [ "$S" != "$SHA0" ] && [ "$S" != "$BASELINE" ]; then
      sleep 3; S2=$(shaf "$DLL")
      if [ -n "$S2" ] && [ "$S" = "$S2" ]; then
        NOVO="$S2"; echo "c) i=$i NOVA DLL detectada sha=$NOVO ($(ts))"; break
      fi
      echo "c) i=$i sha instavel ($S -> $S2), aguardando escrita estabilizar"
    else
      echo "c) i=$i/$POLL_N sha=${S:0:12}.. alive=sim $(date +%H:%M:%S)"
    fi
  done
  if [ -z "$NOVO" ]; then echo "c) BUILD NAO DETECTADO apos ${POLL_N}x${POLL_S}s ($(ts)); exit 3"; exit 3; fi
  SHA_NOVO="$NOVO"
  DSZ=$(stat -c '%s' "$DLL" 2>/dev/null); DMT=$(stat -c '%y' "$DLL" 2>/dev/null)
  echo "c) dll nova: size=$DSZ mtime=$DMT"
  if [ "$NOINJ" = "1" ]; then echo "d) GUARD NOINJECT=1: mudanca detectada, mas SEM injecao (ensaio); exit 8"; exit 8; fi
else
  echo "c) rehearsal: poll + injecao pulados (a injecao e UMA e so no modo real)"
  SHA_NOVO='(rehearsal)'; DSZ='-'; DMT='-'
fi

# ---- (d) injecao unica ----
if [ "$MODE" = real ]; then
  if ! alive "$PID"; then echo "d) CLIENTE MORTO antes da injecao ($(ts)); exit 4"; exit 4; fi
  [ -f "$VMDIR/ui_smoke.lua" ] || { echo "d) ERRO: $VMDIR/ui_smoke.lua ausente; exit 9"; exit 9; }
  printf '6' > "$HV/vm_stage.txt"
  cp -f "$VMDIR/ui_smoke.lua" "$HV/vm_in.lua"
  if cmp -s "$VMDIR/ui_smoke.lua" "$HV/vm_in.lua"; then echo "d) vm_in.lua = ui_smoke.lua (cmp ok)"; else echo "d) AVISO: cmp de vm_in.lua divergente"; fi
  echo "d) injecao unica: hv_load.exe $PID $DLL user32.dll!PeekMessageW --stage 3 --prot-after ($(ts))"
  "$HV/hv_load.exe" "$PID" "$DLL" 'user32.dll!PeekMessageW' --stage 3 --prot-after > "$ROUND/hv_load$PSUF.log" 2>&1
  RC=$?
  echo "d) rc=$RC (log: $ROUND/hv_load$PSUF.log, $(stat -c '%s' "$ROUND/hv_load$PSUF.log" 2>/dev/null)B)"
  sed -n '1,14p' "$ROUND/hv_load$PSUF.log" 2>/dev/null | sed 's/^/d| /'
fi

# ---- (e) proof + captura cedo ----
do_capture() { # $1=sufixo nome, $2=png saida
  local sx="$1" png="$2"
  "$CUA" call get_desktop_state '{}' > "$ROUND/desktop_uitest${sx}${SFX}.json" 2> "$ROUND/desktop_uitest${sx}${SFX}.err"
  RC_CUA=$?
  echo "f) cua${sx} rc=$RC_CUA json=$(stat -c '%s' "$ROUND/desktop_uitest${sx}${SFX}.json" 2>/dev/null)B ($(ts))"
  "$PY" "$EXTRACT" "$ROUND/desktop_uitest${sx}${SFX}.json" "$png" 2>&1 | sed 's/^/f| /'
  if [ -f "$png" ]; then echo "f) png${sx}=$png ($(stat -c '%s' "$png")B)"; else echo "f) ERRO: png${sx} nao gerado"; fi
}

sleep 3
if [ -f "$HV/vm-proof.log" ]; then
  cp -f "$HV/vm-proof.log" "$ROUND/proof$PSUF.txt" && echo "e) snapshot do proof t+3s copiado"
else
  echo "e) proof ainda ausente em t+3s"
fi
do_capture '-early' "$ROUND/ui-screen-early$SFX.png"
if [ -f "$ROUND/ui-screen-early$SFX.png" ]; then
  "$PY" "$CNT" "$ROUND/ui-screen-early$SFX.png" 2>&1 | tee "$ROUND/pixels-early$SFX.out"
fi

for k in 1 2 3 4 5 6 7 8 9 10; do
  [ -f "$HV/vm-proof.log" ] && grep -q '^pcall_ret=' "$HV/vm-proof.log" 2>/dev/null && break
  sleep 3
done
if [ -f "$HV/vm-proof.log" ]; then
  cp -f "$HV/vm-proof.log" "$ROUND/proof$PSUF.txt"
  echo "e) proof copiado: $ROUND/proof$PSUF.txt ($(stat -c '%s' "$ROUND/proof$PSUF.txt")B, mtime $(stat -c '%y' "$HV/vm-proof.log"))"
  echo "e) grep pedido (load_ret/pcall_ret/prints/instancias/pid):"
  grep -E '^(load_ret|pcall_ret|prints|instancias|pid)=' "$ROUND/proof$PSUF.txt" | sed 's/^/  /'
  echo "e) print ui-smoke: $(grep -F 'ui-smoke' "$ROUND/proof$PSUF.txt" 2>/dev/null | head -1)"
else
  echo "e) SEM proof ($HV/vm-proof.log ausente apos a injecao)"
fi
A_FIM=nao; alive "$PID" && A_FIM=sim
echo "e) cliente vivo pos-injecao=$A_FIM ($(ts))"

# ---- (f) captura principal ----
do_capture '' "$ROUND/ui-screen$SFX.png"

# ---- (g) contagem de pixels ----
"$PY" - "$ROUND/counter_selftest$SFX.png" <<'PYEOF'
import sys, zlib, struct
path = sys.argv[1]
W, H = 200, 80
RED = (230, 20, 20); GREEN = (20, 220, 40); BG = (10, 10, 10)
img = [[list(BG) for _ in range(W)] for _ in range(H)]
for y in range(3):
    for x in range(10, 20): img[y][x] = list(RED)      # 30 vermelhos, metade esquerda
for x in range(2, 14): img[5][x] = list(GREEN)         # 12 verdes, metade esquerda
for x in range(120, 140): img[0][x] = list(RED)        # 20 vermelhos, metade direita (nao contam)
def paeth(a, b, c):
    p = a + b - c; pa = abs(p - a); pb = abs(p - b); pc = abs(p - c)
    return a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
raw = bytearray(); prev = bytes(W * 3)
for y in range(H):
    cur = bytes(v for px in img[y] for v in px)
    ft = y % 5
    line = bytearray(len(cur))
    for i in range(len(cur)):
        a = cur[i - 3] if i >= 3 else 0; b = prev[i]; c = prev[i - 3] if i >= 3 else 0
        pred = 0 if ft == 0 else a if ft == 1 else b if ft == 2 else (a + b) // 2 if ft == 3 else paeth(a, b, c)
        line[i] = (cur[i] - pred) & 0xFF
    raw.append(ft); raw += line; prev = cur
def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xFFFFFFFF)
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')
open(path, 'wb').write(png)
print('selftest png: %s (%dB, filtros 0-4 alternados por linha)' % (path, len(png)))
PYEOF
echo "g) counter selftest (resposta conhecida: esquerda vermelhos=30 verdes=12):"
"$PY" "$CNT" "$ROUND/counter_selftest$SFX.png" 2>&1 | tee "$ROUND/counter_selftest$SFX.out"
SEL=$(grep '^esquerda:' "$ROUND/counter_selftest$SFX.out" 2>/dev/null | head -1)
case "$SEL" in
  *'vermelhos=30 verdes=12'*) echo "g) counter selftest=PASS";;
  *) echo "g) counter selftest=FAIL (veio: $SEL)";;
esac
if [ -f "$ROUND/ui-screen$SFX.png" ]; then
  echo "g) contagem principal (metade esquerda, x<largura/2) em ui-screen$SFX.png:"
  "$PY" "$CNT" "$ROUND/ui-screen$SFX.png" 2>&1 | tee "$ROUND/pixels$SFX.out"
else
  echo "g) ERRO: ui-screen$SFX.png ausente, sem contagem principal"
fi
PIXM=$(grep '^esquerda:' "$ROUND/pixels$SFX.out" 2>/dev/null | head -1)
PIXE=$(grep '^esquerda:' "$ROUND/pixels-early$SFX.out" 2>/dev/null | head -1)

# ---- (h) IMPL ----
PROOF_OK=nao
if [ -f "$ROUND/proof$PSUF.txt" ] && grep -q '^load_ret=0' "$ROUND/proof$PSUF.txt" && grep -q '^pcall_ret=0' "$ROUND/proof$PSUF.txt"; then PROOF_OK=sim; fi
{
echo "# IMPL-uitest -- rodada UI in-VM (Builder-B: harness + teste in-client)"
echo
echo "- modo: $MODE"
echo "- inicio: $T0 | fim: $(ts)"
echo "- pid testado: $PID (RobloxPlayerBeta.exe, re-resolvido por nome)"
echo "- dll: sha256=$SHA_NOVO size=$DSZ mtime=$DMT (baseline=$BASELINE)"
echo "- hv_load rc=$RC (log: $ROUND/hv_load$PSUF.log)"
echo "- proof ($ROUND/proof$PSUF.txt): proof_ok=$PROOF_OK"
grep -E '^(pid|run_id|load_ret|pcall_ret|prints|instancias|vm_closed)=' "$ROUND/proof$PSUF.txt" 2>/dev/null | sed 's/^/  - /'
echo "  - print do script: $(grep -F 'ui-smoke' "$ROUND/proof$PSUF.txt" 2>/dev/null | head -1)"
echo "- captura principal: $ROUND/desktop_uitest$SFX.json (cua rc=${RC_CUA:-n/a}) -> $ROUND/ui-screen$SFX.png"
echo "  - contagem metade esquerda: ${PIXM:-indisponivel}"
echo "- captura cedo (t+3s): $ROUND/ui-screen-early$SFX.png -> ${PIXE:-indisponivel}"
echo "- counter selftest (resposta conhecida 30/12): ${SEL:-n/a}"
echo "- cliente vivo no fim: $A_FIM"
echo "- limitacoes:"
echo "  - v0: sem interacao (cliques) e sem hierarquia de Position; aceita-se apenas o desenho do frame/texto/botao."
echo "  - contagem restrita a metade esquerda (x<largura/2) do desktop; a janela do cliente fica na metade esquerda (pre-captura em scratch/hv-ui-round/pre_screen.png)."
echo "  - contador: PNG 8-bit nao-entrelacado RGB/RGBA; canal alfa nao composto; limiares R>180/G<80/B<80 e G>150/R<80."
echo "  - UMA injecao, sem retry; anti-tamper pode derrubar o cliente (registrado com horario)."
echo "  - proof lido ~3s apos a injecao (+ ate 30s de espera extra por pcall_ret)."
} > "$ROUND/IMPL$PSUF.md"
echo "h) IMPL escrito: $ROUND/IMPL$PSUF.md ($(stat -c '%s' "$ROUND/IMPL$PSUF.md" 2>/dev/null)B)"

X=0
if [ "$PROOF_OK" != sim ]; then X=6; fi
if [ "$A_FIM" != sim ]; then X=5; fi
echo "===== ui_test.sh FIM $(ts) exit=$X ====="
exit $X
