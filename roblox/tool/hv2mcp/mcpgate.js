// mcpgate.js — v1.55: gate do MCP (roda DENTRO do canonico, via verify-mcp.sh).
// Cada criterio de aceite da ordem v1.55 e' um check com numero medido; exit != 0 se qualquer um falhar.
// Uso: node mcpgate.js [--server C:/hv/hv2mcp/server.js]
'use strict';
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');

const args = process.argv.slice(2);
const si = args.indexOf('--server');
const SERVER = si >= 0 ? args[si + 1] : (process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js');
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const OUT = process.env.HV2OUT || 'C:\\hv\\hv2out';
const FIX = path.join(OUT, 'gate');
const LEDGER = process.env.HV2_LEDGER || 'C:/hv/hv-ledger.jsonl';

let P = 0, F = 0, S = 0;
function ck(name, got, want) {
  if (String(got) === String(want)) { P++; console.log(`PASS ${name} (${got})`); return true; }
  F++; console.log(`FAIL ${name} got=${got} want=${want}`); return false;
}
function sk(msg) { S++; console.log(`SKIP ${msg}`); }

const child = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
let buf = '', id = 0;
const waiters = new Map();
child.stdout.on('data', (d) => {
  buf += d.toString();
  let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
    if (!line.startsWith('{')) continue;
    let m; try { m = JSON.parse(line); } catch (e) { continue; }
    if (m.id !== undefined && waiters.has(m.id)) { const w = waiters.get(m.id); waiters.delete(m.id); w(m); }
  }
});
child.stderr.on('data', () => {});
function rpc(method, params, ms) {
  return new Promise((resolve, reject) => {
    const my = ++id; waiters.set(my, resolve);
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: my, method, params }) + '\n');
    const tt = setTimeout(() => { if (waiters.has(my)) { waiters.delete(my); reject(new Error('timeout ' + method)); } }, ms || 900000);
    tt.unref();
  });
}
async function call(name, a, ms) {
  const r = await rpc('tools/call', { name, arguments: a || {} }, ms);
  const txt = (r.result && r.result.content && r.result.content[0] && r.result.content[0].text) || '{}';
  try { return JSON.parse(txt); } catch (e) { return { __unparsed: txt }; }
}
// comparacao de deploy NORMALIZA line endings: o git converte LF->CRLF no checkout e o servidor implantado
// fica em LF — comparar bytes crus daria divergencia por artefato de checkout, nao por codigo diferente.
const sha = (p) => {
  try {
    const t = fs.readFileSync(p, 'utf8').split('\r\n').join('\n');
    return crypto.createHash('sha256').update(t).digest('hex');
  } catch (e) { return null; }
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
  child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  const list = (await rpc('tools/list', {})).result.tools;
  const names = list.map((t) => t.name);

  console.log('== deploy ==');
  const MODS = ['server.js', 'ledger.js', 'studio.js', 'doctor.js', 'selftest.js', 'mcpgate.js'];
  const difs = MODS.filter((f) => (sha(path.join(REPO, 'roblox/mcp', f)) || 'x') !== (sha(path.join(path.dirname(SERVER), f)) || 'y'));
  ck('modulos do repo == servidor implantado (sha256 dos 6)', difs.length === 0 ? 'iguais' : 'divergem: ' + difs.join(','), 'iguais');
  ck('server.js do repo == servidor implantado (sha8)', (sha(path.join(REPO, 'roblox/mcp/server.js')) || 'ausente').slice(0, 8),
    (sha(SERVER) || 'ausente').slice(0, 8));
  for (const n of ['hv_doctor', 'hv_route_ledger', 'hv_place_run', 'hv_place_clean', 'hv_listener', 'hv_ui_delta',
    'hv_verify', 'hv_release', 'hv_selftest', 'hv_where', 'hv_see', 'hv_look', 'hv_poke', 'hv_run', 'hv_grab', 'hv_ps']) {
    if (!names.includes(n)) { F++; console.log('FAIL tool ausente: ' + n); }
  }
  ck('tools/list >= 61', names.length >= 61, true);

  console.log('== D8 selftest (positivo + negativo por tool) ==');
  const st = await call('hv_selftest', { mode: 'schema' });
  ck('selftest ok', st.ok, true);
  ck('selftest: negativo por tool, sem falha', `${st.neg_ok}/${st.n_casos_negativos} fail=${(st.neg_fail || []).length}`, `${st.n_casos_negativos}/${st.n_casos_negativos} fail=0`);
  ck('selftest: tool sem caso negativo', (st.sem_caso_negativo || []).length, 0);
  ck('selftest: positivo (declarada+schema+handler) falhas', (st.pos_fail || []).length, 0);
  ck('selftest: n_casos >= n_tools', st.n_casos_negativos >= st.n_tools, true);

  console.log('== D1 ledger de rejeicao ==');
  const before = fs.existsSync(LEDGER) ? fs.readFileSync(LEDGER, 'utf8').split('\n').length : 0;
  const r1 = await call('hv_offsets', { op: 'refute', name: 'OFF_GATE_SEM_PROVA' });
  ck('(a) REFUTED sem prova recusa (LEDGER_SEM_PROVA, exit 5)', `${String(r1.error || '').split(':')[0]}/${r1.exit}`, 'LEDGER_SEM_PROVA/5');
  const after = fs.existsSync(LEDGER) ? fs.readFileSync(LEDGER, 'utf8').split('\n').length : 0;
  ck('(a) REFUTED sem prova NAO gravou linha no ledger', after - before, 0);

  const r2 = await call('hv_offsets', { op: 'refute', name: 'OFF_GATE_REFUTADO', proof: { n: 3, how: 'hv_valid tstring --plant em 3 candidatos', evidence: '0 fecharam a regra 0x0C e 0x10' } });
  ck('(a+) REFUTED COM prova grava', `${r2.ok}/${r2.state}`, 'true/REFUTED');
  const r3 = await call('hv_read', { va: 'OFF_GATE_REFUTADO', n: 8 });
  ck('(b) consumir offset REFUTED: erro nomeado', r3.error, 'ERROR_OFFSET_REFUTADO');
  ck('(b) consumir offset REFUTED: exit 3 (nunca 0)', r3.exit, 3);
  ck('(b) recusa anexa a prova', !!(r3.prova && r3.prova.n === 3 && r3.prova.evidence), true);
  ck('(b) alvo nao tocado', r3.target_touched, false);

  const fam = 'F_ACEITE_' + Date.now() % 100000;
  for (let k = 0; k < 3; k++) {
    await call('hv_offsets', { op: 'refute', name: `OFF_GATE_${fam}_${k}`, proof: { n: 1, how: 'tentativa de rota medida', evidence: `candidato ${k} nao fechou` } });
    await call('hv_route_ledger', { op: 'refute', family: fam, proof: { n: 1, how: 'tentativa de rota medida', evidence: `rodada ${k + 1} de 3 refutada` } });
  }
  const r4 = await call('hv_route_ledger', { op: 'attempt', family: fam });
  ck('(c) 4a tentativa de familia refutada aborta', r4.error, 'ERROR_NAO_HA_9A_CLASSE');
  ck('(c) 4a tentativa nao tocou o alvo', r4.target_touched, false);
  ck('(c) 4a tentativa cita as 3 refutacoes', r4.n_refutacoes >= 3, true);

  console.log('== D2 prova fresca ==');
  fs.mkdirSync(FIX, { recursive: true });
  const doc = await call('hv_doctor', {});
  const pid = (doc.cliente && doc.cliente.pid) || null;
  const snap = path.join(FIX, 'snap_gate.json');
  fs.writeFileSync(snap, '{"fake":"snapshot de fixture para exercitar o guard de idade"}');
  fs.writeFileSync(snap + '.proof.json', JSON.stringify({ pid, base: '0x0', build: 'fixture', ts: Date.now() - 10000, age_ms: 10000 }));
  const d1 = await call('hv_diff', { file: snap });
  const d2 = await call('hv_restore', { file: snap });
  ck('prova de 10 s recusada pela 1a tool (hv_diff)', d1.error, 'ERROR_PROVA_STALE');
  ck('prova de 10 s recusada pela 2a tool (hv_restore)', d2.error, 'ERROR_PROVA_STALE');
  ck('idade medida no erro', d1.age_ms >= 10000, true);
  const reco = await call('hv_offsets', { op: 'record', name: 'OFF_GATE_FRESCO', va: '0xDEADBEEF' });
  await sleep(120);
  const d3 = await call('hv_offsets', { op: 'check', names: 'OFF_GATE_FRESCO', max_age_ms: 50 });
  ck('prova stale recusada pela 3a tool (hv_offsets check)', d3.error, 'ERROR_PROVA_STALE');
  const fresh = await call('hv_offsets', { op: 'check', names: 'OFF_GATE_FRESCO', max_age_ms: 60000 });
  ck('prova fresca aceita (sem PROVA_STALE)', /PROVA_STALE/.test(JSON.stringify(fresh)), false);
  fs.writeFileSync(snap + '.proof.json', JSON.stringify({ pid: 999999, base: '0x0', build: 'fixture', ts: Date.now() }));
  const dead = await call('hv_diff', { file: snap });
  ck('pid morto -> erro nomeado (nunca "0 candidatos")', dead.error, 'ERROR_PID_MORTO');

  console.log('== D3 hv_doctor ==');
  ck('doctor: wall < 3000 ms', doc.wall_ms < 3000, true);
  const campos = ['pode_medir', 'cliente', 'canal', 'offsets_ok', 'listener', 'studio', 'tree_clean', 'proximo_passo'];
  ck('doctor: campos pedidos', campos.filter((k) => doc[k] !== undefined).length, campos.length);
  const { diagnose } = require(path.join(REPO, 'roblox/mcp/doctor.js'));
  const v = [
    diagnose({ cpid: null, studio_running: false }),
    diagnose({ cpid: null, studio_running: true }),
    diagnose({ cpid: 4242, pode_medir: false, place: 0, dmAddr: 0 }),
    diagnose({ cpid: 4242, pode_medir: true, place: 70436455086277, listener_ok: false }),
    diagnose({ cpid: 4242, pode_medir: true, place: 70436455086277, listener_ok: true, dirty: 2, listener_port: 8765 }),
  ];
  ck('doctor: 5 estados -> 5 diagnosticos DISTINTOS', new Set(v).size, 5);
  ck('doctor: estado "listener morto" nomeia o listener', /LISTENER/.test(v[3]), true);
  ck('doctor: estado "menu/loading" nomeia menu', /menu\/loading/.test(v[2]), true);

  console.log('== D4 listener / place_run / place_clean ==');
  const lst0 = await call('hv_listener', { op: 'health' });
  const h1 = await call('hv_listener', { op: 'start', life_s: 1800 });
  ck('listener start: health 200 em < 5 s', `${h1.health && h1.health.status}/${(h1.started_ms || 0) < 5000}`, '200/true');
  ck('listener start idempotente', (await call('hv_listener', { op: 'start', life_s: 1800 })).ja_rodando, true);
  const stop = await call('hv_listener', { op: 'stop' });
  ck('listener stop: porta fechada', stop.parado, true);
  const pr = await call('hv_place_run', { script: 'roblox/tool/baits/place_a_post.lua', wait_s: 2 });
  ck('place_run com listener morto: erro nomeado (nao events=0)', pr.error, 'ERROR_LISTENER_MORTO');
  ck('place_run com listener morto: nao tocou o alvo', pr.target_touched, false);
  await call('hv_listener', { op: 'start', life_s: 1800 });
  const clean = await call('hv_place_clean', { apply: false }, 240000);
  if (clean.studio === 'Edit') ck('place_clean lista leftovers (found_n medido)', typeof clean.found_n, 'number');
  else sk('place_clean: Studio fora de Edit (' + (clean.error || clean.studio) + ')');

  console.log('== D5 hv_ui_delta ==');
  const ud = await call('hv_ui_delta', { project: 'nao/existe.lua' }, 120000);
  ck('ui_delta: project ausente -> erro nomeado', ud.error, 'PROJECT_NAO_ENCONTRADO');
  ck('ui_delta: modo control existe no schema', list.find((t) => t.name === 'hv_ui_delta').inputSchema.properties.control !== undefined, true);

  console.log('== D6 hv_verify / hv_release ==');
  const ver = await call('hv_verify', { notes_only: true });
  ck('verify: NOTES derivada do ultimo release-notes (sem NOTES= na mao)', !!ver.notes, true);
  ck('verify: version.json == versao das notas', ver.versao_bate_com_notas, true);
  const rel0 = await call('hv_release', {});
  if (rel0.error === 'RELEASE_TREE_SUJA') {
    sk('release positivo: arvore suja nesta rodada (' + (rel0.n_arquivos || 0) + ' arquivos) — o canonico roda em arvore limpa');
  } else {
    ck('release: 5 binarios com sha256 real do disco', (rel0.binarios || []).filter((b) => b.sha256).length, 5);
  }
  const tmp = path.join(REPO, 'roblox', 'gate_sujo_para_release.txt');
  fs.writeFileSync(tmp, 'x');
  const rel1 = await call('hv_release', {});
  ck('release em arvore suja: recusa', rel1.error, 'RELEASE_TREE_SUJA');
  ck('release em arvore suja: cita o arquivo', JSON.stringify(rel1.arquivos || []).includes('gate_sujo_para_release.txt'), true);
  fs.rmSync(tmp, { force: true });

  console.log('== D7 aliases + batch ==');
  const w = await call('hv_where', {});
  ck('hv_where: sessao + dm + offsets em 1 chamada', !!(w.sess && w.dm && w.offsets), true);
  ck('hv_where: build medido', !!w.sess.build, true);
  const b = await call('hv_batch', { calls: [{ tool: 'hv_smap' }, { tool: 'hv_exec', args: { code: 'x' } }, { tool: 'hv_status' }], budget_ms: 30000 }, 180000);
  ck('batch: results[] com 3 itens (falha parcial nao aborta)', (b.results || []).length, 3);
  ck('batch: failed[] nomeia a tool proibida', (b.failed || []).includes('hv_exec'), true);
  ck('batch: veredito de lote com falha = sem_premissa', b.verdict, 'sem_premissa');

  console.log('== D1 check no repo: nenhum modulo referencia offset REFUTED da build viva ==');
  const ledgerLines = fs.existsSync(LEDGER) ? fs.readFileSync(LEDGER, 'utf8').split(/\r?\n/).filter(Boolean) : [];
  const live = (doc.cliente && doc.cliente.build) || 'desconhecida';
  const refNames = new Set();
  for (const l of ledgerLines) {
    try {
      const r = JSON.parse(l);
      // fixtures do proprio gate (prefixo OFF_GATE_) nao contam como referencia de modulo
      if (r.kind === 'offset' && r.state === 'REFUTED' && !String(r.name).startsWith('OFF_GATE_')
          && (r.build_hash === live || r.build_hash === '*')) refNames.add(r.name);
    } catch (e) { /* linha torta nao conta */ }
  }
  let hits = 0;
  const walk = (d) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      const p = path.join(d, e.name);
      if (e.isDirectory()) { if (!/node_modules|\.git|__pycache__/.test(e.name)) walk(p); continue; }
      if (!/\.(js|py|cpp|h|lua|luau|sh)$/.test(e.name)) continue;
      let txt = '';
      try { txt = fs.readFileSync(p, 'utf8'); } catch (e2) { continue; }
      for (const nm of refNames) if (txt.includes(nm)) { hits++; console.log('   ref: ' + nm + ' em ' + path.relative(REPO, p)); }
    }
  };
  walk(REPO);
  ck('scan nao e vacuo: offsets REFUTED reais na build viva', refNames.size >= 2, true);
  ck('modulos que referenciam offset REFUTED da build viva', hits, 0);

  child.stdin.end();
  console.log(`RESULTADO-MCP: ${P} PASS / ${F} FAIL / ${S} SKIP`);
  process.exit(F === 0 ? 0 : 1);
})().catch((e) => { console.error('ERRO ' + e.message); try { child.stdin.end(); } catch (x) {} process.exit(2); });