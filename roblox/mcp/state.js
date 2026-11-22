// state.js — estado de injeção + escrita segura para o MCP do HV-2.
// Tudo aqui mede; nada adivinha. Escrever no alvo SEMPRE passa por hv_mem.exe (backup + verify + undo).
require('./silent.js');   // SEMPRE primeiro: nenhum filho abre console (silent.js)
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');
const { execFileSync, spawn } = require('node:child_process');
const TG = require('./target.js');   // v1.60 E1: identidade do alvo (a prova tem de ser do MESMO pid)

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const MEM = path.join(HV_ROOT, 'hv_mem.exe');
const LOAD = path.join(HV_ROOT, 'hv_load.exe');
const PATCH = path.join(HV_ROOT, 'hv_patch.exe');
const PROOF = path.join(HV_ROOT, 'inject-proof.log');
const LEDGER = path.join(HV_ROOT, 'backups', 'ledger.jsonl');
const INJLOG = path.join(HV_ROOT, 'injections.jsonl');
const EVENTS = path.join(HV_ROOT, 'crash', 'events.jsonl');
const WATCH = path.join(HV_ROOT, 'hv_watch.exe');
const WATCHPID = path.join(HV_ROOT, 'crash', 'watch.pid.json');
const LOCAL = process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local');

function run(bin, args, timeout = 60000) {
  try {
    const out = execFileSync(bin, args.map(String), { encoding: 'utf8', timeout, windowsHide: true, maxBuffer: 1 << 24 });
    const line = out.split(/\r?\n/).filter((l) => l.trim().startsWith('{')).pop();
    return line ? JSON.parse(line) : { ok: false, error: 'sem JSON', raw: out.slice(0, 6000) };
  } catch (e) {
    const out = String((e && e.stdout) || '');
    const line = out.split(/\r?\n/).filter((l) => l.trim().startsWith('{')).pop();
    if (line) { try { return JSON.parse(line); } catch { } }
    return { ok: false, error: String((e && e.message) || e) };
  }
}

function clientPids() {
  try {
    const out = execFileSync('tasklist', ['/fi', 'imagename eq RobloxPlayerBeta.exe', '/fo', 'csv', '/nh'],
      { encoding: 'utf8', timeout: 20000, windowsHide: true });
    return out.split(/\r?\n/).map((l) => l.split('","')[1]).filter((s) => s && /^\d+$/.test(s)).map(Number);
  } catch { return []; }
}

function pickPid(pid) {
  if (pid) return Number(pid);
  const ps = clientPids();
  if (ps.length === 1) return ps[0];
  if (!ps.length) return 0;
  return ps.sort((a, b) => b - a)[0];   // mais recente
}

// v1.60 E1: o alvo do MCP e' a sessao medida pelo hv2ctl (pid/base/build/sid/exe). Escrever num pid
// DIFERENTE nao tem prova vinculada — era exatamente o defeito "hv_mem_write pid 8360, proof pid 3976".
// Sem alvo conhecido (bind ausente) o comportamento antigo e' preservado para nao quebrar teste isolado.
let STATE_TARGET = null;
function bindTarget(fn) { STATE_TARGET = fn; }
function curTarget() { try { return STATE_TARGET ? (STATE_TARGET() || null) : null; } catch (e) { return null; } }
function targetPid() { const t = curTarget(); return t && t.components ? t.components.pid : null; }
function targetErr(tool, pid) {
  const t = curTarget();
  if (!t || !t.target_id) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_AUSENTE', tool, pid,
      target_present: false, target_touched: false,
      destrava: 'medir a sessao com hv_smap (cliente aberto): sem alvo nao existe prova vinculada' };
  }
  return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_MISMATCH', tool, pid,
    target_pid: t.components.pid, target_id: t.target_id, target_present: !!t.target_present, target_touched: false,
    motivo: 'pid pedido != pid do alvo medido: a prova seria de outro processo (o defeito que a E1 fecha)',
    destrava: 'usar o pid do alvo (hv_target) ou reabrir a sessao no cliente desejado' };
}
function resolvePid(opts, tool) {
  // E4: alvo de BANCADA declarado no proprio opts (__target) vale como alvo do pid — mesmo vinculo do alvo real
  const bt = opts && opts.__target;
  if (bt && bt.components && bt.components.pid) {
    const want = (opts.pid === undefined || opts.pid === null) ? bt.components.pid : Number(opts.pid);
    if (Number(bt.components.pid) !== want) return { err: targetErr(tool, want) };
    return { pid: bt.components.pid, bench: bt.kind === 'bench' ? bt : null };
  }
  const tp = targetPid();   // alvo EFETIVO: bancada selecionada OU sessao de producao
  if (opts.pid !== undefined && opts.pid !== null) {
    const pid = Number(opts.pid);
    if (tp && pid !== Number(tp)) return { err: targetErr(tool, pid) };
    return { pid: pid || pickPid(undefined) };
  }
  // sem pid explicito: se ha' alvo efetivo, E' ele (producao usa a mesma sessao de sempre; bancada usa o pid da bancada)
  if (tp) return { pid: Number(tp) };
  const pid = pickPid(undefined);
  if (!pid) return { err: { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_AUSENTE', tool, target_touched: false, destrava: 'abrir o cliente (Fishstrap)' } };
  return { pid };
}

function parseProof() {
  try {
    const t = fs.readFileSync(PROOF, 'utf8');
    const o = {};
    for (const line of t.split(/\r?\n/)) {
      const m = line.match(/^([a-z_0-9]+)=(.*)$/i);
      if (m) o[m[1]] = m[2];
      else if (line.trim()) o[line.trim()] = true;
    }
    try { o._mtime = fs.statSync(PROOF).mtime.toISOString(); } catch { }
    return o;
  } catch { return null; }
}

function tailJsonl(file, n) {
  try {
    const lines = fs.readFileSync(file, 'utf8').split(/\r?\n/).filter(Boolean);
    return lines.slice(-n).map((l) => { try { return JSON.parse(l); } catch { return { raw: l }; } });
  } catch { return []; }
}

function crashInfo() {
  const out = { minidumps: [], clientCrashes: [] };
  for (const [dir, key] of [[path.join('C:\\Windows', 'Minidump'), 'minidumps'],
                            [path.join(LOCAL, 'Roblox', 'logs', 'crashes'), 'clientCrashes']]) {
    try {
      const st = fs.readdirSync(dir).map((f) => {
        const p = path.join(dir, f); const s = fs.statSync(p);
        return { file: f, size: s.size, mtime: s.mtime.toISOString() };
      }).sort((a, b) => (a.mtime < b.mtime ? 1 : -1)).slice(0, 5);
      out[key] = st;
    } catch { }
  }
  const RobloxCrashHandler = (() => {
    try {
      const dir = path.join(LOCAL, 'Roblox', 'logs');
      return fs.readdirSync(dir).filter((f) => /CrashHandler/i.test(f))
        .map((f) => { const s = fs.statSync(path.join(dir, f)); return { file: f, mtime: s.mtime.toISOString() }; })
        .sort((a, b) => (a.mtime < b.mtime ? 1 : -1)).slice(0, 3);
    } catch { return []; }
  })();
  out.crashHandlerLogs = RobloxCrashHandler;
  return out;
}

function pstate(opts = {}) {
  const pr = resolvePid(opts, 'hv_pstate');
  if (pr.err) return Object.assign({ hv_root: HV_ROOT, clients: clientPids(), pid: 0, crash: crashInfo() }, pr.err);
  const pid = pr.pid;
  const tg = curTarget();
  const r = { ok: true, hv_root: HV_ROOT, clients: clientPids(), pid, target_id: (tg && tg.target_id) || null, target_present: !!(tg && tg.target_present) };
  // E4: fonte CANONICA de modulos (EnumProcessModulesEx) — nunca lista parcial apresentada como completa
  try {
    const MODS = require('./modules.js');
    const full = MODS.list(pid, { hash: false });
    r.modules = { ok: !!full.ok, basis: full.basis, source: full.source,
      total: full.total, returned: full.returned, truncated: full.truncated, truncation_reason: full.truncation_reason,
      names: (full.modules || []).slice(0, 64).map((m) => m.name), names_shown: Math.min(64, (full.modules || []).length),
      error: full.error || null };
  } catch (e) { r.modules = { ok: false, error: String((e && e.message) || e).slice(0, 140) }; }
  r.entry = run(MEM, ['peek', pid, 'user32.dll!PeekMessageW']);
  r.proof = parseProof();
  r.ledger_tail = tailJsonl(LEDGER, 5);
  r.injections_tail = tailJsonl(INJLOG, 5);
  r.crash = crashInfo();
  // leitura coerente: quem esta com o hook?
  const kind = (r.entry && r.entry.kind) || '?';
  r.diagnosis = {
    entry_kind: kind,
    hook_present: kind === 'patch14-nosso' || kind === 'jmp-rel32 (MinHook)',
    proof_age_s: r.proof && r.proof._mtime ? Math.round((Date.now() - Date.parse(r.proof._mtime)) / 1000) : null,
    ticks: r.proof && r.proof.ticks ? Number(r.proof.ticks) : null,
    engine: r.proof && r.proof.hook_engine ? r.proof.hook_engine : null,
    note: kind === 'prologo-original' ? 'sem hook no entry: injecao nao instalada ou ja removida'
        : kind === 'patch14-nosso' ? 'bootstrap nosso presente'
        : kind === 'jmp-rel32 (MinHook)' ? 'regime do MinHook presente' : 'layout desconhecido',
  };
  return r;
}

function memRead(opts) {
  const pr = resolvePid(opts, 'hv_mem_read');
  if (pr.err) return pr.err;
  const pid = pr.pid;
  const bt = (pr && pr.bench) || null;
  const tid = (bt && bt.target_id) || (curTarget() || {}).target_id || null;
  const tkind = (bt && bt.kind) || null;
  if (opts.export) return Object.assign({ target_id: tid, target_kind: tkind }, run(MEM, ['peek', pid, opts.export]));
  if (!opts.va) return { ok: false, error: 'informe va ou export' };
  return Object.assign({ target_id: tid, target_kind: tkind }, run(MEM, ['read', pid, opts.va, opts.n || 32]));
}

// escrita segura: dry-run por padrao; backup+verify+ledger quando confirm=true
function memWrite(opts) {
  const pr = resolvePid(opts, 'hv_mem_write');
  if (pr.err) return pr.err;
  const pid = pr.pid;
  if (!opts.va || !opts.hex) return { ok: false, error: 'informe va e hex' };
  const args = ['write', pid, opts.va, String(opts.hex).replace(/\s+/g, '')];
  if (opts.confirm === true) args.push('--confirm');
  const r = run(MEM, args);
  r.dry_run = opts.confirm !== true;
  const bt = (pr && pr.bench) || null;
  r.target_id = (bt && bt.target_id) || (curTarget() || {}).target_id || null;
  r.target_kind = (bt && bt.kind) || null;
  r.target_pid = pid;
  return r;
}

function memUndo(opts) {
  if (!opts.id) return { ok: false, error: 'informe id' };
  return run(MEM, ['undo', opts.id]);
}

// roda o injetor e registra no ledger de injecoes (rastreabilidade entre sessoes)
function parseHuman(out) {
  const o = {};
  if (!out) return o;
  const g = (re) => { const m = out.match(re); return m ? m[1] : undefined; };
  o.hook = g(/hook em (0x[0-9A-Fa-f]+)/);
  o.target = g(/PATCH instalado em (0x[0-9A-Fa-f]+)/);
  o.detour = g(/-> (0x[0-9A-Fa-f]+)/);
  o.stolen = g(/stolen=(\d+)/);
  o.imports_ok = g(/imports resolvidos=(\d+)/);
  o.imports_missing = g(/faltando=(\d+)/);
  o.ticks_400 = g(/TICKS 400ms=(\d+)/);
  o.ticks_1600 = g(/1600ms=(\d+)/);
  o.dllmain = g(/dllmain_rodou=(\d+)/);
  o.magic = g(/MAGIC=0x([0-9A-Fa-f]+)/);
  o.magic_ok = /EXECUTOU NO ALVO/.test(out);
  o.patch_confirmed = /patch confirmado na memoria do alvo/.test(out);
  o.reverted = /PATCH REVERTIDO/.test(out);
  o.fail = g(/FAIL ([^\r\n]+)/);
  return o;
}

function inject(opts) {
  const pr = resolvePid(opts, 'hv_inject');
  if (pr.err) return pr.err;
  const pid = pr.pid;
  const tg = curTarget();
  const which = opts.which || 'load';
  const extra = Array.isArray(opts.args) ? opts.args.map(String) : [];
  let r;
  let raw = '';
  if (which === 'load') {
    const dll = opts.dll || path.join(HV_ROOT, 'mo-client.dll');
    r = run(LOAD, [String(pid), dll, opts.export || 'user32.dll!PeekMessageW', ...extra], opts.timeout_ms || 120000);
  } else {
    r = run(PATCH, [String(pid), opts.export || 'user32.dll!PeekMessageW', ...extra], opts.timeout_ms || 120000);
  }
  raw = r.raw || '';
  const parsed = parseHuman(raw);
  let ok = r.ok !== false && !parsed.fail;
  let verdictBasis = r.ok === false ? (r.error === 'sem JSON' ? 'marcadores-raw' : 'erro-transporte') : 'json';
  if (r.ok === false && r.error === 'sem JSON' && raw) {
    // E4: hv_load NAO emite JSON (contrato humano). O veredito sai de marcadores MEDIDOS do injetor,
    // nunca de "rodou sem exception": patch instalado + readback confirmado + sem FAIL/ABORTA.
    ok = !parsed.fail && /PATCH instalado em 0x[0-9A-Fa-f]+/i.test(raw) && /readback patch:.*confirmado/i.test(raw) && !/ABORTA/i.test(raw);
  }
  const rec = { at: new Date().toISOString(), pid, which, args: extra, ok, parsed, error: r.error, raw: raw.slice(0, 4000),
    target_id: (tg && tg.target_id) || null, target_present: !!(tg && tg.target_present) };
  try {
    fs.appendFileSync(INJLOG, JSON.stringify(rec) + '\n');
  } catch { }
  const proof = parseProof();
  const tgt = opts.__target || tg || null;
  return { ok, parsed, injector_verdict: { ok, basis: verdictBasis, fail: parsed.fail || null },
    injector_error: r.error, proof, target_id: (tgt && tgt.target_id) || null,
    target_kind: (tgt && tgt.kind) || null,
    entry_after: run(MEM, ['peek', pid, 'user32.dll!PeekMessageW']) };
}

function report() {
  const s = pstate({});
  return {
    ok: s.ok,
    when: new Date().toISOString(),
    clients: s.clients,
    pid: s.pid,
    diagnosis: s.diagnosis,
    modules_ok: !!(s.modules && s.modules.ok),
    proof: s.proof,
    last_injections: s.injections_tail,
    last_writes: s.ledger_tail,
    crash: s.crash,
  };
}

module.exports = { pstate, memRead, memWrite, memUndo, inject, report, crashInfo, parseProof, pickPid, clientPids, bindTarget };

// ---------------- linha do tempo unificada ----------------
// Junta: eventos do watcher (exit/stall), registros de crash do payload (exc-*.json),
// minidumps, WER do Windows e o heartbeat (inject-proof.log). Ordenado por tempo, com veredito.
function events(opts = {}) {
  const n = Math.min(opts.tail || 40, 500);
  const rows = [];
  // 1. eventos do watcher
  for (const e of tailJsonl(EVENTS, 200)) if (e && e.at) rows.push({ t: e.at, kind: e.event, src: 'watcher', e });
  // 2. crash records do payload
  try {
    const dir = path.join(HV_ROOT, 'crash');
    for (const f of fs.readdirSync(dir).filter((x) => /^exc-.*\.json$/.test(x))) {
      const p = path.join(dir, f);
      try {
        const j = JSON.parse(fs.readFileSync(p, 'utf8'));
        rows.push({ t: j.at || fs.statSync(p).mtime.toISOString(), kind: 'crash', src: 'payload', e: j });
      } catch { }
    }
  } catch { }
  // 3. minidumps (BSOD/WER) e crashes do cliente
  for (const k of ['minidumps', 'clientCrashes']) {
    for (const f of (crashInfo()[k] || [])) rows.push({ t: f.mtime, kind: k === 'minidumps' ? 'bsod-dump' : 'client-crash-file', src: 'windows', e: f });
  }
  // 4. WER: Faulting module do processo (fonte independente dos prints do cliente)
  try {
    const out = execFileSync('wevtutil', ['qe', 'Application', '/q:*[System[(EventID=1000)]]', '/c:5', '/rd:true', '/f:text'], { encoding: 'utf8', timeout: 20000, windowsHide: true });
    const blocks = out.split(/\r?\n\r?\n/);
    for (const b of blocks) {
      if (!/RobloxPlayerBeta|victim/i.test(b)) continue;
      const date = (b.match(/Date:\s*(\S+)/) || [])[1];
      const fault = (b.match(/Faulting application name:\s*([^,\r\n]+)/) || [])[1];
      const mod = (b.match(/Faulting module name:\s*([^,\r\n]+)/) || [])[1];
      const code = (b.match(/Exception code:\s*(0x[0-9A-Fa-f]+)/) || [])[1];
      const off = (b.match(/Fault offset:\s*(0x[0-9A-Fa-f]+)/) || [])[1];
      rows.push({ t: date ? new Date(date).toISOString() : new Date().toISOString(), kind: 'wer-crash', src: 'windows', e: { faulting: fault, module: mod, code, offset: off } });
    }
  } catch { }
  rows.sort((a, b) => (a.t < b.t ? 1 : -1));
  const picked = rows.slice(0, n);

  // veredito: estado atual + ultimo evento relevante
  const pid = pickPid(opts.pid);
  const proof = parseProof();
  const age = proof && proof._mtime ? Math.round((Date.now() - Date.parse(proof._mtime)) / 1000) : null;
  let verdict = 'sem-cliente';
  if (pid) {
    const lastExit = picked.find((r) => r.kind === 'exit');
    const lastCrash = picked.find((r) => r.kind === 'crash' || r.kind === 'wer-crash');
    if (age !== null && age <= 5) verdict = 'vivo-e-batendo';
    else if (lastCrash) verdict = 'crash-registrado';
    else if (age !== null && age > 5) verdict = 'vivo-sem-batida (stall)';
    else verdict = 'vivo-sem-heartbeat';
    if (lastExit && (!proof || age === null)) verdict = 'morreu (exit registrado)';
  }
  return { ok: true, verdict, pid, heartbeat_age_s: age, counts: picked.reduce((a, r) => (a[r.kind] = (a[r.kind] || 0) + 1, a), {}), events: picked };
}
module.exports.events = events;

// ---------------- watcher ----------------
function watch(opts = {}) {
  const action = opts.action || 'start';
  let state = null;
  try { state = JSON.parse(fs.readFileSync(WATCHPID, 'utf8')); } catch { }
  if (action === 'status') {
    if (!state) return { ok: true, running: false, note: 'nenhum watcher registrado' };
    let alive = false;
    try {
      const out = execFileSync('tasklist', ['/fi', `pid eq ${state.watch_pid}`, '/fo', 'csv', '/nh'], { encoding: 'utf8', timeout: 15000, windowsHide: true });
      alive = out.includes(String(state.watch_pid));
    } catch { }
    return { ok: true, running: alive, watching_pid: state.pid, watch_pid: state.watch_pid, since: state.at, events: 'C:/hv/crash/events.jsonl' };
  }
  if (action === 'stop') {
    if (!state) return { ok: true, running: false };
    try { execFileSync('taskkill', ['/pid', String(state.watch_pid), '/f'], { timeout: 15000, windowsHide: true }); } catch { }
    try { fs.unlinkSync(WATCHPID); } catch { }
    return { ok: true, stopped: state.watch_pid };
  }
  const pid = pickPid(opts.pid);
  if (!pid) return { ok: false, error: 'sem cliente' };
  if (state && state.pid === pid) {
    const st = watch({ action: 'status' });
    if (st.running) return { ok: true, already: true, ...st };
  }
  try { fs.mkdirSync(path.join(HV_ROOT, 'crash'), { recursive: true }); } catch { }
  const child = spawn(WATCH, [String(pid), '--stall-sec', String(opts.stall_sec || 20)],
    { detached: true, stdio: 'ignore', windowsHide: true });
  child.unref();
  try { fs.writeFileSync(WATCHPID, JSON.stringify({ pid, watch_pid: child.pid, at: new Date().toISOString() })); } catch { }
  return { ok: true, watching: pid, watch_pid: child.pid, stall_sec: opts.stall_sec || 20, events: 'C:/hv/crash/events.jsonl' };
}
module.exports.watch = watch;