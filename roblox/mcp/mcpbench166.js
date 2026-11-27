// mcpbench166.js — v1.66: mede os riscos R1/R2/R4/R5 antes/depois (servidor real, JSON-RPC stdio).
// Uso: HV2MCP_SERVER=<server.js> node roblox/mcp/mcpbench166.js --out C:/hv/hv2out/v166/mcpbench-after.json
// Saida: {first_call, dm_chars, dm_compact, oracle_trunc, batch_policy}
'use strict';
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const SERVER = process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js';
const argv = process.argv.slice(2);
const flag = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? (argv[i + 1] && !argv[i + 1].startsWith('--') ? argv[i + 1] : true) : d; };
const OUT = String(flag('--out', 'C:/hv/hv2out/v166/mcpbench-after.json'));

function open() {
  const ch = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
  const st = { ch, buf: '', id: 0, wait: new Map() };
  ch.stdout.on('data', (d) => {
    st.buf += d.toString(); let i;
    while ((i = st.buf.indexOf('\n')) >= 0) {
      const line = st.buf.slice(0, i).trim(); st.buf = st.buf.slice(i + 1);
      if (!line.startsWith('{')) continue;
      let m; try { m = JSON.parse(line); } catch (e) { continue; }
      if (m.id !== undefined && st.wait.has(m.id)) { const f = st.wait.get(m.id); st.wait.delete(m.id); f(m); }
    }
  });
  ch.stderr.on('data', () => {});
  st.rpc = (method, params) => new Promise((res) => { const my = ++st.id; st.wait.set(my, res); ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: my, method, params }) + '\n'); });
  st.init = async () => {
    await st.rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
    ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  };
  st.call = async (name, a) => {
    const t = Date.now();
    const r = await st.rpc('tools/call', { name, arguments: a || {} });
    const ms = Date.now() - t;
    let b = null; try { b = JSON.parse(r.result.content[0].text); } catch (e) { b = { __parse_error: true }; }
    return { ms, chars: JSON.stringify(b).length, b };
  };
  st.close = () => { try { ch.stdin.end(); } catch (e) {} try { ch.kill(); } catch (e) {} };
  return st;
}

const median = (xs) => { const a = xs.slice().sort((x, y) => x - y); return a[Math.floor(a.length / 2)]; };

(async () => {
  const out = { at: new Date().toISOString(), server: SERVER, scenarios: {} };

  // R1: aquece o cache de sessao (1 chamada) e mede a PRIMEIRA chamada de 3 processos novos
  {
    const w = open(); await w.init(); await w.call('hv_dm', {}); w.close();
    const ms = [];
    for (let i = 0; i < 3; i++) { const s = open(); await s.init(); const r = await s.call('hv_dm', {}); ms.push(r.ms); s.close(); }
    out.scenarios.first_call = { ms, median_ms: median(ms), warm_session_cache: true };
  }

  // R2: chars por chamada (5x) + verbose
  {
    const s = open(); await s.init();
    const xs = [];
    for (let i = 0; i < 5; i++) xs.push(await s.call('hv_dm', {}));
    const v = await s.call('hv_dm', { verbose: true });
    s.close();
    out.scenarios.dm_chars = {
      calls: xs.length, chars: xs.map((x) => x.chars), chars_per_call: Math.round(xs.reduce((a, b) => a + b.chars, 0) / xs.length),
      tokens_est_per_call: Math.round(xs.reduce((a, b) => a + b.chars, 0) / xs.length / 4),
      cache_keys: Object.keys((xs[0] && xs[0].b && xs[0].b.cache) || {}),
      has_dm_cache: !!(xs[0] && xs[0].b && xs[0].b.dm_cache),
      has_age_kind: !!(xs[0] && xs[0].b && xs[0].b.age_kind),
      verbose_chars: v.chars, verbose_has_dm_cache: !!(v.b && v.b.dm_cache),
    };
  }

  let dm = null;
  { const s = open(); await s.init(); const d = await s.call('hv_dm', {}); dm = d.b && d.b.datamodel; s.close(); }

  // R4: truncamento do oraculo
  if (dm) {
    const s = open(); await s.init();
    const end = '0x' + (BigInt(dm) + 0x100n).toString(16).toUpperCase();
    const r = await s.call('hv_needle', { pattern: '0000000000000000', type: 'qword', start: dm, end, max: 100,
      oracle: 'datamodel', oracle_eq: '0', oracle_type: 'qword', oracle_max: 1 });
    s.close();
    out.scenarios.oracle_trunc = { warning: r.b && r.b.warning, destrava: r.b && r.b.destrava,
      checked: r.b && r.b.oracle && r.b.oracle.checked, truncated: r.b && r.b.oracle && r.b.oracle.truncated_checks };
  }

  // R5: politica por item antes do lote + dry_run_all
  if (dm) {
    const s = open(); await s.init();
    const r = await s.call('hv_batch', { calls: [{ tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: false, confirm: true } }],
      allow_confirm: true, dry_run_all: false });
    const d = await s.call('hv_batch', { calls: [{ tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: false, confirm: true } }], allow_confirm: true });
    s.close();
    const it = (r.b && r.b.results && r.b.results[0]) || {};
    const it2 = (d.b && d.b.results && d.b.results[0]) || {};
    out.scenarios.batch_policy = {
      error: r.b && r.b.error, dry_run_all: r.b && r.b.dry_run_all,
      preflight_policy: r.b && r.b.preflight && r.b.preflight.policy,
      item_code: it.code || null, item_preflight: it.preflight === true, item_applied: it.applied === true,
      default_dry_run_all: d.b && d.b.dry_run_all, default_item_dry_run: it2.dry_run === true,
      default_item_applied: it2.applied === true,
    };
  }

  fs.mkdirSync(path.dirname(OUT), { recursive: true });
  fs.writeFileSync(OUT, JSON.stringify(out, null, 1));
  console.log('BENCH166 -> ' + OUT);
  const s = out.scenarios;
  console.log('first_call ms=' + JSON.stringify(s.first_call.ms) + ' median=' + s.first_call.median_ms);
  console.log('dm_chars per=' + s.dm_chars.chars_per_call + ' cache_keys=' + JSON.stringify(s.dm_chars.cache_keys) + ' dm_cache=' + s.dm_chars.has_dm_cache + ' age_kind=' + s.dm_chars.has_age_kind);
  if (s.oracle_trunc) console.log('oracle_trunc warning=' + s.oracle_trunc.warning + ' checked=' + s.oracle_trunc.checked + ' truncated=' + s.oracle_trunc.truncated);
  if (s.batch_policy) console.log('batch_policy code=' + s.batch_policy.item_code + ' denied=' + JSON.stringify(s.batch_policy.preflight_policy) + ' default_dry=' + s.batch_policy.default_item_dry_run);
})().catch((e) => { console.error('BENCH166-ERRO ' + (e && e.stack || e)); process.exit(2); });