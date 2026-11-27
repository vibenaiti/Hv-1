// modules.js — v1.63 E4: FONTE CANONICA DE MODULOS (EnumProcessModulesEx via probe vqex.py).
//
// Defeito medido que isto fecha: `hv_mem modules` devolvia lista PARCIAL (7 de 113) sem dizer que era
// parcial, e hv_surface usava outra fonte — dois numeros para a mesma pergunta. Aqui existe UMA fonte
// (EnumProcessModulesEx, com CAMINHO por modulo), com contagem total x retornada, motivo de truncamento
// declarado e hash do arquivo quando viavel.
//
// `signed`: unverified (nao verificado — o caso honesto para os 113 modulos) | verified | invalid |
// unavailable (nao da' para chegar ao arquivo). NUNCA `signed:null` sem explicacao.
'use strict';
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');

const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
const PROBE = path.join(REPO, 'roblox/tool/probes/vqex.py');
const HASH_BUDGET_MS = Number(process.env.HV2_MODHASH_BUDGET_MS || 2500);
const LIST_TTL_MS = 2000;

const HASH_CACHE = new Map();     // path|size|mtime -> {value, bytes, ms, at}
let LIST_CACHE = { at: 0, pid: null, value: null };

function lastJson(raw) {
  const lines = String(raw || '').split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
  if (!lines.length) return null;
  try { return JSON.parse(lines[lines.length - 1]); } catch (e) { return null; }
}

function probeModules(pid) {
  const t0 = Date.now();
  const r = spawnSync(HVPY, [PROBE, String(pid), '--no-regions'], { encoding: 'utf8', windowsHide: true, timeout: 20000, maxBuffer: 1 << 26, cwd: REPO });
  const j = lastJson(String(r.stdout || ''));
  const ms = Date.now() - t0;
  if (!j || !j.ok) return { ok: false, error: (j && j.error) || String(r.stderr || r.error || 'probe sem JSON').slice(0, 200), ms };
  return { ok: true, modules: j.modules || [], n_total: j.modules_total, n_returned: j.modules_returned, truncated: j.modules_truncated, ms };
}

function hashFile(p) {
  let st;
  try { st = fs.statSync(p); } catch (e) { return { value: null, basis: 'unavailable', why: 'stat falhou: ' + String((e && e.message) || e).slice(0, 90) }; }
  const key = p.toLowerCase() + '|' + st.size + '|' + Math.round(st.mtimeMs);
  const hit = HASH_CACHE.get(key);
  if (hit) return { value: hit.value, basis: 'measured', bytes: hit.bytes, cached: true, ms: 0 };
  const t0 = Date.now();
  try {
    const h = crypto.createHash('sha256');
    const fd = fs.openSync(p, 'r');
    const buf = Buffer.allocUnsafe(1 << 20);
    let n;
    try { while ((n = fs.readSync(fd, buf, 0, buf.length, null)) > 0) h.update(buf.subarray(0, n)); }
    finally { fs.closeSync(fd); }
    const rec = { value: h.digest('hex'), bytes: st.size, ms: Date.now() - t0 };
    HASH_CACHE.set(key, rec);
    if (HASH_CACHE.size > 400) HASH_CACHE.delete(HASH_CACHE.keys().next().value);
    return { value: rec.value, basis: 'measured', bytes: rec.bytes, ms: rec.ms, cached: false };
  } catch (e) {
    return { value: null, basis: 'unavailable', why: 'sha256 falhou: ' + String((e && e.message) || e).slice(0, 90) };
  }
}

// list(pid, {hash:true, ttl_ms}) -> lista canonica com total/retornado/truncamento + hash quando viavel
function list(pid, opts) {
  const o = opts || {};
  const t0 = Date.now();
  if (!pid) return { ok: false, basis: 'unavailable', error: 'sem pid', total: null, returned: 0, truncated: null, modules: [] };
  const wantHash = o.hash !== false;
  let pr;
  const ttl = Number.isFinite(o.ttl_ms) ? Number(o.ttl_ms) : LIST_TTL_MS;
  if (LIST_CACHE.value && LIST_CACHE.pid === Number(pid) && (t0 - LIST_CACHE.at) < ttl) {
    pr = LIST_CACHE.value;
  } else {
    pr = probeModules(pid);
    if (pr.ok) LIST_CACHE = { at: t0, pid: Number(pid), value: pr };
  }
  if (!pr.ok) {
    return { ok: false, basis: 'unavailable', error: pr.error, total: null, returned: 0, truncated: null, modules: [], ms: nowMs() - t0 };
  }
  const hashed = [];
  let hashed_n = 0, hash_ms = 0, budget_hit = false;
  for (const m of pr.modules) {
    let hash = null, hash_basis = 'unverified', hash_why = null;
    if (wantHash && m.path) {
      if (hash_ms > HASH_BUDGET_MS) { budget_hit = true; hash_basis = 'unverified'; hash_why = 'orcamento de hash estourou (' + HASH_BUDGET_MS + ' ms)'; }
      else {
        const h = hashFile(m.path);
        hash_ms += h.ms || 0;
        if (h.value) { hash = h.value; hash_basis = 'measured'; hashed_n++; }
        else { hash_basis = h.basis; hash_why = h.why || null; }
      }
    } else if (!m.path) { hash_basis = 'unavailable'; hash_why = 'sem caminho do modulo'; }
    // assinatura: NAO verificada por modulo (evidencia honesta). 'unverified' != 'invalid' != 'unavailable'.
    const signed = m.path ? 'unverified' : 'unavailable';
    hashed.push({ name: m.name, base: m.base, size: m.size, path: m.path || null,
      signed, signed_basis: m.path ? 'authenticode nao verificado por modulo (custo; exe principal tem verificacao dedicada)' : 'sem caminho do modulo',
      hash, hash_basis, hash_why });
  }
  return {
    ok: true, basis: 'measured', source: 'EnumProcessModulesEx (probe vqex.py)',
    total: pr.n_total === null || pr.n_total === undefined ? hashed.length : pr.n_total,
    returned: hashed.length,
    truncated: !!pr.truncated,
    truncation_reason: pr.truncated ? 'EnumProcessModulesEx retornou mais modulos que o teto de 2048 do buffer' : null,
    hashing: { enrolled: wantHash, hashed_n, hash_ms, budget_ms: HASH_BUDGET_MS, budget_hit },
    modules: hashed, ms: nowMs() - t0,
  };
}

// resumo barato (sem hash) para consumidores que so' querem contagens — NUNCA diz "completa" se nao for
function summary(pid) {
  const l = list(pid, { hash: false });
  if (!l.ok) return { ok: false, basis: 'unavailable', source: l.source || 'EnumProcessModulesEx (probe vqex.py)', error: l.error, total: null, returned: 0, truncated: null, truncation_reason: null };
  return { ok: true, basis: 'measured', source: l.source, total: l.total, returned: l.returned, truncated: l.truncated, truncation_reason: l.truncation_reason };
}

function nowMs() { return Date.now(); }

module.exports = { list, summary, probeModules, hashFile, PROBE, HVPY, HASH_BUDGET_MS };
