// target.js — v1.60 E1: IDENTIDADE IMUTAVEL DO ALVO (target_id) + prova BINDADA ao alvo.
//
// O defeito medido que este modulo fecha: hv_mem_write para o pid 8360 devolveu um bloco proof com
// pid 3976 — a prova nao carregava o alvo, so' numeros soltos. Aqui o alvo vira uma identidade
// derivada deterministicamente de (machine_id, boot_id, pid, base, build, sha256 do exe, session_id)
// e a prova e' ASSINADA sobre essa identidade. Prova de outro pid/boot/binario nao valida acao.
//
// Regras da casa:
//  - nada de "chute": campo sem medicao volta null com o motivo nomeado;
//  - dados ausentes NAO viram identidade: boot_id nao medido -> identity_complete=false e o consumidor
//    recusa (fail-closed), nunca aceita uma prova sem vinculo;
//  - este modulo nao fala com o hv2ctl: recebe a sessao ja' medida (wrapper fino).
'use strict';
const crypto = require('node:crypto');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFileSync } = require('node:child_process');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const KEY_FILE = process.env.HV2_PROOF_KEY || path.join(HV_ROOT, 'hv2mcp.proof-key');
const SCHEMA = 'hv2-target-v1';

// ---------------------------------------------------------------- cache de processo
// machine_id e boot_id nao mudam enquanto ESTE processo vive (um reboot mata o processo), entao o
// cache e' seguro por construcao. O hash do exe e' cacheado por (path,size,mtime): qualquer troca de
// binario muda o mtime e invalida a entrada.
const CACHE = { machine: null, boot: null, exe: new Map() };

function nowMs() { return Date.now(); }

// ---------------------------------------------------------------- machine_id
function machineId() {
  if (CACHE.machine) return CACHE.machine;
  let value = null, source = null;
  try {
    const out = execFileSync('reg', ['query', 'HKLM\\SOFTWARE\\Microsoft\\Cryptography', '/v', 'MachineGuid'],
      { encoding: 'utf8', windowsHide: true, timeout: 8000 });
    const m = /MachineGuid\s+REG_SZ\s+(\S+)/.exec(String(out));
    if (m) { value = m[1].trim(); source = 'reg:HKLM\\SOFTWARE\\Microsoft\\Cryptography\\MachineGuid'; }
  } catch (e) { /* cai no fallback */ }
  if (!value) {
    const host = String(os.hostname() || process.env.COMPUTERNAME || '').trim();
    if (host) { value = 'host:' + host.toLowerCase(); source = 'hostname (fallback, menos estavel que MachineGuid)'; }
  }
  CACHE.machine = { value, source, stable: source ? source.startsWith('reg:') : false, captured_at: new Date().toISOString() };
  return CACHE.machine;
}

// ---------------------------------------------------------------- boot_id
// Fonte canonica: EventID 12 do log System ("The operating system started..."), escrito UMA vez por
// boot. O <TimeCreated SystemTime='...'> desse evento e' imutavel e em UTC (o campo "Date:" do /f:text
// e' hora LOCAL rotulada Z — armadilha medida hoje; por isso o parse e' XML).
function bootId() {
  if (CACHE.boot) return CACHE.boot;
  const rec = { value: null, at_utc: null, source: null, precision_ms: null, uptime_s: null, why: null };
  rec.uptime_s = Math.round(os.uptime());
  try {
    const out = execFileSync('wevtutil', ['qe', 'System', '/q:*[System[(EventID=12)]]', '/c:1', '/rd:true', '/f:xml'],
      { encoding: 'utf8', windowsHide: true, timeout: 8000, maxBuffer: 1 << 20 });
    const m = /SystemTime=(?:"|')([^"']+)(?:"|')/.exec(String(out));
    if (m) {
      const iso = m[1];
      const compact = iso.replace(/[-:]/g, '').replace(/\.(\d{3})\d*Z?$/, '$1Z');
      rec.value = 'boot_' + compact;
      rec.at_utc = iso;
      rec.source = 'wevtutil:System/EventID12 (TimeCreated)';
      rec.precision_ms = 1;
    } else { rec.why = 'EventID 12 presente mas sem TimeCreated parseavel'; }
  } catch (e) { rec.why = 'wevtutil falhou: ' + String((e && e.message) || e).slice(0, 120); }
  if (!rec.value) {
    // fallback 1: CIM (mesma informacao por outro caminho)
    try {
      const out = execFileSync('powershell', ['-NoProfile', '-NonInteractive', '-Command',
        '[int64]((Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToFileTimeUtc())'],
        { encoding: 'utf8', windowsHide: true, timeout: 12000 });
      const n = String(out).trim().match(/^\d+$/);
      if (n) {
        const ms = Math.round(Number(n[0]) / 10000 - 11644473600000);
        rec.value = 'boot_ft_' + Number(n[0]).toString(16);
        rec.at_utc = new Date(ms).toISOString();
        rec.source = 'powershell:CIM LastBootUpTime.ToFileTimeUtc';
        rec.precision_ms = 1000;
        rec.why = null;
      }
    } catch (e) { rec.why = (rec.why ? rec.why + ' | ' : '') + 'CIM falhou'; }
  }
  if (!rec.value) {
    // fallback 2: uptime arredondado ao minuto. COARSO de proposito: marcado como nao confiavel para
    // binding (um reboot no mesmo minuto nao seria distinguido) -> verified=false.
    const up = rec.uptime_s;
    if (Number.isFinite(up) && up >= 0) {
      const bootMs = nowMs() - up * 1000;
      rec.value = 'boot_approx_' + Math.floor(bootMs / 60000).toString(16);
      rec.at_utc = new Date(bootMs).toISOString();
      rec.source = 'os.uptime (aprox, minuto)';
      rec.precision_ms = 60000;
      rec.verified = false;
    }
  }
  if (rec.value && rec.verified === undefined) rec.verified = true;
  rec.freshness = 'live';
  rec.captured_at = new Date().toISOString();
  CACHE.boot = rec;
  return rec;
}

// ---------------------------------------------------------------- sha256 do exe
function exeSha256(file) {
  if (!file) return { value: null, available: false, why: 'sessao sem caminho de exe' };
  let st;
  try { st = fs.statSync(file); } catch (e) { return { value: null, available: false, why: 'exe inacessivel: ' + file }; }
  const key = file.toLowerCase() + '|' + st.size + '|' + Math.round(st.mtimeMs);
  const hit = CACHE.exe.get(key);
  if (hit) return Object.assign({}, hit, { cached: true });
  return hashExe(file, st);
}

function hashExe(file, st) {
  const key = file.toLowerCase() + '|' + st.size + '|' + Math.round(st.mtimeMs);
  const t0 = nowMs();
  try {
    const h = crypto.createHash('sha256');
    const fd = fs.openSync(file, 'r');
    const buf = Buffer.allocUnsafe(1 << 20);
    let n;
    try {
      while ((n = fs.readSync(fd, buf, 0, buf.length, null)) > 0) h.update(buf.subarray(0, n));
    } finally { fs.closeSync(fd); }
    const rec = { value: h.digest('hex'), available: true, bytes: st.size, mtime: st.mtime.toISOString(), ms: nowMs() - t0, why: null, hashed_ts: nowMs() };
    CACHE.exe.set(key, rec);
    if (CACHE.exe.size > 8) CACHE.exe.delete(CACHE.exe.keys().next().value);
    return rec;
  } catch (e) {
    return { value: null, available: false, why: 'sha256 falhou: ' + String((e && e.message) || e).slice(0, 120), ms: nowMs() - t0 };
  }
}

// E2: para MUTACAO o cache (path,size,mtime) nao autoriza. Se o hash em cache tem mais de max_age_ms,
// RE-HASHEIA o binario. Devolve {value, source, age_ms, rehashed} — a politica compara com o proof.
function exeSha256Fresh(file, opts) {
  const o = opts || {};
  const maxAge = Number.isFinite(o.max_age_ms) ? Number(o.max_age_ms) : 60000;
  if (!file) return { value: null, source: null, age_ms: null, rehashed: false, why: 'sem caminho de exe no alvo' };
  let st;
  try { st = fs.statSync(file); } catch (e) { return { value: null, source: null, age_ms: null, rehashed: false, why: 'exe inacessivel: ' + file }; }
  const key = file.toLowerCase() + '|' + st.size + '|' + Math.round(st.mtimeMs);
  const hit = CACHE.exe.get(key);
  const age = hit && hit.hashed_ts ? nowMs() - hit.hashed_ts : null;
  if (hit && age !== null && age <= maxAge) {
    return { value: hit.value, source: 'cache_recente', age_ms: age, rehashed: false, bytes: hit.bytes, mtime: hit.mtime };
  }
  const rec = hashExe(file, st);
  return { value: rec.value, source: hit ? 'rehash (cache velho)' : 'rehash (primeiro)', age_ms: 0, rehashed: true, bytes: rec.bytes, mtime: rec.mtime, ms: rec.ms, why: rec.why };
}

// ---------------------------------------------------------------- derivacao (PURA)
function normBase(b) {
  if (b === null || b === undefined || b === '') return 'none';
  const s = String(b).trim().toLowerCase().replace(/^0x/, '');
  if (!/^[0-9a-f]+$/.test(s)) return 'invalid:' + String(b).toLowerCase();
  return '0x' + BigInt('0x' + s).toString(16);
}

// deriveTarget e' funcao PURA dos componentes: mesmo conjunto -> mesmo target_id, sempre.
// Qualquer componente ausente fica explicito no canonico e derruba identity_complete.
function deriveTarget(c) {
  const comp = {
    machine_id: (c && c.machine_id) || null,
    boot_id: (c && c.boot_id) || null,
    pid: Number.isFinite(Number(c && c.pid)) && Number(c.pid) > 0 ? Number(c.pid) : null,
    base: normBase(c && c.base),
    build: (c && c.build) || null,
    exe_sha256: (c && c.exe_sha256) || null,
    session_id: (c && c.session_id) || null,
  };
  const missing = [];
  for (const k of ['machine_id', 'boot_id', 'pid', 'build']) if (!comp[k]) missing.push(k);
  if (comp.base === 'none') missing.push('base');
  if (!comp.exe_sha256) missing.push('exe_sha256');
  const canonical = [SCHEMA,
    'machine=' + (comp.machine_id || 'none'),
    'boot=' + (comp.boot_id || 'none'),
    'pid=' + (comp.pid || 'none'),
    'base=' + comp.base,
    'build=' + (comp.build || 'none'),
    'exe=' + (comp.exe_sha256 || 'none'),
    'sid=' + (comp.session_id || 'none'),
  ].join('|');
  const hash = crypto.createHash('sha256').update(canonical).digest('hex');
  return {
    target_id: 'tgt_' + hash.slice(0, 24),
    target_hash: hash,
    canonical,
    schema: SCHEMA,
    components: comp,
    missing,
    identity_complete: missing.length === 0,
  };
}

// ---------------------------------------------------------------- alvo da sessao viva
function pidAlive(pid) {
  const p = Number(pid);
  if (!Number.isFinite(p) || p <= 0) return false;
  try { process.kill(p, 0); return true; } catch (e) { return !!(e && e.code === 'EPERM'); }
}

// targetFor(sess) — sess = {pid, base, build, exe, sid} medido pelo hv2ctl (nunca inventado aqui).
function targetFor(sess, opts) {
  const o = opts || {};
  const s = sess || {};
  const pid = Number(s.pid) || 0;
  const m = machineId();
  const b = bootId();
  const x = s.exe ? exeSha256(s.exe) : { value: null, available: false, why: 'sessao sem exe' };
  const d = deriveTarget({ machine_id: m.value, boot_id: b.value, pid, base: s.base, build: s.build, exe_sha256: x.value, session_id: s.sid });
  const kind = o.kind || 'production';   // E4: production (cliente) | bench (bancada) — NUNCA confundidos
  if (!pid) {
    return {
      target_present: false, target_id: null, why: 'sem pid de sessao (cliente fechado ou nunca medido)',
      identity_complete: false, components: d.components, missing: d.missing, kind,
    };
  }
  const alive = o.pid_alive === undefined ? pidAlive(pid) : !!o.pid_alive;
  const why = [];
  if (!alive) why.push('pid ' + pid + ' morto');
  if (!b.value) why.push('boot_id nao medido');
  if (!x.value) why.push('exe_sha256 indisponivel (' + (x.why || '?') + ')');
  const out = Object.assign({}, d, {
    kind,
    target_present: alive,
    alive,
    exe_path: s.exe || null,   // caminho do binario (fora do canonico: nao entra no target_id)
    why: why.length ? why.join('; ') : null,
    evidence: {
      machine: { value: m.value, source: m.source, stable: m.stable },
      boot: { value: b.value, at_utc: b.at_utc, source: b.source, precision_ms: b.precision_ms, uptime_s: b.uptime_s, verified: b.verified !== false },
      exe: { value: x.value, available: !!x.value, bytes: x.bytes || null, mtime: x.mtime || null, source: x.available ? 'sha256 do binario da sessao' : (x.why || null) },
    },
  });
  // E1: target_id SO' existe quando a identidade esta COMPLETA. Identidade parcial (sem base/build/exe)
  // nao e' um alvo nomeavel — expor um id derivado de metade dos campos seria "inventar alvo".
  if (!d.identity_complete) {
    out.target_id = null;
    out.target_hash = null;
    out.identity_missing = d.missing;
    out.why = (out.why ? out.why + '; ' : '') + 'identidade incompleta (falta ' + d.missing.join(',') + '): sem target_id';
  }
  return out;
}

// ---------------------------------------------------------------- assinatura da prova
// A chave e' local (arquivo 32 bytes). Assinatura = EVIDENCIA DE ADULTERACAO local, nao atestacao
// remota: um processo com acesso ao mesmo usuario/arquivo pode forjar. Declarado como ponto fraco.
let KEY = null;
function proofKey() {
  if (KEY) return KEY;
  try {
    if (fs.existsSync(KEY_FILE)) {
      const t = fs.readFileSync(KEY_FILE, 'utf8').trim();
      if (/^[0-9a-f]{32,}$/i.test(t)) { KEY = { key: Buffer.from(t, 'hex'), source: 'arquivo ' + KEY_FILE }; return KEY; }
    }
    const k = crypto.randomBytes(32);
    fs.mkdirSync(path.dirname(KEY_FILE), { recursive: true });
    fs.writeFileSync(KEY_FILE, k.toString('hex'), { mode: 0o600 });
    KEY = { key: k, source: 'gerado agora em ' + KEY_FILE };
    return KEY;
  } catch (e) {
    const m = machineId();
    KEY = { key: crypto.createHash('sha256').update('hv2-fallback|' + (m.value || 'sem-machine')).digest(),
      source: 'fallback derivado de machine_id (arquivo de chave inacessivel: ' + String((e && e.message) || e).slice(0, 80) + ')' };
    return KEY;
  }
}

function proofMaterial(p) {
  return [SCHEMA + ':proof',
    'tgt=' + (p.target_id || 'none'),
    'pid=' + (p.pid === null || p.pid === undefined ? 'none' : p.pid),
    'base=' + normBase(p.base),
    'build=' + (p.build || 'none'),
    'exe=' + (p.exe_sha256 || 'none'),
    'boot=' + (p.boot_id || 'none'),
    'sid=' + (p.session_id || 'none'),
    'ts=' + (p.ts === null || p.ts === undefined ? 'none' : p.ts),
  ].join('|');
}

function signProof(p) {
  const k = proofKey();
  return crypto.createHmac('sha256', k.key).update(proofMaterial(p)).digest('hex');
}

function verifySignature(p) {
  if (!p || typeof p !== 'object') return { ok: false, reason: 'prova ausente' };
  if (!p.signature) return { ok: false, reason: 'prova sem signature (v1.60 exige assinatura)', key_source: proofKey().source };
  const want = signProof(p);
  const got = String(p.signature).toLowerCase();
  const ok = want.length === got.length && crypto.timingSafeEqual(Buffer.from(want), Buffer.from(got));
  return { ok, reason: ok ? null : 'assinatura nao confere (prova adulterada ou de outra chave)', key_source: proofKey().source };
}

// ---------------------------------------------------------------- verificacao de vinculo
// Compara a prova com o alvo resolvido AGORA. Devolve a lista de divergencias, nunca um booleano
// silencioso: o consumidor reporta o campo que falhou.
function bindCheck(proof, target) {
  const diffs = [];
  if (!proof || !target) return [{ field: 'alvo', want: 'resolvido', got: 'ausente' }];
  if (!target.target_id) return [{ field: 'target_id', want: 'medido', got: 'alvo sem identidade (' + (target.why || '?') + ')' }];
  if (!proof.target_id) diffs.push({ field: 'target_id', want: target.target_id, got: 'ausente' });
  else if (proof.target_id !== target.target_id) diffs.push({ field: 'target_id', want: target.target_id, got: proof.target_id });
  const cmp = (field, a, b, norm) => {
    const na = norm ? norm(a) : a; const nb = norm ? norm(b) : b;
    if ((na === null || na === undefined || na === 'none') && (nb === null || nb === undefined || nb === 'none')) return;
    if (String(na) !== String(nb)) diffs.push({ field, want: nb, got: na });
  };
  cmp('pid', proof.pid, target.components.pid, (v) => (v === null || v === undefined ? 'none' : Number(v)));
  cmp('base', proof.base, target.components.base, normBase);
  cmp('build', proof.build, target.components.build, (v) => (v || 'none'));
  cmp('boot_id', proof.boot_id, target.components.boot_id, (v) => (v || 'none'));
  cmp('exe_sha256', proof.exe_sha256, target.components.exe_sha256, (v) => (v || 'none'));
  cmp('session_id', proof.session_id, target.components.session_id, (v) => (v || 'none'));
  return diffs;
}

module.exports = {
  SCHEMA, KEY_FILE, machineId, bootId, exeSha256, exeSha256Fresh, deriveTarget, targetFor, normBase,
  pidAlive, signProof, verifySignature, proofMaterial, bindCheck, proofKey,
};