#!/usr/bin/env bash
# run_selftest.sh <tag> — roda hv_selftest via MCP e grava C:/hv/hv2out/selftest<tag>.json + .log
# (mesmo formato de selftest169.json/log: JSON bruto da tool + log resumido por caso).
set -u
cd C:/Users/Administrator/work/hv-1 || exit 1
TAG=${1:?tag}
OUT=C:/hv/hv2out
mkdir -p "$OUT"
node roblox/mcp/hvcall.js hv_selftest '{}' > "$OUT/selftest$TAG.json" 2>"$OUT/selftest$TAG.nodeerr" || true
"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe" - "$OUT/selftest$TAG.json" "$OUT/selftest$TAG.log" <<'EOF'
import json, sys
src, dst = sys.argv[1], sys.argv[2]
try:
    d = json.load(open(src, encoding='utf-8'))
except Exception as e:
    print('JSON invalido:', e); sys.exit(2)
lines = []
lines.append('SELFTEST ok=%s wall=%sms neg=%s/%s stage1=%s(%s/%s) stage2=%s(%s/%s) stage3=%s(%s/%s) stage4=%s(%s/%s) stage5=%s(%s/%s)' % (
    d.get('ok'), d.get('__wall_ms') or d.get('ms'),
    d.get('neg_ok'), d.get('n_casos_negativos'),
    d.get('stage1', {}).get('ok'), d.get('stage1', {}).get('pass'), d.get('stage1', {}).get('n'),
    d.get('stage2', {}).get('ok'), d.get('stage2', {}).get('pass'), d.get('stage2', {}).get('n'),
    d.get('stage3', {}).get('ok'), d.get('stage3', {}).get('pass'), d.get('stage3', {}).get('n'),
    d.get('stage4', {}).get('ok'), d.get('stage4', {}).get('pass'), d.get('stage4', {}).get('n'),
    d.get('stage5', {}).get('ok'), d.get('stage5', {}).get('pass'), d.get('stage5', {}).get('n')))
for st in ('stage1', 'stage2', 'stage3', 'stage4', 'stage5'):
    for c in d.get(st, {}).get('casos', []):
        lines.append('  %s %s %s :: %s' % (st, c.get('name'), 'OK' if c.get('ok') else 'FAIL', str(c.get('got'))[:220]))
open(dst, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
print('\n'.join(lines[:8]))
print('WROTE', dst)
EOF
