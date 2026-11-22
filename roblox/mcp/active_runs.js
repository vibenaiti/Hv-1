// active_runs.js — v1.62 E3: REGISTRO DE EXECUCAO ATIVA (build/test/experiment) + deteccao robusta.
//
// Defeito medido que isto fecha: POLICY_SUITE_IN_FLIGHT era best-effort — so' olhava o lock `build` e
// `cl.exe/link.exe` no instante da decisao. Um build manual fora do MCP passava; um build em outro shell
// com nome de processo diferente tambem. Aqui existe um registro append-only de runs que passam pelo MCP
// (run_id, pid, parent_pid, command, resource, lock_ref) e a deteccao cruza TRES fontes:
//   1. registro (pid vivo + lock_ref)  -> prova forte de run do MCP;
//   2. processos compiladores no tasklist -> cobre build manual;
//   3. filhos (CIM ParentProcessId) dos pids registrados -> nomeia o que esta' rodando.
// Deteccao parcial (CIM indisponivel) NAO vira permissao: para inject/driver a politica nega
// (POLICY_SUITE_DETECTION_UNCERTAIN); para mutate fica warning.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { spawnSync } = require('node:child_process');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const FILE = process.env.HV2_ACTIVE_RUNS || path.join(HV_ROOT, 'hv2mcp-active-runs.jsonl');
const COMPILERS = /^(cl|link|lib|rc|msbuild|clang|clang\+\+|gcc|g\+\+|ninja|make|cmake)\.exe$/i;

function nowMs() { return Date.now(); }
function readAll() {
  try {
    return fs.readFileSync(FILE, 'utf8').split(/\r?\n/).filter(Boolean)
      .map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
  } catch (e) { return []; }
}
function append(rec) {
  try { fs.mkdirSync(path.dirname(FILE), { recursive: true }); fs.appendFileSync(FILE, JSON.stringify(rec) + '\n'); return true; }
  catch (e) { return false; }
}
function pidAlive(pid) {
  const p = Number(pid);
  if (!Number.isFinite(p) || p <= 0) return false;
  try { process.kill(p, 0); return true; } catch (e) { return !!(e && e.code === 'EPERM'); }
}

function newRunId(resource) {
  return 'run_' + crypto.createHash('sha1').update(String(resource) + '|' + process.pid + '|' + nowMs() + '|' + Math.random()).digest('hex').slice(0, 12);
}

// start({resource, command, lock_ref, parent_pid}) -> {run_id,...}
function start(o) {
  const opt = o || {};
  const rec = {
    kind: 'active_run', run_id: opt.run_id || newRunId(opt.resource || 'unknown'),
    pid: opt.pid || process.pid, parent_pid: opt.parent_pid || process.ppid || null,
    command: String(opt.command || '').slice(0, 300), started_at: new Date().toISOString(), started_ts: nowMs(),
    resource: opt.resource || 'test', lock_ref: opt.lock_ref || null,
    status: 'running', owner: opt.owner || null,
  };
  append(rec);
  return { ok: true, run_id: rec.run_id, pid: rec.pid, resource: rec.resource, started_at: rec.started_at };
}

// finish(run_id, {exit_code, status}) -> transicao terminal (nunca deixa running eterno quando o MCP sabe)
function finish(runId, o) {
  const opt = o || {};
  if (!runId) return { ok: false, error: 'RUN_ID_OBRIGATORIO' };
  const cur = stateOf(runId);
  if (!cur) return { ok: false, error: 'RUN_DESCONHECIDO', run_id: runId };
  if (cur.status !== 'running') return { ok: true, ja_fechado: true, run_id: runId, status: cur.status };
  append({ kind: 'active_run_end', run_id: runId, status: opt.status || 'finished',
    exit_code: Number.isFinite(opt.exit_code) ? opt.exit_code : null, finished_at: new Date().toISOString(), finished_ts: nowMs() });
  return { ok: true, run_id: runId, status: opt.status || 'finished', exit_code: Number.isFinite(opt.exit_code) ? opt.exit_code : null };
}

// fold: ultima transicao por run_id
function stateOf(runId) {
  const recs = readAll().filter((r) => r.run_id === runId);
  if (!recs.length) return null;
  const st = Object.assign({}, recs[0]);
  for (const r of recs) {
    if (r.kind === 'active_run_end') { st.status = r.status || 'finished'; st.exit_code = r.exit_code; st.finished_ts = r.finished_ts; st.finished_at = r.finished_at; }
  }
  return st;
}

function all() {
  const ids = [...new Set(readAll().map((r) => r.run_id))];
  return ids.map(stateOf).filter(Boolean).sort((a, b) => (a.started_ts < b.started_ts ? 1 : -1));
}

// active(): running + pid vivo. Stale (pid morto) e' reportado como stale (nao conta como ativo).
function active() {
  const out = [];
  for (const r of all()) {
    if (r.status !== 'running') continue;
    const alive = pidAlive(r.pid);
    out.push(Object.assign({}, r, { pid_alive: alive, age_ms: nowMs() - (r.started_ts || nowMs()),
      stale: !alive }));
  }
  return { active: out.filter((r) => r.pid_alive), stale: out.filter((r) => !r.pid_alive) };
}

// CIM: filhos dos pids registrados (uma chamada, cache curto com TTL DECLARADO). Falha -> detection partial.
// E4: o custo e' MEDIDO (ms) e o cache tem TTL configuravel; o consumidor (doctor/policy) explica a
// evidencia que falta quando o CIM cai — nunca degrada em silencio para ok.
const CIM_TTL_MS = Number(process.env.HV2_CIM_TTL_MS || 5000);
let CIM_CACHE = { at: 0, value: null };
function cimQuery(o) {
  const opt = o || {};
  if (CIM_CACHE.value && (nowMs() - CIM_CACHE.at) < CIM_TTL_MS && opt.force !== true) {
    return { ok: CIM_CACHE.value.ok, children: CIM_CACHE.value.children, error: CIM_CACHE.value.error,
      ms: 0, cached: true, ttl_ms: CIM_TTL_MS, n: CIM_CACHE.value.children.length };
  }
  const t0 = nowMs();
  try {
    const ps = 'Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name | ConvertTo-Json -Compress';
    const r = spawnSync('powershell', ['-NoProfile', '-NonInteractive', '-Command', ps],
      { encoding: 'utf8', windowsHide: true, timeout: 20000, maxBuffer: 1 << 24 });
    const txt = String(r.stdout || '').trim();
    let arr = [];
    if (txt) { const j = JSON.parse(txt); arr = Array.isArray(j) ? j : [j]; }
    const value = { ok: true, children: arr.map((p) => ({ pid: p.ProcessId, parent: p.ParentProcessId, name: p.Name })), error: null };
    CIM_CACHE = { at: nowMs(), value };
    return { ok: true, children: value.children, error: null, ms: nowMs() - t0, cached: false, ttl_ms: CIM_TTL_MS, n: value.children.length };
  } catch (e) {
    const value = { ok: false, children: [], error: String((e && e.message) || e).slice(0, 160) };
    CIM_CACHE = { at: nowMs(), value };
    return { ok: false, children: [], error: value.error, ms: nowMs() - t0, cached: false, ttl_ms: CIM_TTL_MS, n: 0 };
  }
}
// cimProbe(): mede CUSTO/estado do CIM mesmo sem runs registrados (evidencia para o doctor)
function cimProbe(o) { const q = cimQuery(o); return { ok: q.ok, ms: q.ms, cached: !!q.cached, ttl_ms: q.ttl_ms, error: q.error || null, n_processes: q.n || null }; }
function childrenOf(pids, o) {
  const want = (pids || []).filter((p) => Number.isFinite(Number(p)) && Number(p) > 0);
  if (!want.length) {
    if (o && o.probe === true) { const q = cimProbe(o); return { ok: q.ok, children: [], error: q.error, ms: q.ms, cached: q.cached, ttl_ms: q.ttl_ms, probed: true }; }
    return { ok: true, children: [], skipped: 'sem pid registrado', ms: 0, cached: true, ttl_ms: CIM_TTL_MS };
  }
  const q = cimQuery(o);
  return { ok: q.ok, children: q.children.filter((c) => want.includes(Number(c.parent))), error: q.error, ms: q.ms, cached: q.cached, ttl_ms: q.ttl_ms };
}

const LK = require('./locks.js');

// detect({rows, ctl}) -> {active, stale, compilers, children, detection:'full'|'partial', sources}
function detect(o) {
  const opt = o || {};
  const t0 = nowMs();
  const reg = active();
  const rows = Array.isArray(opt.rows) ? opt.rows : [];
  const compilers = rows.filter((r) => COMPILERS.test(String(r.image || ''))).map((r) => ({ pid: r.pid, image: r.image }));
  const ch = childrenOf(reg.active.map((r) => r.pid));
  const runs = reg.active.map((r) => {
    const lock = r.lock_ref ? LK.read(LK.fileOf(r.lock_ref)) : null;
    return { run_id: r.run_id, pid: r.pid, resource: r.resource, command: r.command, started_at: r.started_at,
      age_ms: r.age_ms, owner: r.owner || null, lock_ref: r.lock_ref || null,
      remaining_ms: lock && Number.isFinite(Number(lock.expires_ts)) ? Math.max(0, Number(lock.expires_ts) - nowMs()) : null,
      evidence: 'pid vivo' + (lock ? ' + lock ' + r.lock_ref : '') };
  });
  // 'partial' = nao foi possivel olhar os filhos (CIM falhou). O tasklist e o registro continuam validos.
  const detection = ch.ok ? 'full' : 'partial';
  return {
    ok: true, detection,
    partial_reason: ch.ok ? null : 'CIM indisponivel: nao foi possivel verificar filhos dos runs registrados',
    n_active: runs.length, active: runs, stale: reg.stale.map((r) => ({ run_id: r.run_id, pid: r.pid, resource: r.resource, age_ms: r.age_ms })),
    compilers, children: ch.children,
    cim: { ok: ch.ok, ms: ch.ms === undefined ? null : ch.ms, cached: !!ch.cached, ttl_ms: ch.ttl_ms || CIM_TTL_MS,
      error: ch.error || null,
      impact: ch.ok ? null : 'deteccao partial: inject/driver ficam NEGADOS (POLICY_SUITE_DETECTION_UNCERTAIN); mutate leva warning' },
    sources: { registry: 'ok', compilers: 'tasklist', cim: ch.ok ? 'ok' : 'unavailable:' + ch.error },
    ms: nowMs() - t0,
  };
}

module.exports = { FILE, CIM_TTL_MS, start, finish, stateOf, all, active, detect, childrenOf, cimQuery, cimProbe, newRunId, readAll, COMPILERS };