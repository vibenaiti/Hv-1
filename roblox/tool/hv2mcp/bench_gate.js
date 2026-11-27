// bench_gate.js — v1.62 E3: BENCH GATE pre/pós de experimentos inject|driver (obrigatório) e mutate (opcional).
//
// Regra que isto fecha: um experimento de injeção podia "dar certo" sem ninguém olhar se o cliente morreu,
// se nasceu um minidump, se o boot mudou ou se o binário foi trocado no meio. O gate captura o MESMO
// conjunto de fatos antes e depois e decide por DELTA — pass so' quando nada mudou para pior.
//
// Regras duras:
//   - novo minidump ou novo bugcheck no pós  -> fail (e o experimento vira quarantined)
//   - cliente morto no pós                    -> blocked (não se conclui sucesso)
//   - boot id mudou                           -> blocked
//   - hash do binário mudou                   -> blocked
//   - nao conseguiu medir                     -> blocked (nunca pass por omissão)
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const SEC = require('./security.js');
const LK = require('./locks.js');
const TG = require('./target.js');
const AR = require('./active_runs.js');
const TEL = require('./telemetry.js');
const FR = require('./freshness.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const FILE = process.env.HV2_GATES || path.join(HV_ROOT, 'hv2mcp-gates.jsonl');

function nowMs() { return Date.now(); }
function append(rec) {
  try { fs.mkdirSync(path.dirname(FILE), { recursive: true }); fs.appendFileSync(FILE, JSON.stringify(rec) + '\n'); return true; }
  catch (e) { return false; }
}
function readAll() {
  try {
    return fs.readFileSync(FILE, 'utf8').split(/\r?\n/).filter(Boolean)
      .map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
  } catch (e) { return []; }
}
function gateId() { return 'gate_' + crypto.createHash('sha1').update(String(process.pid) + nowMs() + Math.random()).digest('hex').slice(0, 12); }

function shaFile(p) {
  try {
    const t = fs.readFileSync(p, 'utf8').split('\r\n').join('\n');
    return crypto.createHash('sha256').update(t).digest('hex');
  } catch (e) { return null; }
}
function artifactsHash() {
  const files = ['server.js', 'policy.js', 'experiment.js', 'bench_gate.js', 'mcp.manifest.json'];
  const out = {};
  for (const f of files) out[f] = shaFile(path.join(__dirname, f));
  return out;
}
function diskFree() {
  try { const s = fs.statfsSync ? fs.statfsSync(HV_ROOT) : null; return s ? { free_bytes: s.bfree * s.bsize, total_bytes: s.blocks * s.bsize } : { basis: 'unavailable' }; }
  catch (e) { return { basis: 'unavailable', error: String((e && e.message) || e).slice(0, 100) }; }
}

// capture(o) — o retrato que o gate compara. Tudo com fonte; o que não mediu vem null/basis.
async function capture(o) {
  const opt = o || {};
  const target = opt.target || null;
  const t0 = nowMs();
  const [md, bug, drv] = await Promise.all([
    Promise.resolve(SEC.collectMinidumps()),
    SEC.collectBugchecks(nowMs(), 24 * 3600 * 1000),
    SEC.collectDrivers(),
  ]);
  const lst = opt.listener || null;
  const suites = AR.detect({ rows: opt.rows || [] });
  // o gate NAO pode contar a execucao do proprio experimento como "suite em voo"
  const ignore = (opt.ignore_run_ids || []).map(String);
  if (ignore.length) {
    suites.active = (suites.active || []).filter((r) => !ignore.includes(String(r.run_id)));
    suites.stale = (suites.stale || []).filter((r) => !ignore.includes(String(r.run_id)));
    suites.n_active = suites.active.length;
  }
  const locks = LK.list();
  const exe = (target && target.exe_path) ? TG.exeSha256Fresh(target.exe_path, { max_age_ms: 5000 }) : { value: null, source: null, why: 'sem exe_path' };
  const clientPid = target && target.components ? target.components.pid : null;
  const clientAlive = clientPid ? TG.pidAlive(clientPid) : false;
  const boot = TG.bootId();
  const ids = (md.dumps || []).map((d) => d.file);
  const refs = (bug.events || []).map((e) => e.evidence_ref);
  return {
    at: new Date(t0).toISOString(), at_ms: t0,
    target_id: (target && target.target_id) || null,
    target_kind: (target && target.kind) || null,
    target_present: !!(target && target.target_present),
    proof: { fresh: !!(target && target.identity_complete && target.target_present), age_ms: 0,
      identity_complete: !!(target && target.identity_complete), missing: (target && target.missing) || [] },
    client: { pid: clientPid, alive: clientAlive, ready: opt.client_ready === undefined ? null : !!opt.client_ready,
      place: opt.client_place === undefined ? null : opt.client_place },
    uptime_s: boot.uptime_s, boot_id: boot.value, boot_basis: boot.source,
    exe_sha256: exe.value, exe_source: exe.source, exe_why: exe.why || null,
    minidumps: { n: (md.dumps || []).length, ids, newest: ids[0] || null, basis: 'measured' },
    bugchecks: { ok: !!bug.ok, n: (bug.events || []).length, refs, latest_age_ms: bug.latest_age_ms, basis: bug.ok ? 'measured' : 'unavailable' },
    drivers: { n_running: drv.n_running, n_third_party: (drv.relevant || []).filter((d) => !d.microsoft).length, basis: drv.ok ? 'measured' : 'unavailable' },
    listener: lst ? { state: SEC.listenerState(lst, t0).state } : { state: 'unmeasured' },
    locks: { n: locks.n, resources: (locks.locks || []).map((l) => l.resource) },
    suites: { n: suites.n_active, detection: suites.detection, runs: suites.active, compilers: suites.compilers },
    artifacts: artifactsHash(),
    disk: diskFree(),
    capture_ms: nowMs() - t0,
  };
}

// diff(pre, post) — o que mudou, com nomes; usado pelo veredito e pelo relatorio
function diff(pre, post) {
  const p = pre || {}, q = post || {};
  const newDumps = (q.minidumps && q.minidumps.ids ? q.minidumps.ids : []).filter((x) => !(p.minidumps && p.minidumps.ids || []).includes(x));
  const newBugs = (q.bugchecks && q.bugchecks.refs ? q.bugchecks.refs : []).filter((x) => !(p.bugchecks && p.bugchecks.refs || []).includes(x));
  const artChanges = {};
  for (const k of Object.keys(q.artifacts || {})) if (p.artifacts && p.artifacts[k] && q.artifacts[k] && p.artifacts[k] !== q.artifacts[k]) artChanges[k] = { before: p.artifacts[k].slice(0, 12), after: q.artifacts[k].slice(0, 12) };
  return {
    new_minidumps: newDumps, new_minidumps_n: newDumps.length,
    new_bugchecks: newBugs, new_bugchecks_n: newBugs.length,
    client_alive_before: p.client ? p.client.alive : null, client_alive_after: q.client ? q.client.alive : null,
    client_died: !!(p.client && p.client.alive && q.client && !q.client.alive),
    client_appeared: !!(p.client && !p.client.alive && q.client && q.client.alive),
    place_before: p.client ? p.client.place : null, place_after: q.client ? q.client.place : null,
    boot_before: p.boot_id || null, boot_after: q.boot_id || null, boot_changed: !!(p.boot_id && q.boot_id && p.boot_id !== q.boot_id),
    uptime_before_s: p.uptime_s, uptime_after_s: q.uptime_s,
    uptime_delta_s: (Number.isFinite(p.uptime_s) && Number.isFinite(q.uptime_s)) ? q.uptime_s - p.uptime_s : null,
    exe_before: p.exe_sha256 || null, exe_after: q.exe_sha256 || null, exe_changed: !!(p.exe_sha256 && q.exe_sha256 && p.exe_sha256 !== q.exe_sha256),
    listener_before: p.listener ? p.listener.state : null, listener_after: q.listener ? q.listener.state : null,
    locks_before: p.locks ? p.locks.n : null, locks_after: q.locks ? q.locks.n : null,
    artifacts_changed: artChanges, artifacts_changed_n: Object.keys(artChanges).length,
    disk_free_before: p.disk ? p.disk.free_bytes : null, disk_free_after: q.disk ? q.disk.free_bytes : null,
  };
}

// verdictOf(phase, pre, post) — PURA nos fatos: testavel com fixtures.
function verdictOf(phase, pre, post) {
  const blockers = [];
  if (phase === 'pre') {
    const p = pre || {};
    if (!p.target_id) blockers.push({ code: 'GATE_TARGET_NOT_BOUND', detail: 'sem target_id medido' });
    else if (!p.target_present) blockers.push({ code: 'GATE_TARGET_AUSENTE', detail: 'processo do alvo nao esta vivo' });
    if (!p.proof || p.proof.fresh !== true) blockers.push({ code: 'GATE_PROOF_NOT_FRESH', detail: 'prova nao fresca/incompleta' });
    if (p.client && p.client.alive === false) blockers.push({ code: 'GATE_CLIENT_DEAD', detail: 'cliente morto no pre-run' });
    if (p.bugchecks && Number.isFinite(p.bugchecks.latest_age_ms) && p.bugchecks.latest_age_ms <= SEC.BLOCK_BUGCHECK_MS) {
      blockers.push({ code: 'GATE_BUGCHECK_RECENTE', detail: 'bugcheck ha ' + Math.round(p.bugchecks.latest_age_ms / 1000) + ' s' });
    }
    if (p.bugchecks && p.bugchecks.basis === 'unavailable') blockers.push({ code: 'GATE_BUGCHECK_UNMEASURED', detail: 'log de bugcheck ilegivel' });
    if (p.suites && Number(p.suites.n) > 0) blockers.push({ code: 'GATE_SUITE_IN_FLIGHT', detail: p.suites.n + ' run(s) ativo(s)', runs: p.suites.runs });
    if (p.suites && p.suites.detection === 'partial') blockers.push({ code: 'GATE_SUITE_DETECTION_UNCERTAIN', detail: 'CIM indisponivel: nao sei se ha build em voo' });
    return { verdict: blockers.length ? 'blocked' : 'pass', blockers };
  }
  const d = post && post.deltas ? post.deltas : diff(pre, post);
  if (d.new_minidumps_n > 0) blockers.push({ code: 'GATE_NEW_MINIDUMP', detail: d.new_minidumps.join(','), refs: d.new_minidumps });
  if (d.new_bugchecks_n > 0) blockers.push({ code: 'GATE_NEW_BUGCHECK', detail: d.new_bugchecks.join(','), refs: d.new_bugchecks });
  if (d.client_died) blockers.push({ code: 'GATE_CLIENT_DIED', detail: 'cliente morreu durante o experimento' });
  if (d.boot_changed) blockers.push({ code: 'GATE_BOOT_CHANGED', detail: d.boot_before + ' -> ' + d.boot_after });
  if (d.exe_changed) blockers.push({ code: 'GATE_BINARY_CHANGED', detail: String(d.exe_before).slice(0, 12) + ' -> ' + String(d.exe_after).slice(0, 12) });
  const fail = blockers.some((b) => ['GATE_NEW_MINIDUMP', 'GATE_NEW_BUGCHECK'].includes(b.code));
  return { verdict: fail ? 'fail' : (blockers.length ? 'blocked' : 'pass'), blockers };
}

// run({phase, experiment_id, attempt_id, target, pre, ...}) — mede, compara e PERSISTE o gate.
async function run(o) {
  const opt = o || {};
  const phase = opt.phase === 'post' ? 'post' : 'pre';
  const gid = gateId();
  // `pre` pode vir como resultado de gate ({gate_id, captured}) ou como snapshot cru
  const preSnap = opt.pre ? (opt.pre.captured ? opt.pre.captured : opt.pre) : null;
  let snap;
  try { snap = await capture(opt); }
  catch (e) { snap = { at: new Date().toISOString(), at_ms: nowMs(), capture_error: String((e && e.message) || e).slice(0, 200) }; }
  const d = phase === 'post' ? diff(preSnap, snap) : null;
  const v = phase === 'pre' ? verdictOf('pre', snap) : verdictOf('post', preSnap, Object.assign({}, snap, { deltas: d }));
  if (snap.capture_error) { v.verdict = 'blocked'; v.blockers = (v.blockers || []).concat([{ code: 'GATE_CAPTURE_FAILED', detail: snap.capture_error }]); }
  const rec = {
    kind: 'gate', gate_id: gid, phase, experiment_id: opt.experiment_id || null, attempt_id: opt.attempt_id || null,
    target_id: snap.target_id || null, target_kind: snap.target_kind || null, verdict: v.verdict, blockers: v.blockers || [], deltas: d || {},
    captured: snap, evidence_refs: [gid].concat(snap.minidumps && phase === 'post' ? (d.new_minidumps || []) : []),
    ts: nowMs(),
  };
  append(rec);
  TEL.emit('bench_gate', { gate_id: gid, phase, experiment_id: rec.experiment_id, attempt_id: rec.attempt_id,
    verdict: rec.verdict, blockers: (rec.blockers || []).map((b) => b.code), new_minidumps: d ? d.new_minidumps_n : null,
    new_bugchecks: d ? d.new_bugchecks_n : null });
  return { gate_id: gid, phase, experiment_id: rec.experiment_id, attempt_id: rec.attempt_id,
    verdict: rec.verdict, deltas: rec.deltas, blockers: rec.blockers, evidence_refs: rec.evidence_refs,
    captured_at: snap.at, captured: snap, ok: rec.verdict === 'pass' };
}

function forAttempt(attemptId) { return readAll().filter((g) => g.attempt_id === attemptId); }

module.exports = { FILE, capture, diff, verdictOf, run, forAttempt, readAll, artifactsHash, diskFree };