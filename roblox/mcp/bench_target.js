// bench_target.js — v1.63 E4: ALVO DE BANCADA DESCARTÁVEL (cria/inicia/inspeciona/encerra/limpa).
//
// Regra central da etapa: TODA mutação real roda em um processo-alvo DESCARTÁVEL criado e controlado
// aqui — NUNCA no cliente Roblox. O alvo é o binário próprio hv-bench-target.exe (marcador
// "hv-bench-target"), executado com TTL, token e diretório de estado; o protocolo de verificação é o
// state.json reescrito pelo próprio alvo (pid/base/build/fases/endereços) + kill garantido no stop.
//
// O target_id da bancada segue as MESMAS regras do alvo real (TG.deriveTarget): machine+boot+pid+base+
// build+sha256(exe)+session_id='bench_<id>'. kind='bench' viaja no objeto do alvo (e na política).
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { spawn, execFileSync } = require('node:child_process');
const TG = require('./target.js');
const TEL = require('./telemetry.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const BASE = process.env.HV2_BENCH_DIR || path.join(HV_ROOT, 'bench');
const BIN = path.join(BASE, 'bin');
const TARGET_EXE = path.join(BIN, 'hv-bench-target.exe');
const PAYLOAD_DLL = path.join(BIN, 'hv-bench-payload.dll');
const PROOF_DIR = path.join(BASE, 'proof');
const REG = process.env.HV2_BENCH_REG || path.join(HV_ROOT, 'hv2mcp-bench.jsonl');
const ACTIVE = process.env.HV2_BENCH_ACTIVE || path.join(HV_ROOT, 'hv2mcp-bench-active.json');
const BUILD_SH = path.join(REPO, 'roblox/tool/bench/build_bench.sh');
const BASH = process.env.HVBASH || 'C:\\Program Files\\Git\\bin\\bash.exe';
const CLIENT_RE = /^(RobloxPlayerBeta|RobloxStudioBeta|RobloxCrashHandler)\.exe$/i;
const MAX_TTL_S = 3600;

function nowMs() { return Date.now(); }
function benchId() { return 'bench_' + crypto.randomBytes(6).toString('hex'); }
function tokenOf() { return crypto.randomBytes(8).toString('hex'); }

function readAll() {
  try {
    return fs.readFileSync(REG, 'utf8').split(/\r?\n/).filter(Boolean)
      .map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
  } catch (e) { return []; }
}
function append(rec) {
  try { fs.mkdirSync(path.dirname(REG), { recursive: true }); fs.appendFileSync(REG, JSON.stringify(rec) + '\n'); return true; }
  catch (e) { return false; }
}
function fold() {
  const by = new Map();
  for (const r of readAll()) {
    if (r.kind !== 'bench_target' || !r.bench_id) continue;
    const cur = by.get(r.bench_id) || { bench_id: r.bench_id, pid: null, dir: null, exe: null, token: null, ttl_s: null,
      phase: 'created', created_at: null, started_at: null, stopped_at: null, cleaned_at: null, exit_code: null, exit_at: null };
    if (r.op === 'create') Object.assign(cur, { dir: r.dir, exe: r.exe, exe_sha256: r.exe_sha256, token: r.token, ttl_s: r.ttl_s, created_at: r.at, phase: 'created' });
    if (r.op === 'start') Object.assign(cur, { pid: r.pid, started_at: r.at, phase: 'running' });
    if (r.op === 'exit') Object.assign(cur, { exit_code: r.exit_code, exit_at: r.at, phase: 'exited' });
    if (r.op === 'stop') Object.assign(cur, { stopped_at: r.at, phase: 'stopped' });
    if (r.op === 'cleanup') Object.assign(cur, { cleaned_at: r.at, phase: 'cleaned' });
    by.set(r.bench_id, cur);
  }
  return [...by.values()].sort((a, b) => String(a.created_at) < String(b.created_at) ? 1 : -1);
}
function stateOf(benchId) { return fold().find((b) => b.bench_id === benchId) || null; }
function pidAlive(pid) { return TG.pidAlive(pid); }

function readState(dir) {
  try { return JSON.parse(fs.readFileSync(path.join(dir, 'state.json'), 'utf8')); } catch (e) { return null; }
}
function readActive() {
  try { return JSON.parse(fs.readFileSync(ACTIVE, 'utf8')); } catch (e) { return null; }
}
function writeActive(obj) {
  try { fs.mkdirSync(path.dirname(ACTIVE), { recursive: true }); fs.writeFileSync(ACTIVE, JSON.stringify(obj, null, 1)); return true; }
  catch (e) { return false; }
}
function clearActive(benchId) {
  const cur = readActive();
  if (cur && (!benchId || cur.bench_id === benchId)) { try { fs.rmSync(ACTIVE, { force: true }); } catch (e) { /* ok */ } }
}

// ---------------------------------------------------------------- guarda: alvo de bancada NUNCA e' o cliente
function assertNotClient(o) {
  const x = o || {};
  const exe = x.exe ? path.basename(String(x.exe)) : null;
  if (exe && CLIENT_RE.test(exe)) {
    return { ok: false, code: 'BENCH_TARGET_E_CLIENTE', exe, motivo: 'o alvo de bancada NUNCA pode ser o cliente/Studio Roblox' };
  }
  if (x.pid && x.client_pid && Number(x.pid) === Number(x.client_pid)) {
    return { ok: false, code: 'BENCH_TARGET_E_CLIENTE', pid: x.pid, motivo: 'pid informado e o pid do cliente Roblox medido' };
  }
  return { ok: true };
}

// ---------------------------------------------------------------- build do binario (quando ausente)
function ensureBinaries() {
  if (fs.existsSync(TARGET_EXE) && fs.existsSync(PAYLOAD_DLL)) return { ok: true, built: false, exe: TARGET_EXE, dll: PAYLOAD_DLL };
  try {
    fs.mkdirSync(BIN, { recursive: true });
    const out = execFileSync(BASH, [BUILD_SH], { encoding: 'utf8', windowsHide: true, timeout: 240000, maxBuffer: 1 << 24 });
    const ok = fs.existsSync(TARGET_EXE) && fs.existsSync(PAYLOAD_DLL);
    return { ok, built: true, exe: TARGET_EXE, dll: PAYLOAD_DLL, output: String(out).slice(-800) };
  } catch (e) {
    return { ok: false, built: false, error: 'build do alvo de bancada falhou: ' + String((e && e.message) || e).slice(0, 300),
      destrava: 'bash roblox/tool/bench/build_bench.sh' };
  }
}
function shaFile(p) {
  try { const h = crypto.createHash('sha256'); h.update(fs.readFileSync(p)); return h.digest('hex'); }
  catch (e) { return null; }
}

// ---------------------------------------------------------------- ops
// create({ttl_seconds}) -> prepara o run dir com a COPIA do binario (fresca por rodada)
function create(o) {
  const opt = o || {};
  const ttl = Math.max(5, Math.min(MAX_TTL_S, Number(opt.ttl_seconds) || 300));
  const b = ensureBinaries();
  if (!b.ok) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_SEM_BINARIO', detail: b.error || 'binario ausente', destrava: b.destrava };
  const guard = assertNotClient({ exe: opt.exe });
  if (!guard.ok) return Object.assign({ ok: false, exit: 5, verdict: 'instrumento_invalido' }, guard);
  const id = opt.bench_id || benchId();
  const dir = path.join(BASE, id);
  try {
    fs.mkdirSync(dir, { recursive: true });
    const dstExe = path.join(dir, 'hv-bench-target.exe');
    fs.copyFileSync(TARGET_EXE, dstExe);
    if (fs.existsSync(PAYLOAD_DLL)) fs.copyFileSync(PAYLOAD_DLL, path.join(dir, 'hv-bench-payload.dll'));
  } catch (e) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'BENCH_TARGET_DIR_FALHOU', detail: String((e && e.message) || e).slice(0, 200) };
  }
  const dstExe = path.join(dir, 'hv-bench-target.exe');
  const token = opt.token || tokenOf();
  const rec = { kind: 'bench_target', op: 'create', bench_id: id, dir, exe: dstExe, dll: path.join(dir, 'hv-bench-payload.dll'),
    exe_sha256: shaFile(dstExe), token, ttl_s: ttl, at: new Date().toISOString(), ts: nowMs() };
  append(rec);
  TEL.emit('bench_target_create', { bench_id: id, ttl_s: ttl, exe_sha256: rec.exe_sha256, dir: path.basename(dir) });
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'create', bench_id: id, dir, exe: dstExe, dll: rec.dll,
    exe_sha256: rec.exe_sha256, token, ttl_s: ttl, marker: 'hv-bench-target' };
}

// start({bench_id}) -> spawna DETACHED, espera o state.json (health check com deadline, nunca sleep cego)
async function start(o) {
  const opt = o || {};
  const cur = opt.bench_id ? stateOf(opt.bench_id) : null;
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_DESCONHECIDO', bench_id: opt.bench_id || null,
    destrava: 'hv_bench_target op=create antes de start' };
  if (cur.pid && pidAlive(cur.pid)) return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'start', ja_rodando: true, bench_id: cur.bench_id, pid: cur.pid };
  const exe = path.join(cur.dir, 'hv-bench-target.exe');
  const g = assertNotClient({ exe });
  if (!g.ok) return Object.assign({ ok: false, exit: 5, verdict: 'instrumento_invalido' }, g);
  // stdout/stderr do alvo vao para arquivo no run dir (evidencia de fase)
  let outFd = null;
  try { outFd = fs.openSync(path.join(cur.dir, 'stdout.log'), 'a'); } catch (e) { outFd = null; }
  const child = spawn(exe, ['--id', cur.bench_id, '--token', cur.token, '--state-dir', cur.dir, '--ttl-seconds', String(cur.ttl_s)],
    { detached: true, windowsHide: true, stdio: ['ignore', outFd === null ? 'ignore' : outFd, outFd === null ? 'ignore' : outFd] });
  if (outFd !== null) { try { fs.closeSync(outFd); } catch (e) { /* parent copy */ } }
  child.unref();
  // listener de exit: registra o CODIGO REAL da morte (0xC0000005 do crash deliberado aparece aqui)
  child.on('exit', (code, signal) => {
    append({ kind: 'bench_target', op: 'exit', bench_id: cur.bench_id, pid: child.pid, exit_code: code, signal: signal || null, at: new Date().toISOString(), ts: nowMs() });
    TEL.emit('bench_target_exit', { bench_id: cur.bench_id, pid: child.pid, exit_code: code, signal: signal || null });
  });
  child.on('error', (e) => { append({ kind: 'bench_target', op: 'exit', bench_id: cur.bench_id, pid: child.pid, exit_code: null, error: String((e && e.message) || e).slice(0, 120), at: new Date().toISOString(), ts: nowMs() }); });
  // health check: state.json com o MESMO pid (deadline 10 s)
  const deadline = nowMs() + 10000;
  let st = null;
  while (nowMs() < deadline) {
    st = readState(cur.dir);
    if (st && st.marker === 'hv-bench-target' && Number(st.pid) === child.pid) break;
    await new Promise((r) => setTimeout(r, 120));
  }
  if (!st || Number(st.pid) !== child.pid || !pidAlive(child.pid)) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_NAO_SUBIU', pid: child.pid,
      state: st, motivo: 'state.json nao apareceu com o pid do processo (deadline 10 s)', destrava: 'ver stdout.log do run dir' };
  }
  append({ kind: 'bench_target', op: 'start', bench_id: cur.bench_id, pid: child.pid, state: st, at: new Date().toISOString(), ts: nowMs() });
  TEL.emit('bench_target_start', { bench_id: cur.bench_id, pid: child.pid, base: st.base, build: st.build });
  writeActive({ bench_id: cur.bench_id, pid: child.pid, dir: cur.dir, started_at: new Date().toISOString() });
  const t = targetForState(cur.bench_id, cur.dir, st);
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'start', bench_id: cur.bench_id, pid: child.pid,
    state: summaryState(st), target: t, target_id: t ? t.target_id : null };
}

function summaryState(st) {
  if (!st) return null;
  return { marker: st.marker, pid: st.pid, base: st.base, build: st.build, phase: st.phase, ticks: st.ticks,
    pattern_addr: st.pattern_addr, crash_trigger_addr: st.crash_trigger_addr, uptime_ms: st.uptime_ms };
}

// targetForState(benchId, dir, st) -> alvo no MESMO formato do alvo real, com kind=bench
function targetForState(benchId, dir, st) {
  if (!st) return null;
  const exe = path.join(dir, 'hv-bench-target.exe');
  const t = TG.targetFor({ pid: st.pid, base: st.base, build: st.build, exe, sid: 'bench_' + benchId },
    { pid_alive: pidAlive(st.pid), kind: 'bench' });
  if (t) {
    t.kind = 'bench';
    t.bench_id = benchId;
    t.state_dir = dir;
    t.pattern_addr = st.pattern_addr || null;
    t.crash_trigger_addr = st.crash_trigger_addr || null;
    t.crash_magic = st.crash_magic || null;
    t.ttl_s = st.ttl_seconds || null;
  }
  return t;
}

// activeTarget(): o alvo de bancada "corrente" (ACTIVE + pid vivo + state fresh) — usado pelo server
let ACTIVE_CACHE = { at: 0, value: null };
function activeTarget() {
  if (nowMs() - ACTIVE_CACHE.at < 1500) return ACTIVE_CACHE.value;
  let v = null;
  const a = readActive();
  if (a && a.bench_id && a.pid && pidAlive(a.pid)) {
    const st = readState(a.dir);
    if (st && st.marker === 'hv-bench-target' && Number(st.pid) === Number(a.pid)) {
      v = targetForState(a.bench_id, a.dir, st);
    }
  }
  ACTIVE_CACHE = { at: nowMs(), value: v };
  return v;
}

// selecao explicita por chamada: o server define antes de decidir/despachar e limpa depois
let SELECTED = null;
function setSelected(t) { SELECTED = t ? { target: t, at: nowMs() } : null; ACTIVE_CACHE = { at: 0, value: null }; }
function selected(maxAgeMs) {
  const lim = Number.isFinite(maxAgeMs) ? maxAgeMs : 10 * 60 * 1000;
  if (SELECTED && (nowMs() - SELECTED.at) <= lim && SELECTED.target && SELECTED.target.target_id) return SELECTED.target;
  return null;
}

// targetFor({bench_id|pid}): resolve um alvo de bancada por id ou pid (usa ACTIVE/representacao da rodada)
function targetFor(o) {
  const opt = o || {};
  if (opt.bench_id) {
    const cur = stateOf(opt.bench_id);
    if (!cur) return null;
    const st = readState(cur.dir);
    if (!st) return null;
    return targetForState(cur.bench_id, cur.dir, st);
  }
  if (opt.pid) {
    const a = activeTarget();
    if (a && Number(a.components.pid) === Number(opt.pid)) return a;
    const cur = fold().find((x) => Number(x.pid) === Number(opt.pid));
    if (cur) { const st = readState(cur.dir); if (st) return targetForState(cur.bench_id, cur.dir, st); }
  }
  return null;
}

// inspect({bench_id}) -> pid/base/build/hash/regioes/modulos (leitura; nunca escreve no alvo)
async function inspect(o) {
  const opt = o || {};
  const cur = opt.bench_id ? stateOf(opt.bench_id) : null;
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_DESCONHECIDO', bench_id: opt.bench_id || null };
  const st = readState(cur.dir);
  const alive = cur.pid ? pidAlive(cur.pid) : false;
  const t = st ? targetForState(cur.bench_id, cur.dir, st) : null;
  const out = { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'inspect',
    bench_id: cur.bench_id, pid: cur.pid, alive, state: summaryState(st),
    exe: path.join(cur.dir, 'hv-bench-target.exe'), exe_sha256: cur.exe_sha256 || null,
    target_id: t ? t.target_id : null, kind: 'bench', token: cur.token, ttl_s: cur.ttl_s };
  if (alive && opt.regions !== false) {
    try {
      const SURF_MOD = require('./modules.js');
      const mods = SURF_MOD.summary(cur.pid);
      out.modules = { source: mods.source, total: mods.total, returned: mods.returned, truncated: mods.truncated, truncation_reason: mods.truncation_reason, basis: mods.basis };
    } catch (e) { out.modules = { basis: 'unavailable', error: String((e && e.message) || e).slice(0, 120) }; }
  }
  return out;
}

// stop({bench_id}) -> kill garantido (taskkill /f) + verificacao de morte
function stop(o) {
  const opt = o || {};
  const cur = opt.bench_id ? stateOf(opt.bench_id) : null;
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_DESCONHECIDO', bench_id: opt.bench_id || null };
  const pid = cur.pid;
  const wasAlive = pid ? pidAlive(pid) : false;
  if (pid && wasAlive) {
    try { execFileSync('taskkill', ['/pid', String(pid), '/f'], { encoding: 'utf8', windowsHide: true, timeout: 15000 }); } catch (e) { /* ja' morto */ }
  }
  let dead = true;
  const deadline = nowMs() + 5000;
  while (pid && nowMs() < deadline) { if (!pidAlive(pid)) break; }
  dead = pid ? !pidAlive(pid) : true;
  append({ kind: 'bench_target', op: 'stop', bench_id: cur.bench_id, pid, was_alive: wasAlive, dead, at: new Date().toISOString(), ts: nowMs() });
  TEL.emit('bench_target_stop', { bench_id: cur.bench_id, pid, was_alive: wasAlive, dead });
  clearActive(cur.bench_id);
  return { ok: dead, exit: dead ? 0 : 3, verdict: dead ? 'ok' : 'sem_premissa', tool: 'hv_bench_target', op: 'stop',
    bench_id: cur.bench_id, pid, was_alive: wasAlive, dead };
}

// cleanup({bench_id}) -> remove artefatos temporarios do run dir (processo tem de estar morto)
function cleanup(o) {
  const opt = o || {};
  const cur = opt.bench_id ? stateOf(opt.bench_id) : null;
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_DESCONHECIDO', bench_id: opt.bench_id || null };
  if (cur.pid && pidAlive(cur.pid)) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'BENCH_TARGET_VIVO', bench_id: cur.bench_id, pid: cur.pid,
      motivo: 'cleanup exige processo morto (kill garantido primeiro)', destrava: 'hv_bench_target op=stop' };
  }
  let removed = false;
  try { fs.rmSync(cur.dir, { recursive: true, force: true }); removed = true; } catch (e) { /* reporta */ }
  append({ kind: 'bench_target', op: 'cleanup', bench_id: cur.bench_id, dir_removed: removed, at: new Date().toISOString(), ts: nowMs() });
  TEL.emit('bench_target_cleanup', { bench_id: cur.bench_id, dir_removed: removed });
  clearActive(cur.bench_id);
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'cleanup', bench_id: cur.bench_id, dir_removed: removed };
}

// list() -> ativos e encerrados (compacto: a lista nao pode estourar o teto de resposta do MCP)
function list() {
  const all = fold();
  const act = activeTarget();
  const items = all.map((b) => ({
    bench_id: b.bench_id, pid: b.pid, phase: b.phase,
    alive: b.pid ? pidAlive(b.pid) : false,
    is_active: !!(act && act.bench_id === b.bench_id),
    exit_code: b.exit_code === undefined ? null : b.exit_code,
    created_at: b.created_at, cleaned_at: b.cleaned_at || null,
  }));
  const CAP = 40;
  const shown = items.slice(0, CAP);
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_target', op: 'list',
    dir: BASE, registry: REG, active: act ? { bench_id: act.bench_id, target_id: act.target_id, pid: act.components.pid } : null,
    n: items.length, shown_n: shown.length, truncated: items.length > CAP,
    active_n: items.filter((b) => b.alive).length, targets: shown };
}

// observeDeath(bench) -> evidencia do crash: pid morto + fase do state + exit code do registro
function observeDeath(o) {
  const opt = o || {};
  const cur = opt.bench_id ? stateOf(opt.bench_id) : null;
  if (!cur) return { ok: false, error: 'BENCH_TARGET_DESCONHECIDO' };
  const st = readState(cur.dir);
  const alive = cur.pid ? pidAlive(cur.pid) : false;
  const t0 = opt.wait_ms || 0;
  return { ok: true, pid: cur.pid, alive, died: cur.pid ? !alive : null,
    phase: st ? st.phase : null, exit_code: cur.exit_code === undefined ? null : cur.exit_code, exit_at: cur.exit_at || null,
    stdout_tail: readStdBuf(cur.dir), state: summaryState(st), wait_ms: t0 };
}
function readStdBuf(dir) {
  try {
    const t = fs.readFileSync(path.join(dir, 'stdout.log'), 'utf8').split(/\r?\n/).filter(Boolean);
    return t.slice(-6);
  } catch (e) { return []; }
}

// waitDeath(bench_id, timeout_ms) -> espera a morte do processo (deadline de verdade, sem sleep cego)
async function waitDeath(benchId, timeoutMs) {
  const cur = stateOf(benchId);
  if (!cur) return { ok: false, error: 'BENCH_TARGET_DESCONHECIDO' };
  const deadline = nowMs() + (Number(timeoutMs) || 15000);
  while (nowMs() < deadline) {
    if (cur.pid && !pidAlive(cur.pid)) return { ok: true, died: true, ms: (Number(timeoutMs) || 15000) - (deadline - nowMs()) };
    await new Promise((r) => setTimeout(r, 150));
  }
  return { ok: true, died: cur.pid ? !pidAlive(cur.pid) : null, timeout: true };
}

module.exports = {
  BASE, BIN, TARGET_EXE, PAYLOAD_DLL, PROOF_DIR, REG, ACTIVE, BUILD_SH,
  benchId, readAll, fold, stateOf, readState, readActive, writeActive, clearActive,
  assertNotClient, ensureBinaries, shaFile, create, start, inspect, stop, cleanup, list,
  targetForState, targetFor, activeTarget, setSelected, selected, observeDeath, waitDeath, pidAlive, summaryState,
  MAX_TTL_S,
};
