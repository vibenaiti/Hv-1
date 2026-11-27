// locks.js — v1.61 E2: LOCKS POR RECURSO (arquivo + TTL + owner), cross-process.
//
// Regra que isto fecha: duas execucoes concorrentes nao podem corromper build, ledger, listener nem alvo.
// O lock e' um arquivo criado com O_EXCL (atomico no NTFS): quem cria, ganha. Nao ha' "check-then-set"
// (a corrida classica): se o arquivo existe, o perdedor LE e devolve POLICY_LOCK_HELD com owner/remaining.
//
// Robustez:
//  - TTL por recurso (build 30 min, target 20 min, listener 3 min, ledger 10 s, ...);
//  - lock cujo DONO morreu (pid) e' considerado stale mesmo antes do TTL — recuperacao imediata apos crash
//    do servidor, sem esperar 30 min;
//  - roubo de lock stale e' por rename atomico: dois ladroes, um ganha o rename e o outro cai no create;
//  - release exige owner (request_id) — hv_locks so' libera o proprio, salvo admin explicito;
//  - heartbeat (renew) para operacao longa (place_run) sem inventar TTL gigante.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const DIR = process.env.HV2_LOCKS || path.join(HV_ROOT, 'locks');
const SCHEMA = 1;

// TTL por recurso (ms). Nomeado: nada de "numero magico" espalhado.
const TTL = {
  build: 30 * 60 * 1000,
  target: 20 * 60 * 1000,
  listener: 3 * 60 * 1000,
  manifest: 5 * 60 * 1000,
  driver: 5 * 60 * 1000,
  ledger: 10 * 1000,
  fs: 5 * 60 * 1000,
  ratelimit: 5 * 1000,
  undo: 2 * 60 * 1000,
};
function ttlOf(resource, asked) {
  if (Number.isFinite(asked) && asked > 0) return Number(asked);
  const base = String(resource).split(':')[0];
  return TTL[base] || 60 * 1000;
}

function ensureDir() { fs.mkdirSync(DIR, { recursive: true }); }
function fileOf(resource) { return path.join(DIR, String(resource).replace(/[^A-Za-z0-9_.-]/g, '_') + '.lock'); }
function nowMs() { return Date.now(); }
function pidAlive(pid) {
  const p = Number(pid);
  if (!Number.isFinite(p) || p <= 0) return false;
  try { process.kill(p, 0); return true; } catch (e) { return !!(e && e.code === 'EPERM'); }
}
function read(file) {
  try { return JSON.parse(fs.readFileSync(file, 'utf8')); } catch (e) { return null; }
}

// acquire(resource, {owner, ttl_ms, meta, wait_ms}) -> {ok, ...} | {ok:false, code:'POLICY_LOCK_HELD', ...}
function acquire(resource, opts) {
  const o = opts || {};
  const owner = String(o.owner || 'anon');
  const ttl = ttlOf(resource, o.ttl_ms);
  const meta = o.meta || null;
  const file = fileOf(resource);
  const deadline = nowMs() + (Number.isFinite(o.wait_ms) ? Number(o.wait_ms) : 0);
  ensureDir();
  for (let attempt = 0; attempt < 3; attempt++) {
    const rec = { schema: SCHEMA, resource: String(resource), owner, pid: process.pid, host: os.hostname(),
      acquired_at: new Date().toISOString(), acquired_ts: nowMs(), expires_at: new Date(nowMs() + ttl).toISOString(),
      expires_ts: nowMs() + ttl, ttl_ms: ttl, meta };
    try {
      const fd = fs.openSync(file, 'wx');           // atomico: quem cria, ganha
      try { fs.writeSync(fd, JSON.stringify(rec)); } finally { fs.closeSync(fd); }
      return { ok: true, resource: rec.resource, owner, pid: rec.pid, ttl_ms: ttl, expires_at: rec.expires_at, path: file };
    } catch (e) {
      if (!e || e.code !== 'EEXIST') return { ok: false, code: 'POLICY_LOCK_HELD', resource: String(resource),
        holder: null, error: 'lock nao pode ser criado: ' + String((e && e.message) || e) };
      const cur = read(file);
      const expired = !cur || !Number.isFinite(Number(cur.expires_ts)) || nowMs() > Number(cur.expires_ts);
      const dead = cur && cur.pid && !pidAlive(cur.pid);
      if (expired || dead) {
        // roubo atomico: rename. Se outro processo roubou antes, o rename falha e o laco tenta criar de novo.
        const grave = file + '.stale-' + process.pid + '-' + Math.random().toString(16).slice(2, 8);
        try { fs.renameSync(file, grave); } catch (e2) { /* outro ganhou */ }
        try { fs.rmSync(grave, { force: true }); } catch (e3) { /* lixo */ }
        if (nowMs() < deadline) { /* tenta de novo abaixo */ }
        continue;
      }
      const remaining = Math.max(0, Number(cur.expires_ts) - nowMs());
      return { ok: false, code: 'POLICY_LOCK_HELD', resource: String(resource), owner: cur.owner, pid: cur.pid,
        host: cur.host, since: cur.acquired_at, remaining_ms: remaining, ttl_ms: cur.ttl_ms, meta: cur.meta || null,
        path: file };
    }
  }
  const cur = read(file);
  return { ok: false, code: 'POLICY_LOCK_HELD', resource: String(resource),
    owner: cur ? cur.owner : null, pid: cur ? cur.pid : null, since: cur ? cur.acquired_at : null,
    remaining_ms: cur ? Math.max(0, Number(cur.expires_ts) - nowMs()) : null, path: file };
}

// renew(resource, owner, ttl_ms) — heartbeat de operacao longa
function renew(resource, owner, ttlMs) {
  const file = fileOf(resource);
  const cur = read(file);
  if (!cur) return { ok: false, code: 'LOCK_NAO_EXISTE', resource: String(resource) };
  if (cur.owner !== String(owner)) return { ok: false, code: 'LOCK_OWNER_MISMATCH', resource: String(resource), owner: cur.owner };
  const ttl = ttlOf(resource, ttlMs || cur.ttl_ms);
  cur.ttl_ms = ttl;
  cur.expires_ts = nowMs() + ttl;
  cur.expires_at = new Date(cur.expires_ts).toISOString();
  fs.writeFileSync(file, JSON.stringify(cur));
  return { ok: true, resource: String(resource), owner: cur.owner, ttl_ms: ttl, expires_at: cur.expires_at };
}

// release(resource, owner) — so' o dono libera (salvo admin explicito, que fica na resposta e no evento)
function release(resource, owner, opts) {
  const o = opts || {};
  const file = fileOf(resource);
  const cur = read(file);
  if (!cur) return { ok: true, resource: String(resource), ja_livre: true };
  if (cur.owner !== String(owner) && o.admin !== true) {
    return { ok: false, code: 'LOCK_OWNER_MISMATCH', resource: String(resource), owner: cur.owner,
      requested: String(owner), pid: cur.pid, since: cur.acquired_at,
      hint: 'so o dono libera; admin=true exige justificativa explicita' };
  }
  try { fs.unlinkSync(file); } catch (e) { return { ok: false, code: 'LOCK_NAO_REMOVEU', resource: String(resource), error: String((e && e.message) || e) }; }
  return { ok: true, resource: String(resource), freed: true, was_owner: cur.owner, admin: o.admin === true,
    held_for_ms: Math.max(0, nowMs() - Number(cur.acquired_ts)) };
}

function list() {
  ensureDir();
  const out = [];
  for (const f of fs.readdirSync(DIR)) {
    if (!/\.lock$/.test(f)) continue;
    const p = path.join(DIR, f);
    const cur = read(p);
    if (!cur) { out.push({ resource: f.replace(/\.lock$/, ''), state: 'corrompido', path: p }); continue; }
    const remaining = Math.max(0, Number(cur.expires_ts) - nowMs());
    const alive = pidAlive(cur.pid);
    out.push({ resource: cur.resource, owner: cur.owner, pid: cur.pid, host: cur.host,
      since: cur.acquired_at, ttl_ms: cur.ttl_ms, expires_at: cur.expires_at,
      remaining_ms: remaining, owner_alive: alive,
      state: (remaining === 0 || !alive) ? 'stale' : 'held', meta: cur.meta || null });
  }
  out.sort((a, b) => String(a.resource).localeCompare(String(b.resource)));
  return { ok: true, dir: DIR, n: out.length, locks: out };
}

// withLock(resource, opts, fn) — try/finally garante liberacao em sucesso, erro e excecao
async function withLock(resource, opts, fn) {
  const got = acquire(resource, opts);
  if (!got.ok) return { locked: false, error: got };
  try {
    const value = await fn();
    return { locked: true, value };
  } finally {
    try { release(resource, (opts && opts.owner) || 'anon'); } catch (e) { /* nunca esconde o erro original */ }
  }
}

module.exports = { DIR, TTL, ttlOf, fileOf, acquire, renew, release, list, withLock, pidAlive, read };