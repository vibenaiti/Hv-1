// mcpbench.js — v1.65: MEDE A EFICACIA DO hv2mcp por CENARIO (antes/depois).
//
// Regra: cada cenario devolve numeros medidos (ms, chamadas, chars, tokens~chars/4, writes de sondagem)
// e um veredito booleano. Nada aqui "estima" latencia: todas as chamadas passam pelo servidor MCP real
// (JSON-RPC por stdio), numa UNICA conexao — que e' o que o cliente faz.
//
// Uso:
//   node roblox/mcp/mcpbench.js --phase before|after --out C:/hv/hv2out/mcpbench-before.json
//   HV2MCP_SERVER=C:/hv/hv2mcp/server.js (default)
// Flags: --skip-needle (pula o cenario de varredura, ~4 s), --json (imprime so o JSON).
'use strict';
const { spawn } = require('node:child_process');
const fs = require('node:fs');

const SERVER = process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js';
const argv = process.argv.slice(2);
const flag = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? (argv[i + 1] && !argv[i + 1].startsWith('--') ? argv[i + 1] : true) : d; };
const PHASE = String(flag('--phase', 'after'));
const OUT = String(flag('--out', 'C:/hv/hv2out/mcpbench-' + PHASE + '.json'));
const SKIP_NEEDLE = argv.includes('--skip-needle');
const QUIET = argv.includes('--json');

function startServer(envExtra) {
  const child = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
    env: Object.assign({}, process.env, envExtra || {}) });
  const st = { child, buf: '', id: 0, waiters: new Map(), stderr: '' };
  child.stdout.on('data', (d) => {
    st.buf += d.toString();
    let i;
    while ((i = st.buf.indexOf('\n')) >= 0) {
      const line = st.buf.slice(0, i).trim(); st.buf = st.buf.slice(i + 1);
      if (!line.startsWith('{')) continue;
      let m; try { m = JSON.parse(line); } catch (e) { continue; }
      if (m.id !== undefined && st.waiters.has(m.id)) { const w = st.waiters.get(m.id); st.waiters.delete(m.id); w(m); }
    }
  });
  child.stderr.on('data', (d) => { st.stderr += d.toString(); });
  st.rpc = (method, params) => new Promise((resolve, reject) => {
    const myid = ++st.id; st.waiters.set(myid, resolve);
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: myid, method, params }) + '\n');
    const tt = setTimeout(() => { if (st.waiters.has(myid)) { st.waiters.delete(myid); reject(new Error('timeout ' + method)); } }, 900000);
    tt.unref();
  });
  st.init = async () => {
    await st.rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  };
  st.close = () => { try { child.stdin.end(); } catch (e) {} try { child.kill(); } catch (e) {} };
  return st;
}

function bodyOf(r) {
  try { return JSON.parse(r.result.content[0].text); } catch (e) { return { __parse_error: String(e && e.message), raw: r && r.result && r.result.content && r.result.content[0] && String(r.result.content[0].text).slice(0, 300) }; }
}

async function main() {
  const srv = startServer();
  await srv.init();
  const results = { phase: PHASE, server: SERVER, at: new Date().toISOString(), scenarios: {} };
  const call = async (name, a) => {
    const t0 = Date.now();
    const r = await srv.rpc('tools/call', { name, arguments: a || {} });
    const b = bodyOf(r);
    const text = JSON.stringify(b);
    return { ms: Date.now() - t0, body: b, chars: text.length, tokens_est: Math.round(text.length / 4) };
  };
  const sum = (xs) => xs.reduce((a, b) => a + b, 0);

  // ---------------- S1: dm 5x na MESMA conexao ----------------
  {
    const xs = [];
    for (let i = 0; i < 5; i++) xs.push(await call('hv_dm', {}));
    results.scenarios.dm = {
      calls: xs.length, ms: xs.map((x) => x.ms), ms_total: sum(xs.map((x) => x.ms)),
      ms_p50: xs.slice().sort((a, b) => a - b)[2].ms, chars: sum(xs.map((x) => x.chars)),
      tokens_est: sum(xs.map((x) => x.tokens_est)), ok: xs.every((x) => x.body && x.body.ok !== false),
      dm: xs[0].body && xs[0].body.datamodel, place_id: xs[0].body && xs[0].body.place_id,
    };
  }
  const dm = results.scenarios.dm.dm;
  const placeId = results.scenarios.dm.place_id;

  // ---------------- S2: batch com 3 mutacoes (dry-run por item) ----------------
  if (dm) {
    const items = [0, 1, 2].map((i) => ({ tool: 'hv_mem_write', args: { va: dm, hex: '0' + (i % 10), dry_run: true } }));
    if (PHASE === 'before') {
      const b0 = await call('hv_batch', { calls: items, budget_ms: 60000 });
      const singles = [];
      for (const it of items) singles.push(await call(it.tool, it.args));
      const calls = 1 + singles.length;
      const all = [b0].concat(singles);
      results.scenarios.batch_memwrite = {
        mode: 'refusal+individuais', calls, ms_total: sum(all.map((x) => x.ms)), chars: sum(all.map((x) => x.chars)),
        tokens_est: sum(all.map((x) => x.tokens_est)), batch_refused: (b0.body.failed || []).length > 0 || b0.body.exit !== 0,
        batch_errors: (b0.body.results || []).map((r) => r.error || null), singles_ok: singles.filter((x) => x.body && x.body.ok !== false).length,
        writes_sondagem: 0, applied: all.some((x) => x.body && x.body.applied === true),
      };
    } else {
      const b = await call('hv_batch', { calls: items, budget_ms: 60000 });
      results.scenarios.batch_memwrite = {
        mode: 'batch-unico', calls: 1, ms_total: b.ms, chars: b.chars, tokens_est: b.tokens_est,
        n: b.body.n, cap: b.body.cap, dropped: b.body.dropped, dry_run_all: (b.body.results || []).every((r) => r.dry_run === true),
        applied: (b.body.results || []).some((r) => r.applied === true), target_touched: (b.body.results || []).some((r) => r.target_touched === true),
        verdicts: (b.body.results || []).map((r) => r.verdict), writes_sondagem: 0,
      };
    }
    // cap: 65 itens invalidos (nao executam nada; mede o teto de 64)
    if (PHASE !== 'before') {
      const many = Array.from({ length: 65 }, () => ({ tool: 'hv_tool_inexistente_65', args: {} }));
      const bc = await call('hv_batch', { calls: many, budget_ms: 5000 });
      results.scenarios.batch_cap = { requested: 65, n: bc.body.n, cap: bc.body.cap, dropped: bc.body.dropped,
        ok: bc.body.n === 64 && bc.body.dropped === 1 && bc.body.cap === 64, ms: bc.ms };
    }
  }

  // ---------------- S3: resolvedor por oraculo ----------------
  if (dm && !SKIP_NEEDLE) {
    const r0 = await call('hv_read', { va: dm, n: 8 });
    const vf = r0.body && r0.body.hex;
    if (!vf) {
      results.scenarios.oracle = { ok: false, erro: 'sem vftable', got: r0.body };
    } else if (PHASE === 'before') {
      const n = await call('hv_needle', { pattern: vf, type: 'hex', max: 8, mem: 'private' });
      const slots = (n.body.slots || []).map((s) => s.va);
      const reads = [];
      const expected = String(placeId || '');
      for (const va of slots) {
        const at = '0x' + (BigInt(va) + 0x1a0n).toString(16).toUpperCase();
        const r = await call('hv_read', { va: at, n: 8 });
        reads.push(r);
      }
      const resolved = reads.map((r, i) => ({ va: slots[i], hex: (r.body && r.body.hex) || null }))
        .filter((x) => x.hex && BigInt('0x' + x.hex.match(/.{2}/g).reverse().join('')) === BigInt(expected));
      const calls = 1 + slots.length;
      results.scenarios.oracle = {
        mode: 'needle+read por candidato', calls, slots: slots.length, ms_total: n.ms + sum(reads.map((r) => r.ms)),
        chars: n.chars + sum(reads.map((r) => r.chars)), tokens_est: n.tokens_est + sum(reads.map((r) => r.tokens_est)),
        resolved: resolved.length, resolved_va: resolved[0] ? resolved[0].va : null, expected_va: dm,
        hit_expected: resolved.some((x) => x.va === dm), writes_sondagem: 0,
        needle_ms: n.ms, needle_truncated: !!n.body.truncated, needle_chars: n.chars,
      };
    } else {
      const n = await call('hv_needle', { pattern: vf, type: 'hex', max: 8, mem: 'private',
        oracle: 'place_id', oracle_hop: '+0x1a0', oracle_type: 'qword' });
      const o = n.body.oracle || {};
      results.scenarios.oracle = {
        mode: 'needle --oracle (1 chamada)', calls: 1, ms_total: n.ms, chars: n.chars, tokens_est: n.tokens_est,
        resolved: o.matched === undefined ? 0 : o.matched, resolved_va: o.va || null, expected_va: dm,
        hit_expected: String(o.va || '').toLowerCase() === String(dm).toLowerCase(),
        pre_hits: o.pre_hits, checked: o.checked, truncated_checks: o.truncated_checks,
        needle_ms: n.ms, needle_truncated: !!n.body.truncated, needle_chars: n.chars, error: n.body.error || null,
      };
    }
  }

  srv.close();

  // ---------------- S4: codigos distintos (servidor com falha forcada) ----------------
  // O hook HV2_DM_FORCE e' de TESTE (off por default). No servidor pre-v1.65 ele nao existe: o cenario
  // mede exatamente a CAPACIDADE de nomear a causa sem ler fonte.
  {
    const s2 = startServer({ HV2_DM_FORCE: 'chain_dead' });
    await s2.init();
    const t0 = Date.now();
    const r = await s2.rpc('tools/call', { name: 'hv_dm', arguments: {} });
    const b = bodyOf(r);
    s2.close();
    const codes = ['ERROR_DM_CACHE', 'ERROR_CHAIN_DEAD'].filter((c) => String(b.error || '').includes(c));
    results.scenarios.codes = {
      forced_env: 'chain_dead', ms: Date.now() - t0, codes_present: codes, error: b.error || null,
      has_error_field: typeof b.error === 'string' && b.error.length > 0, why: b.why || null, chars: JSON.stringify(b).length,
      turns_to_diagnose: codes.length ? 0 : 1,
    };
    const s3 = startServer({ HV2_DM_FORCE: 'cache_error' });
    await s3.init();
    const r3 = await s3.rpc('tools/call', { name: 'hv_dm', arguments: {} });
    const b3 = bodyOf(r3);
    s3.close();
    results.scenarios.codes_cache = {
      forced_env: 'cache_error', code: b3.error || null,
      has_error_field: typeof b3.error === 'string' && b3.error.length > 0, chars: JSON.stringify(b3).length,
    };
  }

  fs.mkdirSync(require('node:path').dirname(OUT), { recursive: true });
  fs.writeFileSync(OUT, JSON.stringify(results, null, 1));
  if (QUIET) console.log(JSON.stringify(results));
  else {
    console.log('BENCH ' + PHASE + ' -> ' + OUT);
    const s = results.scenarios;
    console.log('dm         calls=' + s.dm.calls + ' ms=' + JSON.stringify(s.dm.ms) + ' chars=' + s.dm.chars + ' tokens~=' + s.dm.tokens_est);
    if (s.batch_memwrite) console.log('batch      ' + s.batch_memwrite.mode + ' calls=' + s.batch_memwrite.calls + ' ms=' + s.batch_memwrite.ms_total + ' chars=' + s.batch_memwrite.chars + ' applied=' + s.batch_memwrite.applied);
    if (s.batch_cap) console.log('batch_cap  n=' + s.batch_cap.n + ' dropped=' + s.batch_cap.dropped + ' ok=' + s.batch_cap.ok);
    if (s.oracle) console.log('oracle     ' + s.oracle.mode + ' calls=' + s.oracle.calls + ' ms=' + s.oracle.ms_total + ' chars=' + s.oracle.chars + ' resolved=' + s.oracle.resolved + ' va=' + s.oracle.resolved_va + ' ok=' + s.oracle.hit_expected);
    console.log('codes      present=' + JSON.stringify(s.codes.codes_present) + ' error=' + s.codes.error + ' forced_ok=' + s.codes.has_error_field);
  }
  return results;
}

main().then(() => process.exit(0)).catch((e) => { console.error('BENCH-ERRO: ' + (e && e.stack || e)); process.exit(2); });