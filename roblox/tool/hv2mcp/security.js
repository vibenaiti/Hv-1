// security.js — v1.60 E1: SNAPSHOT DE SEGURANCA do ambiente + veredito de 4 estados.
//
// Defeito medido que isto fecha: hv_doctor devolvia verdict:"ok" com DOIS bugchecks 0x50 no log do dia
// e o cliente fechado. "ok" era sinonimo de "nao perguntei". Aqui cada fato carrega
// {value, source, captured_at, age_ms, freshness, ttl_ms, evidence_ref} e o veredito e' funcao PURA
// dos fatos medidos (testavel sem tocar o ambiente).
//
// Estados: ok | degraded | blocked | unknown. Regra dura: dado que nao pode ser lido -> unknown, nunca ok.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { spawn } = require('node:child_process');
const FR = require('./freshness.js');
const TG = require('./target.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const LOCAL = process.env.LOCALAPPDATA || path.join(process.env.USERPROFILE || 'C:\\Users\\Administrator', 'AppData', 'Local');

// limiares do veredito (nomeados, nao magicos)
const BLOCK_BUGCHECK_MS = 15 * 60 * 1000;      // bugcheck ha' menos de 15 min -> blocked
const RECENT_BUGCHECK_MS = 24 * 60 * 60 * 1000; // bugcheck em 24 h -> nunca ok
const TTL_MITIGATIONS = 60 * 1000;
const TTL_REGISTRY = 10 * 60 * 1000;
const TTL_BCD = 10 * 60 * 1000;
const TTL_DRIVERS = 5 * 60 * 1000;
const TTL_BUGCHECK = 60 * 1000;
const TTL_MINIDUMP = 60 * 1000;
const TTL_SUITES = 30 * 1000;
const TTL_CANON = 30 * 1000;

// ---------------------------------------------------------------- exec assincrono (doctor < 3 s com tudo)
function ax(file, args, opts) {
  const o = opts || {};
  const t0 = Date.now();
  return new Promise((resolve) => {
    let out = '', err = '', settled = false;
    let ch;
    const fin = (r) => { if (settled) return; settled = true; resolve(Object.assign({ ms: Date.now() - t0 }, r)); };
    try {
      ch = spawn(file, args, { windowsHide: true, cwd: o.cwd || undefined, env: o.env || process.env });
    } catch (e) { return fin({ exit: -1, out, err, error: String((e && e.message) || e) }); }
    const tt = setTimeout(() => { try { ch.kill(); } catch (e) { /* ja' morreu */ } }, o.timeout_ms || 8000);
    if (ch.stdout) ch.stdout.on('data', (d) => { out += d.toString(); if (out.length > (o.max || 1 << 22)) out = out.slice(0, o.max || 1 << 22); });
    if (ch.stderr) ch.stderr.on('data', (d) => { err += d.toString(); });
    ch.on('error', (e) => { clearTimeout(tt); fin({ exit: -1, out, err, error: String((e && e.message) || e) }); });
    ch.on('close', (code) => { clearTimeout(tt); fin({ exit: typeof code === 'number' ? code : -1, out, err }); });
  });
}

function field(o) {
  const f = FR.cacheState(o);
  return { value: f.value, source: f.source, captured_at: f.captured_at, age_ms: f.age_ms, ttl_ms: f.ttl_ms,
    freshness: f.freshness, state: f.state, staleness: f.staleness, invalid_reason: f.invalid_reason,
    evidence_ref: f.evidence_ref || null, warning: f.warning || null };
}

// ---------------------------------------------------------------- CSV com virgula dentro de aspas
function csvLines(txt) {
  const rows = [];
  for (const line of String(txt || '').split(/\r?\n/)) {
    const t = line.trim();
    if (!t.startsWith('"')) continue;
    const cells = [];
    let cur = '', q = false;
    for (let i = 0; i < t.length; i++) {
      const c = t[i];
      if (c === '"') { if (q && t[i + 1] === '"') { cur += '"'; i++; } else q = !q; continue; }
      if (c === ',' && !q) { cells.push(cur); cur = ''; continue; }
      cur += c;
    }
    cells.push(cur);
    rows.push(cells);
  }
  return rows;
}

// ---------------------------------------------------------------- coletores
async function collectRegistry() {
  const now = Date.now();
  return Promise.all([
    ax('reg', ['query', 'HKLM\\SYSTEM\\CurrentControlSet\\Control\\DeviceGuard'], { timeout_ms: 6000 }),
    ax('reg', ['query', 'HKLM\\SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity'], { timeout_ms: 6000 }),
  ]).then(([g, s]) => {
    const read = (txt, name) => {
      const m = new RegExp(String(name).replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '\\s+REG_\\w+\\s+(.+)').exec(txt || '');
      return m ? m[1].trim() : null;
    };
    const vbs = read(g.out, 'EnableVirtualizationBasedSecurity');
    const hvciEnabled = read(s.out, 'Enabled');
    const locked = read(s.out, 'Locked');
    const hvciOn = hvciEnabled !== null ? hvciEnabled === '0x1' : null;   // ausencia NAO e' "ligado"
    return {
      vbs: field({ value: vbs === null ? null : vbs === '0x1', source: 'reg:DeviceGuard', captured_at: now, ttl_ms: TTL_REGISTRY,
        evidence_ref: 'reg:HKLM\\SYSTEM\\CurrentControlSet\\Control\\DeviceGuard',
        why: vbs === null ? 'EnableVirtualizationBasedSecurity ausente' : null,
        invalid_reason: vbs === null ? 'chave ausente: VBS nao configurado (nao e o mesmo que desligado por medicao)' : null }),
      hvci: field({ value: hvciOn, source: 'reg:DeviceGuard\\Scenarios\\HVCI', captured_at: now, ttl_ms: TTL_REGISTRY,
        evidence_ref: 'reg:HKLM\\SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity',
        why: hvciOn === null ? 'valor Enabled ausente (HVCI nao habilitado)' : null,
        invalid_reason: hvciOn === null && vbs === '0x0' ? null : null }),
      hvci_locked: locked === null ? null : locked === '0x1',
      hvci_enabled_value: hvciEnabled,
    };
  });
}

async function collectBcd() {
  const now = Date.now();
  const r = await ax('bcdedit', ['/enum', '{current}'], { timeout_ms: 6000 });
  const txt = String(r.out || '');
  const val = (name) => {
    const m = new RegExp('^\\s*' + name + '\\s+(.+)$', 'mi').exec(txt);
    return m ? m[1].trim() : null;
  };
  const hyper = val('hypervisorlaunchtype');
  const debug = val('debug');
  const hvdebug = val('hypervisordebug');
  const dbgsettings = val('dbgsettings');
  const kdnetOn = /^yes$/i.test(debug || '') || /^yes$/i.test(hvdebug || '');
  return {
    source_ok: r.exit === 0 && txt.length > 0,
    hypervisor: field({ value: hyper || 'off (ausente)', source: 'bcdedit:{current}', captured_at: now, ttl_ms: TTL_BCD, evidence_ref: 'bcdedit:{current}' }),
    debug: field({ value: debug || 'off (ausente)', source: 'bcdedit:{current}', captured_at: now, ttl_ms: TTL_BCD, evidence_ref: 'bcdedit:{current}' }),
    hypervisordebug: field({ value: hvdebug || 'off (ausente)', source: 'bcdedit:{current}', captured_at: now, ttl_ms: TTL_BCD, evidence_ref: 'bcdedit:{current}' }),
    dbgsettings: dbgsettings || null,
    kdnet_enabled: kdnetOn,
    kdnet: field({ value: kdnetOn, source: 'bcdedit:{current} (debug/hypervisordebug)', captured_at: now, ttl_ms: TTL_BCD,
      evidence_ref: 'bcdedit:{current}' }),
    error: r.exit === 0 ? null : 'bcdedit exit ' + r.exit + (r.error ? ' (' + r.error + ')' : ''),
  };
}

// EventID 1001 = WER-SystemErrorReporting: "The bugcheck was: 0x00000050 (p1,p2,p3,p4)".
// XML de proposito: o campo Date: do /f:text e' hora LOCAL rotulada Z (armadilha medida).
async function collectBugchecks(now, windowMs) {
  const t0 = Date.now();
  const r = await ax('wevtutil', ['qe', 'System', '/q:*[System[(EventID=1001)]]', '/c:20', '/rd:true', '/f:xml'],
    { timeout_ms: 9000, max: 1 << 21 });
  if (r.exit !== 0) {
    return { ok: false, error: 'wevtutil exit ' + r.exit + (r.error ? ' (' + r.error + ')' : ''), events: [], n_recent: null, latest_age_ms: null,
      field: field({ value: null, source: 'wevtutil:System/1001', captured_at: now, ttl_ms: TTL_BUGCHECK, evidence_ref: 'event:System/1001',
        invalid_reason: 'log ilegivel: nao sei se houve bugcheck (nunca ok)' }) };
  }
  const events = [];
  const chunks = String(r.out || '').split('<Event ').slice(1);
  for (const c of chunks) {
    const time = /SystemTime=(?:"|')([^"']+)(?:"|')/.exec(c);
    const rid = /<EventRecordID>(\d+)<\/EventRecordID>/.exec(c);
    const p1 = /<Data Name=(?:"|')param1(?:"|')>([^<]*)<\/Data>/.exec(c);
    const p2 = /<Data Name=(?:"|')param2(?:"|')>([^<]*)<\/Data>/.exec(c);
    const p3 = /<Data Name=(?:"|')param3(?:"|')>([^<]*)<\/Data>/.exec(c);
    if (!p1) continue;
    const txt = p1[1];
    const code = /(0x[0-9a-fA-F]{8})\s*\(/.exec(txt);
    const ps = /\(([^)]*)\)/.exec(txt);
    const params = ps ? ps[1].split(',').map((x) => x.trim()) : [];
    const at = time ? Date.parse(time[1]) : null;
    events.push({
      code: code ? code[1].toLowerCase() : null, params,
      at_utc: time ? time[1] : null, age_ms: at === null ? null : Math.max(0, now - at),
      dump_path: p2 ? p2[1] : null, report_id: p3 ? p3[1] : null,
      evidence_ref: 'event:System/1001#' + (rid ? rid[1] : '?'),
    });
  }
  const recent = events.filter((e) => e.age_ms !== null && e.age_ms <= (windowMs || RECENT_BUGCHECK_MS));
  const latest = recent.length ? recent.reduce((a, b) => (a.age_ms < b.age_ms ? a : b)) : null;
  return {
    ok: true, events, n_listed: events.length, n_recent: recent.length,
    latest_age_ms: latest ? latest.age_ms : null,
    latest: latest || null, window_ms: windowMs || RECENT_BUGCHECK_MS, ms: Date.now() - t0,
    field: field({ value: recent.length, source: 'live (wevtutil System/1001)',
      captured_at: now, ttl_ms: TTL_BUGCHECK, evidence_ref: latest ? latest.evidence_ref : 'event:System/1001',
      invalid_reason: recent.length ? null : null }),
  };
}

// driverquery /v: col 1 nome, 2 display, 5 start mode, 6 state, 14 caminho.
// "relevantes" = estado Running e (nao-Microsoft OU prefixo de virtualizacao/depuracao). A lista
// completa nao entra: o doctor e' resumo, o detalhe fica em hv_crash_analyze/evidencias.
const DRIVER_RE = /(^|\\)(hv|vbox|vmware|vms|virtualbox|e1|kd|dbk|hvci|ci|wdscore|sandbox|hyper|vioc|netbt|npcap|winpcap|npf)/i;
async function collectDrivers() {
  const now = Date.now();
  const r = await ax('driverquery', ['/v', '/fo', 'csv', '/nh'], { timeout_ms: 12000, max: 1 << 23 });
  if (r.exit !== 0) {
    return { ok: false, error: 'driverquery exit ' + r.exit, n_total: null, n_running: null, relevant: [],
      field: field({ value: null, source: 'driverquery /v', captured_at: now, ttl_ms: TTL_DRIVERS, evidence_ref: 'cmd:driverquery:/v',
        invalid_reason: 'driverquery ilegivel' }) };
  }
  const rows = csvLines(r.out);
  let running = 0;
  const relevant = [];
  for (const c of rows) {
    if (!c[0]) continue;
    const state = (c[5] || '').trim();
    if (state !== 'Running') continue;
    running++;
    const name = c[0].trim(); const file = (c[13] || '').trim();
    const microsoft = /^Microsoft /i.test((c[1] || '').trim());
    if (DRIVER_RE.test(name) || DRIVER_RE.test(file) || !microsoft) {
      relevant.push({ name, state, start: (c[4] || '').trim(), path: file ? path.basename(file) : null, microsoft });
    }
  }
  return {
    ok: true, n_total: rows.length, n_running: running, relevant: relevant.slice(0, 80), n_relevant: relevant.length,
    filter: String(DRIVER_RE),
    field: field({ value: running, source: 'live (driverquery /v)', captured_at: now, ttl_ms: TTL_DRIVERS, evidence_ref: 'cmd:driverquery:/v' }),
  };
}

// Get-ProcessMitigation -Id <pid>: mitigações EFETIVAS do processo alvo (Running Process).
async function collectMitigations(pid) {
  const now = Date.now();
  if (!pid) return { ok: false, error: 'sem pid alvo', sections: {}, field: field({ value: null, source: 'Get-ProcessMitigation', captured_at: null, ttl_ms: TTL_MITIGATIONS, evidence_ref: null, why: 'sem pid alvo' }) };
  const r = await ax('powershell', ['-NoProfile', '-NonInteractive', '-Command', 'Get-ProcessMitigation -Id ' + Number(pid)],
    { timeout_ms: 12000, max: 1 << 22 });
  const txt = String(r.out || '');
  if (r.exit !== 0 || !/ProcessName/.test(txt)) {
    return { ok: false, error: 'Get-ProcessMitigation exit ' + r.exit + (r.error ? ' (' + r.error + ')' : ''), sections: {},
      field: field({ value: null, source: 'Get-ProcessMitigation', captured_at: now, ttl_ms: TTL_MITIGATIONS, evidence_ref: 'cmd:powershell:Get-ProcessMitigation',
        invalid_reason: 'mitigacoes do alvo nao medidas' }) };
  }
  const sections = {};
  let cur = '(top)';
  for (const line of txt.split(/\r?\n/)) {
    if (!line.trim()) continue;
    const sec = /^([A-Za-z][A-Za-z0-9 _]*):\s*$/.exec(line);
    if (sec) { cur = sec[1].trim(); sections[cur] = sections[cur] || {}; continue; }
    const kv = /^\s{2,}([A-Za-z0-9_]+)\s+:\s+(.+)$/.exec(line);
    if (kv) { sections[cur] = sections[cur] || {}; sections[cur][kv[1]] = kv[2].trim(); continue; }
    const top = /^([A-Za-z]+)\s+:\s+(.+)$/.exec(line);
    if (top) { sections[cur] = sections[cur] || {}; sections[cur][top[1]] = top[2].trim(); }
  }
  const pick = (sec, key) => (sections[sec] && sections[sec][key]) || null;
  const on = (v) => (v === 'ON' ? true : v === 'OFF' ? false : null);
  const summary = {
    dep: on(pick('DEP', 'Enable')),
    aslr_high_entropy: on(pick('ASLR', 'HighEntropy')),
    cfg: on(pick('CFG', 'Enable')),
    strict_handle: on(pick('StrictHandle', 'Enable')),
    block_dynamic_code: on(pick('DynamicCode', 'BlockDynamicCode')),
    microsoft_signed_only: on(pick('BinarySignature', 'MicrosoftSignedOnly')),
    prefer_system32: on(pick('ImageLoad', 'PreferSystem32')),
    win32k_system_calls_off: on(pick('System Call', 'DisableWin32kSystemCalls')),
    n_sections: Object.keys(sections).length,
  };
  return { ok: true, sections, summary, bytes: txt.length,
    field: field({ value: summary, source: 'live (Get-ProcessMitigation -Id ' + pid + ')', captured_at: now, ttl_ms: TTL_MITIGATIONS, evidence_ref: 'cmd:powershell:Get-ProcessMitigation:' + pid }) };
}

function collectMinidumps() {
  const now = Date.now();
  const out = [];
  for (const dir of ['C:\\Windows\\Minidump', 'C:\\Windows']) {
    try {
      for (const f of fs.readdirSync(dir)) {
        if (!/\.dmp$/i.test(f)) continue;
        const p = path.join(dir, f);
        const s = fs.statSync(p);
        out.push({ file: f, path: p, bytes: s.size, mtime: s.mtime.toISOString(), mtime_ms: s.mtimeMs, age_ms: Math.max(0, now - s.mtimeMs) });
      }
    } catch (e) { /* diretorio ausente */ }
  }
  out.sort((a, b) => b.mtime_ms - a.mtime_ms);
  return { ok: out.length >= 0, dumps: out.slice(0, 12), n: out.length,
    field: field({ value: out.length, source: 'live (fs C:\\Windows\\Minidump)', captured_at: now, ttl_ms: TTL_MINIDUMP, evidence_ref: 'dir:C:\\Windows\\Minidump' }) };
}

function collectSuites(ctl, rows, now) {
  const t = Date.now();
  const buildProcs = (rows || []).filter((r) => /^(cl|link|lib|rc)\.exe$/.test(r.image)).map((r) => ({ image: r.image, pid: r.pid }));
  let canon = null;
  try { canon = ctl ? ctl(['canon', '--status'], 15000) : null; } catch (e) { canon = { ok: false, error: String((e && e.message) || e) }; }
  const active = [];
  if (canon && canon.running) {
    active.push({ kind: 'canon', pid: canon.pid || null, log: canon.log || null, last: (canon.progress || []).slice(-1)[0] || null,
      evidence_ref: canon.log ? 'file:' + path.basename(canon.log) : 'hv2ctl canon --status' });
  }
  if (buildProcs.length) active.push({ kind: 'build', pids: buildProcs.map((b) => b.pid), procs: buildProcs.map((b) => b.image), evidence_ref: 'tasklist' });
  return {
    ok: true, active, n: active.length,
    canon: canon ? { running: !!canon.running, finished: !!canon.finished, pid: canon.pid || null, suite_exit: canon.suite_exit,
      progress: (canon.progress || []).slice(-4), log: canon.log || null, verdict: canon.verdict || null } : null,
    build_procs: buildProcs, ms: Date.now() - t,
    field: field({ value: active.length, source: 'live (hv2ctl canon --status + tasklist)', captured_at: now, ttl_ms: TTL_SUITES, evidence_ref: 'cmd:hv2ctl:canon --status' }),
  };
}

// listener: estado + heartbeat + ha' quanto tempo morreu (nunca "desconhecido" quando da' para medir)
function listenerState(info, now) {
  const i = info || {};
  const life = i.life || null;
  const health = i.health || null;
  const up = !!(health && health.tcp === true && health.status === 200);
  const alive = !!(life && life.pid && life.alive);
  let state;
  if (up && (alive || !life)) state = 'running';   // porta responde: processo sem registro ainda e' running
  else if (alive && !up) state = 'starting';       // vivo mas sem porta: subindo (ou porta trocada)
  else if (i.stopped || (life && !alive)) state = 'dead';
  else if (!up && !life && i.log && i.log.mtime) state = 'dead';   // sem registro, mas ja' falou: morreu
  else state = 'unknown';
  const lastBeat = (i.log && i.log.mtime) || (life && life.started) || null;
  const lastBeatMs = lastBeat ? Date.parse(lastBeat) : null;
  let deadFor = null, deadForSource = null;
  if (state === 'dead') {
    // morte estimada pela evidencia mais recente de vida: tumulo > heartbeat > started_ts > mtime do registro
    const candidates = [];
    if (i.stopped_ts) candidates.push({ ms: Number(i.stopped_ts), src: 'tumulo de stop (listener.json stopped_ts)' });
    if (lastBeatMs) candidates.push({ ms: lastBeatMs, src: 'ultimo heartbeat (mtime de e1_events.log)' });
    if (life && life.started_ts) candidates.push({ ms: Number(life.started_ts), src: 'listener.json started_ts' });
    if (i.record_ts) candidates.push({ ms: Number(i.record_ts), src: 'mtime de listener.json' });
    if (candidates.length) {
      const c = candidates.reduce((a, b) => (a.ms > b.ms ? a : b));
      deadFor = Math.max(0, now - c.ms);
      deadForSource = c.src;
    }
  }
  const ttl = life && life.life_s ? Number(life.life_s) * 1000 : (i.ttl_ms || 1800000);
  return {
    state, alive, up,
    source: 'live (TCP + GET /health + listener.json)',
    captured_at: new Date(now).toISOString(),
    started_at: life && life.started ? life.started : null,
    last_heartbeat_at: lastBeat,
    last_heartbeat_age_ms: lastBeatMs === null ? null : Math.max(0, now - lastBeatMs),
    ttl_ms: ttl,
    left_s: life && life.left_s !== undefined ? life.left_s : null,
    dead_for_ms: deadFor, dead_for_source: deadForSource,
    port: i.port || null, pid: life ? life.pid : (i.last_pid || null),
    stopped: !!i.stopped,
    restart_allowed: state !== 'running' && state !== 'starting',
    restart_command: 'hv_listener --restart',
    evidence_ref: 'file:listener.json + GET /health',
    error: health && health.error ? health.error : null,
    freshness: state === 'running' || state === 'starting' ? 'live' : (deadFor === null ? 'unknown' : 'stale'),
  };
}

// ---------------------------------------------------------------- snapshot
async function buildSecuritySnapshot(o) {
  const x = o || {};
  const t0 = Date.now();
  const now = Date.now();
  const rows = x.tasklist_rows || [];
  const [reg, bcd, drivers, mitig, bug, minidumps] = await Promise.all([
    collectRegistry(), collectBcd(), collectDrivers(),
    collectMitigations(x.client_pid || null), collectBugchecks(now, x.bugcheck_window_ms),
    Promise.resolve(collectMinidumps()),
  ]);
  const boot = TG.bootId();
  const bootField = field({ value: boot.value, source: boot.source, captured_at: now, ttl_ms: 3600000,
    evidence_ref: 'event:System/12', invalid_reason: boot.value ? null : (boot.why || 'boot_id nao medido') });
  const suites = collectSuites(x.ctl, rows, now);
  const lst = listenerState(x.listener, now);
  const client = {
    present: !!x.client_pid, pid: x.client_pid || null, ready: x.client_ready === undefined ? null : !!x.client_ready,
    place: x.client_place === undefined ? null : x.client_place,
    field: field({ value: !!x.client_pid, source: 'live (tasklist + aob_live dm)', captured_at: now, ttl_ms: 3000,
      evidence_ref: x.client_evidence || 'cmd:tasklist' }),
  };
  const thirdParty = (drivers.relevant || []).filter((d) => !d.microsoft);
  const locks = [];
  if (lst.state === 'running') locks.push({ name: 'listener', held: true, pid: lst.pid, evidence_ref: 'file:listener.json' });
  if (suites.build_procs.length) locks.push({ name: 'build', held: true, pids: suites.build_procs.map((b) => b.pid), evidence_ref: 'tasklist' });
  if (suites.canon && suites.canon.running) locks.push({ name: 'canon', held: true, pid: suites.canon.pid, evidence_ref: 'hv2ctl canon --status' });
  if (x.ui_ws_lock !== undefined) locks.push({ name: 'ui_ws', held: !!x.ui_ws_lock, evidence_ref: 'hv2ctl uis status' });
  else locks.push({ name: 'ui_ws', held: null, evidence_ref: 'hv2ctl uis status', why: 'executor nao esta rodando (pipe indisponivel) ou status nao consultado' });
  const locksField = field({ value: locks.length, source: 'live (listener.json + tasklist + hv2ctl canon --status)',
    captured_at: now, ttl_ms: 30000, evidence_ref: 'locks' });

  const snap = {
    ok: true, schema: 'hv2-security-v1',
    captured_at: new Date(now).toISOString(), wall_ms: Date.now() - t0,
    boot: Object.assign({}, bootField, { id: boot.value, at_utc: boot.at_utc, uptime_s: boot.uptime_s,
      source_detail: boot.source, precision_ms: boot.precision_ms, verified: boot.verified !== false }),
    hvci: Object.assign({}, reg.hvci, { enabled: reg.hvci.value, vbs: reg.vbs.value, locked: reg.hvci_locked,
      basis: reg.hvci.value === null
        ? 'chave Enabled ausente + EnableVirtualizationBasedSecurity=' + String(reg.vbs.value) + ' => HVCI nao habilitado (medido no registro, nao suposto)'
        : 'chave Enabled lida no registro' }),
    kdnet: Object.assign({}, bcd.kdnet, { enabled: bcd.kdnet_enabled, debug: bcd.debug.value,
      hypervisordebug: bcd.hypervisordebug.value, dbgsettings: bcd.dbgsettings }),
    hypervisor: bcd.hypervisor,
    mitigations: Object.assign({ ok: mitig.ok, summary: mitig.summary, sections: mitig.sections, error: mitig.error || null }, mitig.field),
    drivers: Object.assign({ ok: drivers.ok, n_total: drivers.n_total, n_running: drivers.n_running, n_relevant: drivers.n_relevant,
      n_third_party: thirdParty.length, relevant: drivers.relevant, error: drivers.error || null }, drivers.field),
    bugchecks: Object.assign({ ok: bug.ok, n_recent: bug.n_recent, latest_age_ms: bug.latest_age_ms, latest: bug.latest,
      events: bug.events, window_ms: bug.window_ms, error: bug.error || null }, bug.field),
    minidumps: Object.assign({ n: minidumps.n, dumps: minidumps.dumps }, minidumps.field),
    active_suites: Object.assign({ n: suites.n, active: suites.active, canon: suites.canon, build_procs: suites.build_procs }, suites.field),
    listener: lst,
    client: Object.assign({}, client.field, { present: client.present, pid: client.pid, ready: client.ready, place: client.place }),
    locks: Object.assign({}, locksField, { n: locks.length, items: locks }),
    sources: {
      registry_ok: true, bcd_ok: bcd.source_ok, drivers_ok: drivers.ok,
      mitigations_ok: mitig.ok, bugchecks_ok: bug.ok, minidumps_ok: true, suites_ok: true, boot_ok: !!boot.value,
    },
  };
  return snap;
}

// ---------------------------------------------------------------- veredito (PURA)
const SEV = { ok: 0, degraded: 1, unknown: 2, blocked: 3 };
function worst(a, b) { return SEV[a] >= SEV[b] ? a : b; }

// verdictOf(x) — x = fatos medidos. Nao toca processo/rede/registro: testavel com fixture.
function verdictOf(x) {
  const i = x || {};
  const reasons = [];
  const warnings = [];
  const measured = i.measured || {};
  const client = i.client || {};
  const listener = i.listener || {};
  const bug = i.bugcheck || {};
  const suites = i.suites || { active: [] };
  const caches = Array.isArray(i.caches) ? i.caches : [];
  const studio = i.studio || {};
  const security = i.security || {};

  // 1. evidencia insuficiente -> unknown (nunca ok)
  const unknownReasons = [];
  if (measured.client === false) unknownReasons.push('nao foi possivel listar processos (cliente desconhecido)');
  if (measured.bugchecks === false) unknownReasons.push('log de bugcheck ilegivel (nao sei se houve crash)');
  if (measured.security === false) unknownReasons.push('snapshot de seguranca incompleto');

  // 2. fatos que bloqueiam
  const bugAge = bug.latest_age_ms;
  const bugRecent = Number.isFinite(bugAge) && bugAge <= (i.block_bugcheck_ms || BLOCK_BUGCHECK_MS);
  const bugWithin24 = Number.isFinite(bugAge) && bugAge <= (i.recent_bugcheck_ms || RECENT_BUGCHECK_MS);
  const activeSuite = (suites.active || []).length > 0;
  const listenerDead = listener.state === 'dead';
  const clientAbsent = client.present === false || client.present === null && !listener.up;
  const clientNotReady = client.present === true && client.ready === false;

  if (bugRecent) { reasons.push(`bugcheck ha' ${Math.round(bugAge / 1000)} s (limite ${Math.round((i.block_bugcheck_ms || BLOCK_BUGCHECK_MS) / 1000)} s)`); warnings.push({ code: 'BUGCHECK_RECENTE', age_ms: bugAge, code_bugcheck: bug.latest ? bug.latest.code : null, message: `bugcheck ${bug.latest ? bug.latest.code : '?'} ha' ${Math.round(bugAge / 1000)} s` }); }
  else if (bugWithin24) { warnings.push({ code: 'BUGCHECK_24H', age_ms: bugAge, code_bugcheck: bug.latest ? bug.latest.code : null, message: `bugcheck ${bug.latest ? bug.latest.code : '?'} ha' ${Math.round(bugAge / 60000)} min: nao e' ok` }); }
  if (activeSuite) warnings.push({ code: 'SUITE_EM_VOO', active: suites.active, message: 'build/suite em voo: escrita e injecao bloqueadas' });
  if (listenerDead) warnings.push({ code: 'LISTENER_MORTO', dead_for_ms: listener.dead_for_ms, message: 'listener morto ha' + (listener.dead_for_ms === null ? ' tempo desconhecido' : ' ' + Math.round(listener.dead_for_ms / 1000) + ' s') });
  if (clientAbsent) warnings.push({ code: 'CLIENTE_FECHADO', message: 'cliente RobloxPlayerBeta ausente' });
  if (clientNotReady) warnings.push({ code: 'CLIENTE_NAO_PRONTO', message: 'cliente no menu/loading (DataModel nao legivel)' });
  if (i.tree_dirty > 0) warnings.push({ code: 'TREE_SUJA', n: i.tree_dirty, message: i.tree_dirty + ' arquivo(s) nao commitados' });
  if (security.kdnet_enabled === true) warnings.push({ code: 'KDNET_ATIVO', message: 'debug de kernel ligado (bcdedit debug=yes): timing e injecao nao confiaveis' });
  for (const c of caches) {
    if (c && (c.staleness === 'stale' || c.staleness === 'invalid' || c.staleness === 'unknown') && c.freshness !== 'fresh') {
      warnings.push({ code: 'CACHE_' + String(c.freshness || 'unknown').toUpperCase(), name: c.name, age_ms: c.age_ms, ttl_ms: c.ttl_ms, message: `${c.name}: cache ${c.freshness || 'unknown'}${c.age_ms !== null ? ' (' + Math.round(c.age_ms / 1000) + ' s)' : ''}` });
    }
  }

  // 3. acoes: cada uma com estado + razoes (o operador precisa saber O QUE esta' bloqueado)
  const mk = (state, why) => ({ state, reasons: why || [] });
  const actions = {};
  if (measured.client === false) actions.memory_read = mk('unknown', ['processos ilegiveis']);
  else if (!client.present) actions.memory_read = mk('blocked', ['cliente ausente']);
  else if (bugRecent) actions.memory_read = mk('degraded', ['bugcheck recente: leitura permitida, risco de nova queda']);
  else if (clientNotReady) actions.memory_read = mk('degraded', ['cliente no menu/loading']);
  else actions.memory_read = mk('ok');

  const writeWhy = [];
  let writeState = 'ok';
  if (bugRecent) { writeState = 'blocked'; writeWhy.push('bugcheck recente'); }
  if (activeSuite) { writeState = 'blocked'; writeWhy.push('build/suite em voo'); }
  if (!client.present) { writeState = writeState === 'blocked' ? 'blocked' : 'blocked'; writeWhy.push('cliente ausente'); }
  else if (!client.ready && writeState === 'ok') { writeState = 'degraded'; writeWhy.push('cliente no menu/loading'); }
  actions.memory_write = mk(writeState, writeWhy);

  const injWhy = writeWhy.slice();
  let injState = writeState;
  if (security.kdnet_enabled === true) { injState = 'blocked'; injWhy.push('kdnet ativo (debug de kernel)'); }
  actions.inject = mk(injState, injWhy);

  const placeWhy = [];
  let placeState = 'ok';
  if (listenerDead) { placeState = 'blocked'; placeWhy.push('listener morto'); }
  else if (listener.state === 'unknown') { placeState = 'degraded'; placeWhy.push('estado do listener desconhecido'); }
  if (studio.running === false) { placeState = placeState === 'blocked' ? 'blocked' : 'blocked'; placeWhy.push('Studio fechado'); }
  else if (studio.mode_state && studio.mode_state !== 'Edit' && studio.mode_freshness === 'fresh') { placeState = 'blocked'; placeWhy.push('Studio fora de Edit (' + studio.mode_state + ')'); }
  else if (studio.mode_freshness && studio.mode_freshness !== 'fresh') { if (placeState === 'ok') { placeState = 'degraded'; placeWhy.push('modo do Studio em cache ' + studio.mode_freshness); } }
  actions.place_run = mk(placeState, placeWhy);

  // 4. veredito global
  let verdict;
  if (unknownReasons.length) { verdict = 'unknown'; reasons.push(...unknownReasons); }
  else if (bugRecent) verdict = 'blocked';
  else if (!client.present && listenerDead) verdict = 'blocked';
  else if (Object.values(actions).every((a) => a.state === 'ok')) verdict = 'ok';
  else verdict = 'degraded';

  // coerencia: 'ok' exige TODOS os fatos medidos e nenhum aviso de risco
  if (verdict === 'ok') {
    const hard = warnings.filter((w) => w.code !== 'HVCI_OFF');
    if (hard.length) { verdict = 'degraded'; reasons.push('ok rebaixado: ' + hard.map((w) => w.code).join(',')); }
  }
  return {
    verdict, reasons, warnings, actions,
    facts: {
      bugcheck_age_ms: Number.isFinite(bugAge) ? bugAge : null, n_bugchecks_recent: bug.n_recent === undefined ? null : bug.n_recent,
      client_present: client.present === undefined ? null : !!client.present, client_ready: client.ready === undefined ? null : client.ready,
      listener_state: listener.state || 'unknown', listener_dead_for_ms: listener.dead_for_ms === undefined ? null : listener.dead_for_ms,
      active_suites: (suites.active || []).length, tree_dirty: i.tree_dirty === undefined ? null : i.tree_dirty,
      n_caches_stale: caches.filter((c) => c && c.freshness && c.freshness !== 'fresh').length,
    },
  };
}

module.exports = {
  BLOCK_BUGCHECK_MS, RECENT_BUGCHECK_MS, buildSecuritySnapshot, verdictOf, listenerState,
  collectBugchecks, collectDrivers, collectMitigations, collectMinidumps, csvLines, ax, field, SEV, worst,
};