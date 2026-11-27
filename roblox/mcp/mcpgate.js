// mcpgate.js — v1.60 E1: gate do MCP (roda DENTRO do canonico, via verify-mcp.sh).
//
// Cada criterio de aceite e' um check com numero medido; exit != 0 se qualquer um falhar.
// v1.60 E1 acrescenta: deploy pelo MANIFESTO completo (nao lista de 6), prova BINDADA ao alvo,
// doctor com seguranca/veredito, hv_crash_analyze estruturado, listener com dead_for_ms, telemetria.
//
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
const MCPDIR = path.join(REPO, 'roblox/mcp');
const OUT = process.env.HV2OUT || 'C:\\hv\\hv2out';
const FIX = path.join(OUT, 'gate');
const LEDGER = process.env.HV2_LEDGER || 'C:/hv/hv-ledger.jsonl';
const TELEMETRY = process.env.HV2_TELEMETRY || 'C:/hv/hv2mcp-telemetry.jsonl';
const { spawnSync } = require('node:child_process');
const MAN = require(path.join(MCPDIR, 'manifest.js'));
const TG = require(path.join(MCPDIR, 'target.js'));
const LK = require(path.join(MCPDIR, 'locks.js'));

let P = 0, F = 0, S = 0;
const GATE_T0 = Date.now();   // registros do ledger produzidos NESTA rodada (append-only: o historico nao muda)
function ck(name, got, want) {
  if (String(got) === String(want)) { P++; console.log(`PASS ${name} (${got})`); return true; }
  F++; console.log(`FAIL ${name} got=${got} want=${want}`); return false;
}
function sk(msg) { S++; console.log(`SKIP ${msg}`); }

// O gate roda o servidor em BENCH: e' a bancada (mutacao real de listener/place/release liberada).
// Os casos que precisam de LAB passam mode:'lab' explicito na chamada.
const child = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
  env: Object.assign({}, process.env, { HV2_MODE: 'bench' }) });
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

// fixture de prova ASSINADA (mesma chave do servidor) para exercitar o binding sem inventar formato
function proofOf(components, ts) {
  const T = TG.deriveTarget(components);
  const p = { target_id: T.target_id, target_hash: T.target_hash, pid: components.pid, base: components.base, build: components.build,
    boot_id: components.boot_id, exe_sha256: components.exe_sha256, session_id: components.session_id, ts,
    target_bound: true, boot_bound: true, exe_bound: true };
  p.signature = TG.signProof(p);
  return Object.assign(p, { _target: T });
}

(async () => {
  await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
  child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  const list = (await rpc('tools/list', {})).result.tools;
  const names = list.map((t) => t.name);
  const schemaOf = (n) => (list.find((t) => t.name === n) || {}).inputSchema || { properties: {} };

  console.log('== deploy: MANIFESTO completo (nao lista fixa) ==');
  const man = MAN.readManifest(MCPDIR);
  const diskJs = MAN.jsFiles(MCPDIR);
  const depDir = path.dirname(SERVER);
  ck('mcp.manifest.json existe', !!man, true);
  ck('manifesto cobre TODO .js do diretorio', `${man ? man.count : 0}/${diskJs.length}`, `${diskJs.length}/${diskJs.length}`);
  ck('manifesto sem modulo fora (.js no dir sem entrada)', (man ? diskJs.filter((f) => !man.files.some((x) => x.path === f)) : diskJs).length, 0);
  const repoCheck = MAN.check({ dir: MCPDIR });
  ck('manifesto x repo: hash de todos os modulos', repoCheck.ok ? 'ok' : (repoCheck.errors[0] || {}).code, 'ok');
  const depCheck = MAN.check({ dir: MCPDIR, deployed: depDir });
  ck('deploy == manifesto (todos os ' + diskJs.length + ' modulos, hash LF)', depCheck.ok ? 'ok' : (depCheck.errors[0] || {}).code + ':' + (depCheck.errors[0] || {}).path, 'ok');
  ck('deploy sem .js extra', depCheck.checks.n_deployed, diskJs.length);
  ck('server.js do repo == servidor implantado (sha8)', (sha(path.join(MCPDIR, 'server.js')) || 'ausente').slice(0, 8),
    (sha(SERVER) || 'ausente').slice(0, 8));
  // a tool hv_manifest faz a MESMA checagem por dentro do servidor (e emite manifest_verify na telemetria)
  const hm = await call('hv_manifest', { op: 'check' });
  ck('hv_manifest op=check dentro do servidor: ok', hm.ok, true);
  ck('hv_manifest op=check: cobre todos os modulos', String(hm.checks && hm.checks.n_manifest), String(diskJs.length));
  for (const n of ['hv_doctor', 'hv_route_ledger', 'hv_place_run', 'hv_place_clean', 'hv_listener', 'hv_ui_delta',
    'hv_verify', 'hv_release', 'hv_selftest', 'hv_where', 'hv_see', 'hv_look', 'hv_poke', 'hv_run', 'hv_grab', 'hv_ps',
    'hv_target', 'hv_crash_analyze', 'hv_listener_restart', 'hv_manifest', 'hv_telemetry',
    'hv_bench_target', 'hv_bench_scenario', 'hv_bench_run', 'hv_bench_report']) {
    if (!names.includes(n)) { F++; console.log('FAIL tool ausente: ' + n); }
  }
  ck('tools/list >= 75 (E4: +4 de bancada)', names.length >= 75, true);
  ck('toda tool declara target_id no schema', list.filter((t) => !(t.inputSchema.properties || {}).target_id).length, 0);

  // negativo do manifesto: modulo novo e hash divergente (fixtures em temp dir)
  const tmpMan = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'hv2gate-'));
  try {
    for (const f of diskJs) fs.copyFileSync(path.join(MCPDIR, f), path.join(tmpMan, f));
    MAN.write(tmpMan);
    fs.writeFileSync(path.join(tmpMan, 'modulo_novo_nao_versionado.js'), "'use strict';\n");
    const c1 = MAN.check({ dir: tmpMan });
    ck('manifesto detecta modulo novo nao versionado', (c1.errors.find((e) => e.code === 'MODULO_FORA_DO_MANIFESTO') || {}).path, 'modulo_novo_nao_versionado.js');
    fs.rmSync(path.join(tmpMan, 'modulo_novo_nao_versionado.js'), { force: true });
    fs.appendFileSync(path.join(tmpMan, 'ledger.js'), '\n// hash diverge\n');
    const c2 = MAN.check({ dir: tmpMan });
    ck('manifesto detecta hash divergente', (c2.errors.find((e) => e.code === 'MANIFESTO_HASH_DIVERGE') || {}).path, 'ledger.js');
  } finally { fs.rmSync(tmpMan, { recursive: true, force: true }); }

  console.log('== D8 selftest (positivo + negativo por tool + STAGE1) ==');
  const st = await call('hv_selftest', { run_mode: 'schema' }, 600000);
  ck('selftest ok', st.ok, true);
  ck('selftest: negativo por tool, sem falha', `${st.neg_ok}/${st.n_casos_negativos} fail=${(st.neg_fail || []).length}`, `${st.n_casos_negativos}/${st.n_casos_negativos} fail=0`);
  ck('selftest: tool sem caso negativo', (st.sem_caso_negativo || []).length, 0);
  ck('selftest: positivo (declarada+schema+handler) falhas', (st.pos_fail || []).length, 0);
  ck('selftest: stage1 ok', st.stage1 && st.stage1.ok, true);
  ck('selftest: stage1 >= 11 casos (10 obrigatorios + controles)', (st.stage1 && st.stage1.n) >= 11, true);
  ck('selftest: stage1 falhas', ((st.stage1 && st.stage1.fail) || []).length, 0);
  ck('selftest: stage2 ok (execucao segura)', st.stage2 && st.stage2.ok, true);
  ck('selftest: stage2 >= 15 casos obrigatorios', (st.stage2 && st.stage2.n) >= 15, true);
  ck('selftest: stage2 falhas', ((st.stage2 && st.stage2.fail) || []).length, 0);
  ck('selftest: stage2 sem skip (alvo + fixture vivos)', ((st.stage2 && st.stage2.skipped) || []).length, 0);
  ck('selftest: stage3 ok (experimento/gate/surface)', st.stage3 && st.stage3.ok, true);
  ck('selftest: stage3 >= 18 casos obrigatorios', (st.stage3 && st.stage3.n) >= 18, true);
  ck('selftest: stage3 falhas', ((st.stage3 && st.stage3.fail) || []).length, 0);
  ck('selftest: stage3 sem skip', ((st.stage3 && st.stage3.skipped) || []).length, 0);
  ck('selftest: stage4 ok (bancada)', st.stage4 && st.stage4.ok, true);
  ck('selftest: stage4 >= 16 casos obrigatorios', (st.stage4 && st.stage4.n) >= 16, true);
  ck('selftest: stage4 falhas', ((st.stage4 && st.stage4.fail) || []).length, 0);
  // v1.65: eficacia dos 4 itens de alta prioridade (dm ancorado, lote com escrita, oraculo, codigos)
  ck('selftest: stage5 ok (eficacia v1.65)', st.stage5 && st.stage5.ok, true);
  ck('selftest: stage5 cobre >= 12 casos', (st.stage5 && st.stage5.n) >= 12, true);
  ck('selftest: stage5 falhas', ((st.stage5 && st.stage5.fail) || []).length, 0);
  ck('selftest: stage4 sem skip', ((st.stage4 && st.stage4.skipped) || []).length, 0);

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

  console.log('== D2 prova BINDADA ao alvo (E1) ==');
  fs.mkdirSync(FIX, { recursive: true });
  const doc = await call('hv_doctor', {}, 120000);
  const tgt = await call('hv_target', {});
  const components = (tgt && tgt.components) || null;
  const hasTarget = !!(components && components.pid && components.boot_id && components.exe_sha256);
  ck('hv_target: target_id no formato tgt_<sha256 truncado>', /^tgt_[0-9a-f]{24}$/.test(String(tgt.target_id || '')), true);
  ck('hv_target: identidade completa (machine+boot+pid+base+build+exe+sid)', tgt.identity_complete, true);
  ck('hv_target: prova devolvida ja vinculada', !!(tgt.proof && tgt.proof.target_id === tgt.target_id && tgt.proof.signature), true);
  const snap = path.join(FIX, 'snap_gate.json');
  fs.writeFileSync(snap, '{"fake":"snapshot de fixture para exercitar o guard de idade"}');

  if (hasTarget) {
    // 1) prova SEM target_id (formato v1.55) -> ERROR_PROVA_SEM_TARGET
    fs.writeFileSync(snap + '.proof.json', JSON.stringify({ pid: components.pid, base: components.base, build: components.build, ts: Date.now(), age_ms: 0 }));
    const d0 = await call('hv_diff', { file: snap });
    ck('prova sem target_id recusada (E1)', d0.error, 'ERROR_PROVA_SEM_TARGET');

    // 2) prova assinada e BINDADA ao alvo, mas de 10 s atras -> ERROR_PROVA_STALE
    const old = proofOf(components, Date.now() - 10000);
    delete old._target;
    fs.writeFileSync(snap + '.proof.json', JSON.stringify(old));
    const d1 = await call('hv_diff', { file: snap });
    ck('prova de 10 s (assinada, mesmo alvo) recusada por idade', d1.error, 'ERROR_PROVA_STALE');
    ck('idade medida no erro', d1.age_ms >= 10000, true);

    // 3) prova assinada para OUTRO pid -> ERROR_TARGET_MISMATCH
    const other = proofOf(Object.assign({}, components, { pid: components.pid + 4242 }), Date.now());
    delete other._target;
    fs.writeFileSync(snap + '.proof.json', JSON.stringify(other));
    const d2 = await call('hv_diff', { file: snap });
    ck('prova de outro PID recusada como mismatch de alvo', d2.error, 'ERROR_TARGET_MISMATCH');
    ck('mismatch cita o campo pid', (d2.diffs || []).some((x) => x.field === 'pid'), true);
    ck('mismatch nao tocou o alvo', d2.target_touched, false);

    // 4) prova do alvo com pid ADULTERADO (sem reassinar) -> assinatura invalida
    const tam = proofOf(components, Date.now());
    delete tam._target;
    tam.pid = components.pid + 1;
    fs.writeFileSync(snap + '.proof.json', JSON.stringify(tam));
    const d3 = await call('hv_diff', { file: snap });
    ck('prova adulterada recusada pela assinatura', d3.error, 'ERROR_PROVA_ASSINATURA_INVALIDA');

    // 5) prova fresca e correta: o guard NAO pode recusar por prova
    const good = proofOf(components, Date.now());
    delete good._target;
    fs.writeFileSync(snap + '.proof.json', JSON.stringify(good));
    const d4 = await call('hv_diff', { file: snap });
    ck('prova fresca e vinculada passa pelo guard (erro nao e de prova)', /PROVA|TARGET|ASSINATURA/.test(String(d4.error || '')), false);

    // 6) target_id divergente na tool -> ERROR_TARGET_MISMATCH antes de tocar
    const m1 = await call('hv_smap', { target_id: 'tgt_000000000000000000000000' });
    ck('target_id divergente na tool: ERROR_TARGET_MISMATCH', m1.error, 'ERROR_TARGET_MISMATCH');
    ck('target_id divergente nao toca o alvo', m1.target_touched, false);
    const m2 = await call('hv_smap', { target_id: tgt.target_id });
    ck('target_id correto passa', m2.error === undefined || !/TARGET/.test(String(m2.error)), true);
    ck('toda resposta traz target_id', m2.target_id, tgt.target_id);
  } else {
    sk('prova binding: sem alvo vivo (components=' + JSON.stringify(components) + ') — os 6 casos exigem cliente aberto');
  }

  const tgtAbs = await call('hv_where', {});
  ck('hv_where: target_id presente', /^tgt_/.test(String(tgtAbs.target_id || '')), hasTarget);
  ck('hv_where: target_present coerente', tgtAbs.target_present, hasTarget);

  const reco = await call('hv_offsets', { op: 'record', name: 'OFF_GATE_FRESCO', va: '0xDEADBEEF' });
  await sleep(120);
  const d5 = await call('hv_offsets', { op: 'check', names: 'OFF_GATE_FRESCO', max_age_ms: 50 });
  ck('registro stale recusado pela 3a tool (hv_offsets check)', d5.error, 'ERROR_PROVA_STALE');
  const fresh = await call('hv_offsets', { op: 'check', names: 'OFF_GATE_FRESCO', max_age_ms: 60000 });
  ck('registro fresco aceito (sem PROVA_STALE)', /PROVA_STALE/.test(JSON.stringify(fresh)), false);

  console.log('== D3 hv_doctor: seguranca + veredito de 4 estados ==');
  ck('doctor: wall < 3000 ms', doc.wall_ms < 3000, true);
  const campos = ['pode_medir', 'cliente', 'canal', 'offsets_ok', 'listener', 'studio', 'tree_clean', 'proximo_passo', 'security', 'actions', 'warnings', 'verdict'];
  ck('doctor: campos pedidos', campos.filter((k) => doc[k] !== undefined).length, campos.length);
  ck('doctor: verdict em {ok,degraded,blocked,unknown}', ['ok', 'degraded', 'blocked', 'unknown'].includes(doc.verdict), true);
  const nb = (doc.security && doc.security.bugchecks && doc.security.bugchecks.n_recent) || 0;
  if (nb > 0) ck('doctor: bugcheck recente (' + nb + ') IMPEDE ok', doc.verdict !== 'ok', true);
  else sk('doctor: sem bugcheck recente nesta maquina (regra coberta pelo stage1)');
  if (doc.cliente.pid) ck('doctor: cliente aberto nao retorna unknown', doc.verdict !== 'unknown', true);
  const secFields = ['hvci', 'kdnet', 'mitigations', 'drivers', 'bugchecks', 'minidumps', 'active_suites', 'listener', 'locks', 'boot'];
  ck('doctor.security: campos coletados', secFields.filter((k) => doc.security && doc.security[k] !== undefined).length, secFields.length);
  ck('doctor.security: cada campo com source/captured_at/freshness',
    secFields.filter((k) => { const f = doc.security[k] || {}; return f.source && f.captured_at && f.freshness; }).length, secFields.length);
  ck('doctor.security.boot: boot_id medido', /^boot_/.test(String(doc.security.boot.id || '')), true);
  ck('doctor.security.bugchecks: ok quando o log foi lido', doc.security.bugchecks.ok, true);
  ck('doctor.security.drivers: n_running medido', typeof doc.security.drivers.n_running, 'number');
  ck('doctor.security.mitigations: DEP/ASLR lidos do processo alvo', !!(doc.security.mitigations.ok && doc.security.mitigations.summary), !!doc.cliente.pid);
  ck('doctor.listener: ciclo de vida exposto', ['running', 'dead', 'starting', 'unknown'].includes(doc.listener.state), true);
  ck('doctor.listener: ttl + restart_command', !!(doc.listener.ttl_ms && doc.listener.restart_command), true);
  ck('doctor.studio: freshness exposta (nunca "estado atual" sem prova)', ['fresh', 'stale', 'expired', 'unknown'].includes(doc.studio.mode_freshness), true);
  ck('doctor.studio: mode_is_current booleano', typeof doc.studio.mode_is_current, 'boolean');
  ck('doctor.offsets_ok.build_state em {measured,unmeasured,invalid,unknown}',
    ['measured', 'unmeasured', 'invalid', 'unknown'].includes(doc.offsets_ok.build_state), true);
  ck('doctor.actions: 4 acoes com estado', ['memory_read', 'memory_write', 'inject', 'place_run'].filter((k) => doc.actions && ['ok', 'degraded', 'blocked', 'unknown'].includes(doc.actions[k].state)).length, 4);

  const { diagnose } = require(path.join(MCPDIR, 'doctor.js'));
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
  const pr = await call('hv_place_run', { script: 'roblox/tool/baits/place_a_post.lua', wait_s: 2, dry_run: false });
  ck('place_run com listener morto: erro nomeado (nao events=0)', pr.error, 'POLICY_LISTENER_MORTO');
  ck('place_run com listener morto: nao tocou o alvo', pr.target_touched, false);
  // E1: doctor COM listener morto informa ha' quanto tempo
  const docDead = await call('hv_doctor', {}, 120000);
  ck('doctor com listener morto: state=dead', docDead.listener.state, 'dead');
  ck("doctor com listener morto: dead_for_ms e' numero", typeof docDead.listener.dead_for_ms, 'number');
  ck('doctor com listener morto: veredito NUNCA ok', docDead.verdict !== 'ok', true);
  ck('doctor com listener morto: restart_allowed=true e comando explicito',
    `${docDead.listener.restart_allowed}/${docDead.listener.restart_command}`, 'true/hv_listener --restart');
  ck('place_run morto: erro cita dead_for_ms/restart', !!(pr.listener && (pr.listener.dead_for_ms !== undefined || pr.listener.restart_command)), true);
  const rst = await call('hv_listener_restart', {}, 120000);
  ck('hv_listener_restart: sobe e responde', `${rst.restarted}/${rst.health && rst.health.status}`, 'true/200');
  await call('hv_listener', { op: 'start', life_s: 1800 });
  const clean = await call('hv_place_clean', { apply: false }, 240000);
  if (clean.studio === 'Edit') ck('place_clean lista leftovers (found_n medido)', typeof clean.found_n, 'number');
  else sk('place_clean: Studio fora de Edit (' + (clean.error || clean.studio) + ')');

  console.log('== D5 hv_ui_delta ==');
  const ud = await call('hv_ui_delta', { project: 'nao/existe.lua' }, 120000);
  ck('ui_delta: project ausente -> erro nomeado', ud.error, 'PROJECT_NAO_ENCONTRADO');
  ck('ui_delta: modo control existe no schema', schemaOf('hv_ui_delta').properties.control !== undefined, true);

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

  console.log('== E2 politica de execucao (contrato + dry-run + locks) ==');
  const polList = await call('hv_policy', { op: 'list' });
  // E4: hv_bench_exec e' declaracao INTERNA (executor de cenario, disparado por hv_bench_run) — por isso +1
  ck('hv_policy: contrato cobre TODAS as tools (+1 interna de bancada)', polList.n_tools, names.length + 1);
  ck('hv_policy: interna de bancada declarada', (polList.tools || []).some((t) => t.tool === 'hv_bench_exec' && t.risk === 'mutate'), true);
  const noDecl = names.filter((n) => !(polList.tools || []).some((t) => t.tool === n));
  ck('politica: tool sem declaracao', noDecl.length, 0);
  const polRisks = [...new Set((polList.tools || []).map((t) => t.risk))].sort();
  ck('politica: niveis de risco usados', polRisks.join(','), 'inject,mutate,observe,read,release');
  ck('politica: taxonomia declara os 6 niveis', (polList.risk_levels || []).length, 6);
  ck('politica: modo resolvido com fonte auditavel', !!(polList.resolved && polList.resolved.mode && polList.resolved.source), true);
  const mwDecl = (polList.tools || []).find((t) => t.tool === 'hv_mem_write') || {};
  ck('hv_mem_write: risk/modes/dry_run/rollback', `${mwDecl.risk}/${(mwDecl.modes || []).join('|')}/${mwDecl.default_dry_run}/${mwDecl.rollback}`,
    'mutate/lab|bench/true/hv_mem_undo');
  ck('hv_mem_write: requires backup + undo_token', ['backup', 'undo_token'].filter((r) => (mwDecl.requires || []).includes(r)).length, 2);
  ck('hv_mem_write: rate limit 10/min por alvo', mwDecl.rate_limit && mwDecl.rate_limit.per_target_per_minute, 10);
  ck('hv_mem_write: lock por target', mwDecl.lock, 'target');
  const injDecl = (polList.tools || []).find((t) => t.tool === 'hv_inject') || {};
  ck('hv_inject: modos (bench only) + irreversivel declarado', `${(injDecl.modes || []).join('|')}/${injDecl.reversible}`, 'bench/false');
  // locks obrigatorios por RECURSO (target/build/ledger/listener/manifest/driver) — funcao pura do modulo
  const POLM = require(path.join(MCPDIR, 'policy.js'));
  const lockOf = (t, args) => POLM.lockResourceFor(t, POLM.riskOf(t, args || {}) || 'read', 'TGT', args || {});
  ck('locks: build para build/canon/release/verify',
    ['hv_build', 'hv_canon', 'hv_release', 'hv_verify'].map((t) => lockOf(t)).join(','), 'build,build,build,build');
  ck('locks: listener para place_run/ui_delta/place_clean/listener_restart',
    ['hv_place_run', 'hv_ui_delta', 'hv_place_clean', 'hv_listener_restart'].map((t) => lockOf(t)).join(','), 'listener,listener,listener,listener');
  ck('locks: ledger para offsets/route_ledger',
    ['hv_offsets', 'hv_route_ledger'].map((t) => lockOf(t)).join(','), 'ledger,ledger');
  ck('locks: manifest para hv_manifest', lockOf('hv_manifest'), 'manifest');
  ck('locks: target:<id> para mutacao de alvo',
    ['hv_mem_write', 'hv_inject', 'hv_restore', 'hv_write'].map((t) => lockOf(t, {})).join(','), 'target:TGT,target:TGT,target:TGT,target:TGT');
  ck('locks: undo por token (nao por alvo)', lockOf('hv_mem_undo', { id: 'tok1' }), 'undo:tok1');
  ck('taxonomia: risco driver declarado e sem tool hoje', POLM.RISK_LEVELS.includes('driver') && POLM.describeAll().filter((t) => t.risk === 'driver').length, 0);
  // rate limits por tool/alvo (declarados)
  const rlOf = (t) => ((polList.tools || []).find((x) => x.tool === t) || {}).rate_limit || {};
  ck('rate: mem_write 10/min por alvo', rlOf('hv_mem_write').per_target_per_minute, 10);
  ck('rate: inject 3/min por alvo', rlOf('hv_inject').per_target_per_minute, 3);
  ck('rate: place_run 5/min por listener', rlOf('hv_place_run').per_listener_per_minute, 5);
  ck('rate: leitura tem limite (nao e ilimitado)', rlOf('hv_read').per_minute > 0, true);

  const pbase = (tgt.components || {}).base;
  const pva = pbase ? '0x' + (BigInt(pbase) + 0x1000n).toString(16).toUpperCase() : null;
  if (pva) {
    const dr = await call('hv_mem_write', { va: pva, hex: '90' });
    ck('lab: hv_mem_write devolve PLANO (dry_run=true)', dr.dry_run, true);
    ck('lab: plano nao aplica nem toca o alvo', `${dr.applied === true}/${dr.target_touched}`, 'false/false');
    ck('lab: dry-run NAO criou backup', dr.backup_created, false);
    ck('lab: plano validado pelo binario (before/after/protect)', dr.plan_valid, true);
    ck('lab: plano traz policy.audit_ref', !!(dr.policy && dr.policy.audit_ref), true);
    const drReal = await call('hv_mem_write', { va: pva, hex: '90', dry_run: false, mode: 'lab' });
    ck('lab: execucao real negada (POLICY_DRY_RUN_REQUIRED)', drReal.error, 'POLICY_DRY_RUN_REQUIRED');
    ck('lab: negacao auditavel (audit_ref + policy_version)', `${!!drReal.audit_ref}/${drReal.policy_version}`, 'true/1');
    const drProd = await call('hv_mem_write', { va: pva, hex: '90', mode: 'production' });
    ck('production: mutacao negada (POLICY_MODE_FORBIDDEN)', drProd.error, 'POLICY_MODE_FORBIDDEN');
    const injLab = await call('hv_inject', { dll: 'x.dll', mode: 'lab' });
    ck('lab: inject negado por modo (inject so roda em bench)', injLab.error, 'POLICY_MODE_FORBIDDEN');
    const tickLab = await call('hv_tick', { ms: 100, mode: 'lab' });
    ck('lab: tool sem dry-run nativo negada (POLICY_DRY_RUN_REQUIRED)', tickLab.error, 'POLICY_DRY_RUN_REQUIRED');
    const injBench = await call('hv_inject', { dll: 'x.dll', mode: 'bench' });
    ck('bench: inject sem irreversible_ack -> require_approval', injBench.error, 'POLICY_APPROVAL_REQUIRED');
    ck('bench: decisao require_approval + verdict', `${injBench.decision}/${injBench.verdict}`, 'require_approval/requer_aprovacao');
    ck('bench: negacao NAO tocou o alvo', injBench.target_touched, false);
    const ex = await call('hv_policy', { op: 'explain', tool: 'hv_mem_write', args: { va: pva, hex: '90', dry_run: false }, mode: 'bench' });
    ck('hv_policy explain: nao executa (executed/simulated)', `${ex.executed}/${ex.simulated}`, 'false/true');
    ck('hv_policy explain: devolve decisao simulada', ['allow', 'deny', 'dry_run', 'require_approval'].includes(ex.decision), true);
    ck('hv_policy explain: target_touched=false', ex.target_touched, false);
    ck('hv_policy explain: registra risk/target_kind/dry_run/target_touched', ['risk', 'target_kind', 'dry_run', 'target_touched'].every((k) => k in ex), true);
  } else {
    sk('politica: sem alvo vivo para os casos de dry-run/explain');
  }

  // locks cross-process: o gate adquire, o servidor recusa liberar de outro owner
  const lres = 'target:' + (tgt.target_id || 'sem-alvo');
  const lk1 = LK.acquire(lres, { owner: 'gate_owner', ttl_ms: 5000, meta: { tool: 'mcpgate' } });
  ck('lock: acquire no processo do gate (cross-process)', lk1.ok, true);
  const lkList = await call('hv_locks', { op: 'list' });
  ck('hv_locks list: ve o lock do gate', (lkList.locks || []).filter((l) => l.resource === lres && l.owner === 'gate_owner').length, 1);
  ck('hv_locks list: expoe TTL/remaining/owner_alive', (lkList.locks || []).filter((l) => l.resource === lres && l.ttl_ms > 0 && l.remaining_ms >= 0 && l.owner_alive === true).length, 1);
  const lkBad = await call('hv_locks', { op: 'release', resource: lres, owner: 'outro_owner' });
  ck('hv_locks release de OUTRO owner: LOCK_OWNER_MISMATCH', lkBad.error, 'LOCK_OWNER_MISMATCH');
  const lkStill = await call('hv_locks', { op: 'list' });
  ck('hv_locks: lock continua apos negativa', (lkStill.locks || []).filter((l) => l.resource === lres).length, 1);
  const lkOk = await call('hv_locks', { op: 'release', resource: lres, owner: 'gate_owner' });
  ck('hv_locks release do dono: libera', lkOk.ok, true);
  LK.release(lres, 'gate_owner');
  const ql = await call('hv_policy', { op: 'quarantine_list' });
  ck('hv_policy quarantine_list: responde com estado', typeof ql.active, 'number');

  // side effects no ledger: hashes reais so' quando ha bytes (nunca sha256 de buffer vazio)
  const seRecs = (fs.existsSync(LEDGER) ? fs.readFileSync(LEDGER, 'utf8').split(/\r?\n/).filter(Boolean) : [])
    .map((l) => { try { return JSON.parse(l); } catch (e) { return null; } })
    .filter((r) => r && r.kind === 'side_effect' && Number(r.ts) >= GATE_T0 && r.fixture !== true);
  const EMPTY_SHA = 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855';
  ck('side_effect: existe no ledger', seRecs.length > 0, true);
  ck('side_effect: sem bytes -> before/after null (nunca sha256 vazio)',
    seRecs.filter((r) => !r.address && (r.before_sha256 === EMPTY_SHA || r.after_sha256 === EMPTY_SHA)).length, 0);
  const mwSe = seRecs.filter((r) => r.effect === 'memory.write');
  const mwOk = mwSe.filter((r) => !!r.undo_token && !!r.before_sha256 && !!r.after_sha256 && r.reversible === true);
  ck('side_effect: memory.write com before+after sha256 e undo_token', mwOk.length >= 1, true);
  ck('side_effect: escrita SEM backup marcada irreversivel (reversible=false, undo=null)',
    mwSe.filter((r) => !r.undo_token).every((r) => r.reversible === false), true);
  ck('side_effect: route_id/experiment_id declarados (null nesta etapa)',
    seRecs.every((r) => 'route_id' in r && 'experiment_id' in r), true);
  ck('side_effect: sem conteudo de memoria (nenhum hex/payload)',
    seRecs.filter((r) => r.hex !== undefined || r.payload !== undefined || r.content !== undefined).length, 0);
  const undoSe = seRecs.filter((r) => r.effect === 'memory.undo');
  ck('side_effect: undo registrado com o token original', undoSe.length > 0 && undoSe.every((r) => !!r.undo_token), true);
  ck('side_effect: undo atribuido ao alvo da ESCRITA original (nao ao alvo corrente)',
    undoSe.every((u) => { const w = seRecs.find((r) => r.effect === 'memory.write' && r.undo_token === u.undo_token); return w ? u.target_id === w.target_id : true; }), true);

  console.log('== E3 experimento / bench gate / surface ==');
  ck('tools: hv_experiment/hv_bench_gate/hv_surface presentes', ['hv_experiment', 'hv_bench_gate', 'hv_surface'].filter((n) => names.includes(n)).length, 3);
  // --- hv_surface (read-only)
  const sf = await call('hv_surface', { max_regions: 5 }, 180000);
  ck('hv_surface: read_only e target_touched=false', `${sf.read_only}/${sf.target_touched}`, 'true/false');
  ck('hv_surface: mitigacoes com basis measured|unavailable', ['measured', 'unavailable'].includes(sf.mitigations && sf.mitigations.basis), true);
  ck('hv_surface: mitigacoes CFG/ACG/CIG declaradas', ['cfg', 'acg', 'cig'].every((k) => k in (sf.mitigations || {})), true);
  ck('hv_surface: toda regiao com base/size/state/protect/type',
    (sf.regions || []).filter((r) => r.base && r.size > 0 && r.state && r.protect && r.type).length, (sf.regions || []).length);
  ck('hv_surface: regioes medidas (>100)', sf.regions_total > 100, true);
  ck('hv_surface: modulos medidos (>10)', (sf.modules || []).length > 10, true);
  ck('hv_surface: heap_proxy explicito (proxy, NAO HeapWalk)', !!(sf.heap_proxy && sf.heap_proxy.regions >= 0 && sf.heap_proxy.private_commit_rw_bytes >= 0 && sf.heap_proxy.method === 'virtual_query_proxy'), true);
  ck('hv_surface: lista writable+executable', Array.isArray(sf.writable_executable), true);
  // --- hv_experiment: create sem target -> erro nomeado
  const exSem = await call('hv_experiment', { op: 'create' });
  ck('hv_experiment create sem target_id: EXP_ARG_OBRIGATORIO', exSem.error, 'EXP_ARG_OBRIGATORIO');
  const ex = await call('hv_experiment', { op: 'create', name: 'gate-e3', hypothesis: 'gate cria planeja e aborta um experimento',
    target_id: tgt.target_id, mode: 'bench', risk: 'inject', primitive: 'hv_surface', max_attempts: 2 });
  ck('hv_experiment create: exp_<12hex>', /^exp_[0-9a-f]{12}$/.test(String(ex.experiment_id || '')), true);
  ck('hv_experiment: status inicial planned', ex.status, 'planned');
  const exPlan = await call('hv_experiment', { op: 'plan', experiment_id: ex.experiment_id });
  ck('hv_experiment plan: aprovado (allow)', `${exPlan.ok}/${exPlan.plan && exPlan.plan.decision}`, 'true/allow');
  ck('hv_experiment plan: audit_ref da politica gravado', !!(exPlan.plan && exPlan.plan.audit_ref), true);
  const exRunBad = await call('hv_experiment', { op: 'run', experiment_id: 'exp_000000000000', tool: 'hv_inject' });
  ck('hv_experiment run de id desconhecido: EXP_DESCONHECIDO', exRunBad.error, 'EXP_DESCONHECIDO');
  const exAbort = await call('hv_experiment', { op: 'abort', experiment_id: ex.experiment_id, reason: 'gate: encerra o experimento de fixture' });
  ck('hv_experiment abort: status aborted + motivo', `${exAbort.status}/${!!exAbort.reason}`, 'aborted/true');
  ck('hv_experiment abort: lista locks liberados', Array.isArray(exAbort.released), true);
  // --- bench gate: capture/pre/post no estado atual
  const gc = await call('hv_bench_gate', { op: 'capture' }, 180000);
  ck('bench_gate capture: suites.detection full|partial', ['full', 'partial'].includes(gc.captured && gc.captured.suites && gc.captured.suites.detection), true);
  ck('bench_gate capture: minidumps+bugchecks+artefatos+disco',
    !!(gc.captured && gc.captured.minidumps && gc.captured.bugchecks && gc.captured.artifacts && gc.captured.disk), true);
  const gpre = await call('hv_bench_gate', { op: 'pre', experiment_id: ex.experiment_id }, 180000);
  ck('bench_gate pre: passa com cliente vivo e sem crash recente', gpre.verdict, 'pass');
  const gpost = await call('hv_bench_gate', { op: 'post', pre_gate_id: gpre.gate_id, experiment_id: ex.experiment_id }, 180000);
  ck('bench_gate post: sem mudanca -> pass', gpost.verdict, 'pass');
  ck('bench_gate post: deltas new_minidumps=0 e new_bugchecks=0',
    `${gpost.deltas && gpost.deltas.new_minidumps_n}/${gpost.deltas && gpost.deltas.new_bugchecks_n}`, '0/0');
  const BG = require(path.join(MCPDIR, 'bench_gate.js'));
  const vPre = BG.verdictOf('pre', { target_id: 'tgt_x', target_present: true, proof: { fresh: true }, client: { alive: true },
    bugchecks: { ok: true, n: 1, refs: ['e'], latest_age_ms: 5 * 60 * 1000, basis: 'measured' }, suites: { n: 0, detection: 'full' } });
  ck('bench_gate pre com bugcheck recente: blocked', vPre.verdict + ':' + vPre.blockers.map((b) => b.code).join(','), 'blocked:GATE_BUGCHECK_RECENTE');
  const vPost = BG.verdictOf('post', { client: { alive: true }, minidumps: { ids: ['a'] }, bugchecks: { refs: [] }, boot_id: 'b', exe_sha256: 'x' },
    { client: { alive: true }, minidumps: { ids: ['a', 'z'] }, bugchecks: { refs: [] }, boot_id: 'b', exe_sha256: 'x' });
  ck('bench_gate post com minidump novo: fail', vPost.verdict + ':' + vPost.blockers.map((b) => b.code).join(','), 'fail:GATE_NEW_MINIDUMP');
  const vDead = BG.verdictOf('post', { client: { alive: true }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'b', exe_sha256: 'x' },
    { client: { alive: false }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'b', exe_sha256: 'x' });
  ck('bench_gate post com cliente morto: blocked', vDead.verdict + ':' + vDead.blockers.map((b) => b.code).join(','), 'blocked:GATE_CLIENT_DIED');
  const vBoot = BG.verdictOf('post', { client: { alive: true }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'b1', exe_sha256: 'x' },
    { client: { alive: true }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'b2', exe_sha256: 'x' });
  ck('bench_gate post com boot trocado: blocked', vBoot.blockers.map((b) => b.code).join(','), 'GATE_BOOT_CHANGED');
  // --- associacao de crash: sem tentativa nao associa
  const POLM3 = require(path.join(MCPDIR, 'policy.js'));
  const a0 = POLM3.associate({ crash_ts: Date.now(), target_id: 'tgt_' + 'e'.repeat(24), crash_id: 'gate_none', bugcheck: { code: '0x50' } });
  ck('associacao sem tentativa: associated=false', a0.associated, false);
  // --- decision token (contexto REAL e read-only: hv_surface)
  const expTok = await call('hv_policy', { op: 'explain', tool: 'hv_surface', args: { max_regions: 1 }, mode: 'bench' });
  ck('hv_policy explain: emite decision_token', /^[A-Za-z0-9_-]+\./.test(String(expTok.decision_token || '')), true);
  const tokOk = await call('hv_surface', { max_regions: 1, mode: 'bench', decision_token: expTok.decision_token }, 120000);
  ck('decision token valido: execucao segue', tokOk.ok, true);
  const tokStale = await call('hv_surface', { max_regions: 2, mode: 'bench', decision_token: expTok.decision_token }, 120000);
  ck('decision token de contexto diferente: POLICY_DECISION_STALE', tokStale.error, 'POLICY_DECISION_STALE');
  const tokBad = await call('hv_surface', { max_regions: 1, mode: 'bench', decision_token: 'lixo.zero' }, 120000);
  ck('decision token invalido: POLICY_DECISION_TOKEN_INVALIDO', tokBad.error, 'POLICY_DECISION_TOKEN_INVALIDO');
  // --- run_mode x mode (deprecacao)
  await call('hv_listener', { op: 'start', life_s: 1800 });
  const prNew = await call('hv_place_run', { script: 'roblox/tool/baits/place_a_post.lua', run_mode: 'server' });
  ck('place_run run_mode: sem deprecation e plano', `${prNew.deprecation === undefined}/${prNew.dry_run}`, 'true/true');
  const prOld = await call('hv_place_run', { script: 'roblox/tool/baits/place_a_post.lua', mode: 'server' });
  ck('place_run mode antigo: deprecation use=run_mode', !!(prOld.deprecation && prOld.deprecation.use === 'run_mode'), true);
  ck('place_run mode antigo NAO vira modo de politica', ['lab', 'bench', 'production'].includes(prOld.policy && prOld.policy.mode), true);
  // --- fs: dry-run em lab, escrita em bench com allowlist, escape negado
  const fsRel = 'gate_e3_' + Date.now() + '.txt';
  const fsAbs = path.join('C:/hv/rbx-fs', fsRel);
  const fdr = await call('hv_fs', { op: 'write', path: fsRel, data: 'gate', mode: 'lab' });
  ck('fs write em lab: dry-run (nada escrito)', `${fdr.dry_run}/${fs.existsSync(fsAbs)}`, 'true/false');
  ck('fs write em lab: plano mostra path/bytes/allowed', !!(fdr.would_write && fdr.would_write.path && fdr.would_write.bytes === 4 && fdr.would_write.allowed === true), true);
  const fReal = await call('hv_fs', { op: 'write', path: fsRel, data: 'gate', mode: 'bench', dry_run: false });
  ck('fs write em bench na allowlist: grava', `${fReal.ok}/${fs.existsSync(fsAbs)}`, 'true/true');
  const fDel = await call('hv_fs', { op: 'delete', path: fsRel, mode: 'bench' });
  ck('fs delete em bench: remove', `${fDel.ok}/${fs.existsSync(fsAbs)}`, 'true/false');
  const fEsc = await call('hv_fs', { op: 'write', path: '../../gate_escape.txt', data: 'x', mode: 'bench', dry_run: false });
  ck('fs write fora da allowlist: POLICY_FS_FORA_DA_ALLOWLIST', fEsc.error, 'POLICY_FS_FORA_DA_ALLOWLIST');
  // --- network allowlist
  const libMeta = await call('hv_library', { op: 'fetch', url: 'http://169.254.169.254/latest/meta-data/iam', mode: 'bench', dry_run: false });
  ck('library fetch de metadata: POLICY_HOST_FORA_DA_ALLOWLIST', libMeta.error, 'POLICY_HOST_FORA_DA_ALLOWLIST');
  const libBad = await call('hv_library', { op: 'fetch', url: 'https://evil.example.com/x.lua', mode: 'bench', dry_run: false });
  ck('library fetch de host fora da lista: POLICY_HOST_FORA_DA_ALLOWLIST', libBad.error, 'POLICY_HOST_FORA_DA_ALLOWLIST');
  // --- background wrapper propaga exit code real
  const bgLog = path.join(OUT, 'gate_bg_check.log');
  const bg = spawnSync('bash', [path.join(REPO, 'roblox/tool/bg-run.sh'), bgLog, '--', 'bash', '-c', 'exit 7'], { encoding: 'utf8', windowsHide: true, timeout: 30000 });
  ck('bg-run.sh propaga exit code real (7)', bg.status, 7);
  ck('bg-run.sh log registra EXIT=7', /EXIT=7/.test(fs.existsSync(bgLog) ? fs.readFileSync(bgLog, 'utf8') : ''), true);
  // --- stream de experimentos
  const EXM = require(path.join(MCPDIR, 'experiment.js'));
  const doneExps = EXM.list().filter((e) => e.status === 'completed' && (e.gates || []).length === 2);
  ck('experimento completado com gate pre+pos (stream real)', doneExps.length >= 1, true);
  const reaped = EXM.reap();
  ck('attempts orfaos: reap fecha todos', EXM.orphans().length, 0);
  ck('attempts orfaos: reap reportou quantos fechou', typeof reaped.n, 'number');

  console.log('== E4 bancada (alvo descartavel, cenarios, relatorio, paridade) ==');
  ck('tools: 4 tools de bancada presentes', ['hv_bench_target', 'hv_bench_scenario', 'hv_bench_run', 'hv_bench_report'].filter((n) => names.includes(n)).length, 4);
  const bsc = await call('hv_bench_scenario', { op: 'list' });
  ck('bench_scenario: 8 cenarios deterministicos', bsc.n, 8);
  const BTg = require(path.join(MCPDIR, 'bench_target.js'));
  const guard = BTg.assertNotClient({ exe: 'C:/x/RobloxPlayerBeta.exe' });
  ck('bench_target: cliente Roblox NUNCA e alvo de bancada', guard.code, 'BENCH_TARGET_E_CLIENTE');
  const bl = await call('hv_bench_target', { op: 'list' });
  ck('bench_target list: responde com n medido', typeof bl.n, 'number');
  const br = await call('hv_bench_run', { scenario: 'memory_write_roundtrip' }, 300000);
  ck('bench_run roundtrip: verdict ok', br.verdict, 'ok');
  ck('bench_run roundtrip: undo executado + restaurado', `${br.undo && br.undo.executed}/${br.undo && br.undo.restored}`, 'true/true');
  ck('bench_run roundtrip: gates pre+pos pass', `${br.gates && br.gates.pre && br.gates.pre.verdict}/${br.gates && br.gates.post && br.gates.post.verdict}`, 'pass/pass');
  ck('bench_run roundtrip: alvo encerrado e limpo', `${br.target_lifecycle && br.target_lifecycle.stopped}/${br.target_lifecycle && br.target_lifecycle.cleaned}`, 'true/true');
  const brep = await call('hv_bench_report', { run_id: br.run_id });
  ck('bench_report: verdict passed com evidencia completa', brep.verdict, 'passed');
  ck('bench_report: evidencias pre/exec/pos/undo verificadas', `${brep.evidence && brep.evidence.gates_pass}/${brep.evidence && brep.evidence.undo_restored}`, 'true/true');
  ck('bench_report: separa expected/observed/delta', !!(brep.expected && brep.observed && brep.delta), true);
  ck('bench_report: side effects marcados target_kind=bench', (brep.side_effects || []).length >= 1 && (brep.side_effects || []).every((x) => x.target_kind === 'bench'), true);
  ck('bench_report: paridade com gap declarado (nunca silencioso)', ((brep.parity && brep.parity.parity_gaps) || []).some((g) => g.code === 'PROD_MUTATION_GATED' && g.declared === true), true);
  // gate de bancada registra target_kind
  let gateRecs = [];
  try { gateRecs = fs.readFileSync('C:/hv/hv2mcp-gates.jsonl', 'utf8').split(/\r?\n/).filter(Boolean).map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean); } catch (e) { gateRecs = []; }
  const gpreB = gateRecs.find((g) => g.gate_id === (br.gates && br.gates.pre && br.gates.pre.gate_id));
  ck('bench gate: registra target_kind=bench', gpreB && gpreB.captured && gpreB.captured.target_kind, 'bench');
  // crash simulado: crash_suspected + quarentena + relatorio (NUNCA sucesso)
  const bc = await call('hv_bench_run', { scenario: 'crash_simulation' }, 300000);
  ck('bench_run crash: verdict crash_suspected (nunca sucesso)', bc.verdict, 'crash_suspected');
  ck('bench_run crash: detectado com exit code medido', !!(bc.crash && bc.crash.detected === true && typeof bc.crash.exit_code === 'number'), true);
  ck('bench_run crash: quarentena registrada', bc.quarantined, true);
  const bcrep = await call('hv_bench_report', { run_id: bc.run_id });
  ck('bench_report crash: verdict crash_suspected', bcrep.verdict, 'crash_suspected');
  ck('bench_report crash: crash.detected com fase/exit', !!(bcrep.crash && bcrep.crash.detected === true && bcrep.crash.phase === 'crash-begin'), true);
  const ql2 = await call('hv_policy', { op: 'quarantine_list' });
  const qAct = (ql2.quarantines || []).find((q) => q.active && q.attempt_id === (bc.attempt && bc.attempt.attempt_id));
  ck('bench crash: quarentena ativa na lista', !!qAct, true);
  if (qAct) {
    const rel = await call('hv_policy', { op: 'quarantine_release', attempt_id: qAct.attempt_id, justification: 'gate mcpgate E4: crash simulado de bancada, liberado apos verificacao' });
    ck('bench crash: quarentena liberavel com justificativa', rel.ok, true);
  }
  // mutacao real em PRODUCAO: sem bloqueio por kind (v1.63 repair). O gate NAO executa escrita real no
  // cliente: verifica a DECISAO por explain (simulado) e o plano dry-run. A execucao real gated (prova+
  // lock+backup+undo) e' coberta pelo stage4 com alvos sinteticos.
  if (pva) {
    const prodExp = await call('hv_policy', { op: 'explain', tool: 'hv_mem_write', args: { va: pva, hex: '90', dry_run: false }, mode: 'bench' });
    ck('E4: mutacao real em producao SEM bloqueio por kind (explain)', prodExp.denial_code !== 'POLICY_TARGET_KIND_FORBIDDEN', true);
    ck('E4: explain de producao carrega risk/target_kind/dry_run/target_touched', prodExp.risk === 'mutate' && prodExp.target_kind === 'production'
      && 'dry_run' in prodExp && 'target_touched' in prodExp, true);
    ck('E4: explain NUNCA executa nem toca o alvo', `${prodExp.executed}/${prodExp.target_touched}`, 'false/false');
    const prodDry = await call('hv_mem_write', { va: pva, hex: '90' });
    ck('E4: dry-run em producao continua permitido (plano)', prodDry.dry_run, true);
    ck('E4: plano em producao nao tocou o alvo', prodDry.target_touched, false);
  } else sk('E4 prod: sem alvo vivo (matriz coberta no stage4 com alvos sinteticos)');
  // modulos/heap honestos na superficie do alvo vivo
  if (hasTarget) {
    const sf2 = await call('hv_surface', { max_regions: 5 }, 180000);
    ck('E4 superficie: modulos com total/retornado/truncamento', typeof sf2.modules_total === 'number' && typeof sf2.modules_n === 'number' && 'modules_truncated' in sf2, true);
    ck('E4 superficie: signed distinguivel (unverified/unavailable/verified/invalid)', (sf2.modules || []).length === 0 || (sf2.modules || []).every((m) => ['unverified', 'unavailable', 'verified', 'invalid'].includes(String(m.signed))), true);
  } else sk('E4 superficie modulos: sem alvo vivo');
  ck('E4 doctor: CIM medido com custo + TTL (impacto explicito se cair)', !!(doc.cim && doc.cim.ok !== undefined && doc.cim.ttl_ms !== undefined), true);

  console.log('== E1 hv_crash_analyze ==');
  const cr = await call('hv_crash_analyze', { since_min: 43200, kd_timeout_ms: 90000 }, 300000);
  ck('crash_analyze: analysis_status em {ok,partial,unavailable}', ['ok', 'partial', 'unavailable'].includes(cr.analysis_status), true);
  if (cr.analysis_status !== 'unavailable') {
    ck('crash_analyze: bugcheck.code presente', /^0x[0-9a-f]+$/.test(String(cr.bugcheck && cr.bugcheck.code)), true);
    ck('crash_analyze: bugcheck.name resolvido', !!(cr.bugcheck && cr.bugcheck.name), true);
    ck('crash_analyze: parametros p1..p4 expostos', ['p1', 'p2', 'p3', 'p4'].filter((k) => cr.bugcheck.parameters[k] !== undefined).length, 4);
    ck('crash_analyze: evidence.dump_path presente', !!(cr.evidence && cr.evidence.dump_path), true);
    ck('crash_analyze: classification com os 3 campos', !!(cr.classification && cr.classification.likely_cause && cr.classification.confidence && cr.classification.action), true);
    ck('crash_analyze: NAO refutou rota sozinho', `${cr.classification.applied}/${cr.classification.route_touched}`, 'false/false');
  } else {
    sk('crash_analyze: unavailable (' + JSON.stringify((cr.evidence || {}).kd_error || cr.analysis_notes) + ')');
  }
  const ledCrash = fs.existsSync(LEDGER) ? fs.readFileSync(LEDGER, 'utf8').split(/\r?\n/).filter((l) => l.includes('"kind":"crash_analysis"')).length : 0;
  ck('crash_analyze: evento crash_analysis no ledger', ledCrash > 0, true);
  const crBad = await call('hv_crash', {});
  ck('hv_crash: resumo de bugchecks parseado (n_recent medido)', typeof crBad.bugchecks.n_recent, 'number');

  console.log('== E1 telemetria ==');
  // consulta POR KIND: a janela "ultimos N" pode nao conter um evento antigo (manifest_verify do inicio
  // da rodada) — perguntar por tipo e' deterministico e pequeno o bastante para nao virar spill.
  const wantKinds = ['tool_invocation', 'proof_validation', 'target_mismatch', 'crash_analysis', 'listener_lifecycle', 'manifest_verify', 'policy_decision', 'cache_staleness',
    'dry_run', 'lock_acquire', 'lock_release', 'side_effect', 'undo', 'binary_hash', 'rate_limit', 'crash_quarantine',
    'experiment', 'bench_gate', 'deprecation',
    'bench_target_create', 'bench_target_start', 'bench_target_stop', 'bench_target_cleanup', 'bench_scenario_start',
    'bench_scenario_complete', 'bench_run_start', 'bench_run_complete', 'bench_report_generated', 'parity_gap_detected'];
  const byKind = {};
  for (const k of wantKinds) {
    const r = await call('hv_telemetry', { kind: k, tail: 20 });
    byKind[k] = (r && r.events) || [];
    ck('telemetria: evento ' + k + ' gravado', byKind[k].length > 0, true);
  }
  const evs = byKind.tool_invocation;
  ck('telemetria: todo evento tem request_id', Object.values(byKind).flat().filter((e) => !e.request_id).length, 0);
  // correlacao REAL: evento aninhado tem de compartilhar o request_id da tool_invocation que o causou
  const tids = new Set(evs.map((e) => e.request_id));
  const nested = Object.values(byKind).flat().filter((e) => e.nested === true);
  ck('telemetria: eventos aninhados herdam request_id da tool (correlacao por id)', nested.filter((e) => tids.has(e.request_id)).length > 0, true);
  const tiv = evs;
  ck('telemetria: tool_invocation traz status/duration_ms/target_id', tiv.filter((e) => e.status && e.duration_ms !== undefined && e.target_id !== undefined).length, tiv.length);
  const pv = byKind.proof_validation;
  ck('telemetria: proof_validation traz error_code e target_bound', pv.filter((e) => e.error_code !== undefined && e.target_bound !== undefined).length, pv.length);
  ck('telemetria: target_mismatch traz requested/current', byKind.target_mismatch.filter((e) => e.requested !== undefined && e.current !== undefined).length > 0, true);
  // redacao: o ARQUIVO (nao a visao compacta) nao pode ter hex/payload/caminho completo
  const rawLines = fs.existsSync(TELEMETRY) ? fs.readFileSync(TELEMETRY, 'utf8').split(/\r?\n/).filter(Boolean).slice(-400) : [];
  const rawEvs = rawLines.map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
  ck('telemetria: arquivo JSONL existe e tem eventos', rawEvs.length > 0, true);
  ck('telemetria: nenhum evento com hex cru (conteudo de memoria)', rawEvs.filter((e) => typeof e.hex === 'string').length, 0);
  ck('telemetria: nenhum evento com caminho completo', rawEvs.filter((e) => typeof e.path === 'string' && /[\\/]/.test(e.path)).length, 0);
  ck('telemetria: nenhum evento com payload/raw', rawEvs.filter((e) => (e.payload && typeof e.payload === 'string') || (e.raw && typeof e.raw === 'string')).length, 0);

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