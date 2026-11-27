// mcpsuite.js — roda uma bateria de tools numa UNICA conexao e resume cada uma em 1 linha.
'use strict';
const { spawn } = require('node:child_process');
const SERVER = process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js';

const STEPS = [
  ['hv_smap', {}],
  ['hv_offsets', { op: 'check', names: 'OFF_TS_PTR,OFF_DM_SCRCTX,OFF_DM_PLACEID' }],
  ['hv_threads', { max: 3, stack_words: 128 }],
  ['hv_needle', { pattern: '0000BCC6F77F0000', type: 'hex', max: 3, max_bytes: 300000000 }],
  ['hv_chain', { start: '0xA2B5BDA000', hops: ['+0x18', '+0x10'] }],
  ['hv_valid', { validator: 'tstring', va: '0xA2B5BDA000', plant: true }],
  ['hv_ts', { va: '0xA2B5BDA000' }],
  ['hv_protmap', { min_mb: 200 }],
  ['hv_tick', { ms: 600 }],
  ['hv_snap', { file: 'C:/hv/hv2out/mcpsnap.json' }],
  ['hv_diff', { file: 'C:/hv/hv2out/mcpsnap.json' }],
  ['hv_dm', {}],
  ['hv_batch', { calls: [{ tool: 'hv_smap' }, { tool: 'hv_offsets', args: { op: 'check', names: 'OFF_FDM_PTR' } }, { tool: 'hv_protmap', args: { min_mb: 500 } }, { tool: 'hv_status' }], budget_ms: 30000 }],
  ['hv_canon', { action: 'status' }],
  ['hv_probes', { name: 'aob_info', args: [], timeout_ms: 120000 }],
];

const child = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
let buf = '', id = 0; const waiters = new Map();
child.stdout.on('data', (d) => {
  buf += d.toString(); let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
    if (!line.startsWith('{')) continue;
    let m; try { m = JSON.parse(line); } catch (e) { continue; }
    if (m.id !== undefined && waiters.has(m.id)) { const w = waiters.get(m.id); waiters.delete(m.id); w(m); }
  }
});
child.stderr.on('data', () => {});
function rpc(method, params) {
  return new Promise((resolve, reject) => {
    const myid = ++id; waiters.set(myid, resolve);
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: myid, method, params }) + '\n');
    const tt = setTimeout(() => { if (waiters.has(myid)) { waiters.delete(myid); reject(new Error('timeout ' + method)); } }, 900000);
    tt.unref();
  });
}
function summarize(name, b) {
  const pick = (k) => (b && b[k] !== undefined ? `${k}=${JSON.stringify(b[k])}` : null);
  const keys = ['exit', 'verdict', 'hits', 'coverage', 'io', 'count', 'returned', 'live', 'dead', 'unknown',
    'instrument_validated', 'accepted', 'new_rx_regions', 'protect_changes', 'same_session', 'dm_cheap',
    'truncated', 'log', 'n', 'stopped', 'ms'];
  const parts = keys.map(pick).filter(Boolean);
  if (name === 'hv_threads' && b.threads) parts.push('threads=' + b.threads.length, 'cp=' + JSON.stringify(b.counterproof), 'pdata=' + JSON.stringify(b.pdata));
  if (name === 'hv_chain' && b.hops) parts.push('hops=' + b.hops.map((h) => `${h.va}/${h.readable}/${h.hex}`).join(' | '));
  if (name === 'hv_batch' && b.results) parts.push('items=' + b.results.map((r) => `${r.tool}:${r.verdict}`).join(','));
  if (name === 'hv_probes') parts.push('probe=' + b.probe + ' exit=' + b.exit, 'last=' + String(b.last).slice(0, 120));
  if (name === 'hv_offsets' && b.checks) parts.push('checks=' + b.checks.map((c) => `${c.name}:${c.verdict}`).join(','));
  return parts.join(' ');
}
(async () => {
  await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
  child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  for (const [name, a] of STEPS) {
    const t0 = Date.now();
    try {
      const r = await rpc('tools/call', { name, arguments: a });
      const b = JSON.parse(r.result.content[0].text);
      console.log(`${name.padEnd(12)} ${String(Date.now() - t0).padStart(7)}ms  ${summarize(name, b)}`);
    } catch (e) { console.log(`${name.padEnd(12)} ERRO ${e.message}`); }
  }
  child.stdin.end();
})().catch((e) => { console.error('ERRO ' + e.message); child.stdin.end(); process.exit(2); });