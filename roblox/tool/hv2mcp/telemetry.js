// telemetry.js — v1.60 E1: TELEMETRIA ESTRUTURADA append-only (JSONL), com redacao obrigatoria.
//
// Toda invocacao de tool, decisao de politica/saude, validacao de prova, mismatch de alvo, analise de
// crash, staleness de cache, ciclo de vida do listener e verificacao de manifesto gera UM evento
// correlacionavel por request_id.
//
// Redacao (regra dura): NUNCA entra conteudo de memoria, hex de escrita, payload, fonte de script,
// dump ou caminho completo. Chaves de conteudo viram {redacted:true, len:n}; caminhos viram basename.
// O evento e' auditoria, nao um segundo log de dados.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { AsyncLocalStorage } = require('node:async_hooks');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const FILE = process.env.HV2_TELEMETRY || path.join(HV_ROOT, 'hv2mcp-telemetry.jsonl');
const SCHEMA = 1;
const MAX_BYTES = 8 * 1024 * 1024;
const MAX_STR = 200;

// Contexto por request (AsyncLocalStorage): eventos ANINHADOS (proof_validation, listener_lifecycle,
// crash_analysis, policy_decision...) herdam o request_id da tool_invocation que os causou. Sem isso
// cada evento tinha um id proprio e a correlacao era por tempo — nao por id (defeito sentido na pratica).
const ALS = new AsyncLocalStorage();
function runWithContext(ctxObj, fn) { return ALS.run(ctxObj || {}, fn); }
function context() { try { return ALS.getStore() || null; } catch (e) { return null; } }

// chaves cujo VALOR e' conteudo: nunca vai para o log
const CONTENT_KEYS = new Set([
  'hex', 'code', 'data', 'raw', 'payload', 'bytes_hex', 'mem', 'memory', 'buffer', 'blob',
  'content', 'dump_bytes', 'source_code', 'lua', 'body', 'text', 'stdout', 'stderr', 'preview',
]);
// chaves cujo valor e' caminho: so' o basename vai para o log
const PATH_KEYS = new Set([
  'path', 'file', 'log', 'exe', 'script', 'notes', 'out', 'dump', 'dump_path', 'kd_output_path',
  'arquivo', 'project', 'dll', 'dir', 'repo',
]);
const DROP_KEYS = new Set(['proof', 'signature', 'proof_raw']);   // prova completa tem hash de binario

function newRequestId() { return 'req_' + crypto.randomBytes(6).toString('hex'); }

function sanitize(v, key, depth) {
  const d = depth || 0;
  if (v === null || v === undefined) return v;
  const k = String(key || '').toLowerCase();
  if (CONTENT_KEYS.has(k)) return { redacted: true, len: typeof v === 'string' ? v.length : null };
  if (PATH_KEYS.has(k) && typeof v === 'string') return path.basename(v.replace(/\\/g, '/'));
  if (typeof v === 'string') return v.length > MAX_STR ? v.slice(0, MAX_STR) + '…' : v;
  if (typeof v === 'number' || typeof v === 'boolean') return v;
  if (d >= 4) return '[depth]';
  if (Array.isArray(v)) return v.slice(0, 20).map((x) => sanitize(x, key, d + 1));
  if (typeof v === 'object') {
    const out = {};
    for (const [kk, vv] of Object.entries(v)) {
      if (DROP_KEYS.has(kk)) continue;
      if (CONTENT_KEYS.has(String(kk).toLowerCase())) { out[kk] = { redacted: true, len: typeof vv === 'string' ? vv.length : null }; continue; }
      out[kk] = sanitize(vv, kk, d + 1);
    }
    return out;
  }
  return String(v).slice(0, MAX_STR);
}

function rotateIfBig() {
  try {
    const st = fs.statSync(FILE);
    if (st.size > MAX_BYTES) {
      const bak = FILE + '.1';
      try { fs.rmSync(bak, { force: true }); } catch (e) { /* sem backup anterior */ }
      fs.renameSync(FILE, bak);
    }
  } catch (e) { /* arquivo ainda nao existe */ }
}

// emit(kind, fields) -> {ok, ts, request_id, kind, file} | {ok:false, error}
// Nunca lanca: telemetria nao pode derrubar tool.
function emit(kind, fields) {
  const ts = new Date().toISOString();
  const c = context();
  const ev = Object.assign({ schema: SCHEMA, ts, kind: String(kind) }, sanitize(fields || {}, null, 0));
  if (!ev.request_id) {
    ev.request_id = (c && c.request_id) || newRequestId();
    if (c && c.request_id) ev.nested = true;   // evento causado por uma tool_invocation: mesmo request_id
  }
  if (!ev.tool && c && c.tool) ev.tool = c.tool;
  ev.server_pid = process.pid;
  try {
    rotateIfBig();
    fs.mkdirSync(path.dirname(FILE), { recursive: true });
    fs.appendFileSync(FILE, JSON.stringify(ev) + '\n');
    return { ok: true, ts, kind: ev.kind, request_id: ev.request_id, file: FILE };
  } catch (e) {
    return { ok: false, error: String((e && e.message) || e).slice(0, 200), kind: ev.kind, request_id: ev.request_id };
  }
}

function tail(n, kind, opts) {
  const lim = Math.max(1, Math.min(500, Number(n) || 50));
  const o = opts || {};
  // v1.65: uma rodada longa do gate atravessa a rotacao de 8 MB. Consultar por KIND tem de enxergar o
  // arquivo rotacionado (.1): sem isso os eventos do INICIO da mesma rodada "desaparecem" quando o
  // arquivo rotaciona no meio dela (medido: bench_run_complete/bench_report_generated/parity_gap_detected
  // gravados e nao encontrados). O .1 e' o unico backup mantido por rotateIfBig().
  const readLines = (f) => {
    try { return fs.readFileSync(f, 'utf8').split(/\r?\n/).filter(Boolean); }
    catch (e) { return null; }
  };
  const cur = readLines(FILE);
  if (cur === null) return { ok: false, file: FILE, error: 'telemetria ausente', events: [] };
  const bak = readLines(FILE + '.1');
  const lines = (bak || []).concat(cur);
  const picked = [];
  for (let i = lines.length - 1; i >= 0 && picked.length < lim; i--) {
    let j; try { j = JSON.parse(lines[i]); } catch (e) { continue; }
    if (kind && j.kind !== kind) continue;
    picked.push(o.full ? j : compact(j));
  }
  return { ok: true, file: FILE, rotated: !!bak, n_total: lines.length, n: picked.length, events: picked.reverse() };
}

// visao de auditoria: escalares + proof, sem listas/objetos grandes (o arquivo tem o evento inteiro).
// Redacao ja' aconteceu no emit; aqui e' so' tamanho de resposta.
function compact(e) {
  const out = {};
  for (const [k, v] of Object.entries(e)) {
    if (v === null || typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean') out[k] = v;
  }
  if (e.proof && typeof e.proof === 'object') {
    out.proof = {};
    for (const k of ['fresh', 'target_bound', 'boot_bound', 'exe_bound', 'age_ms']) if (e.proof[k] !== undefined) out.proof[k] = e.proof[k];
  }
  if (e.args_keys) out.args_keys = e.args_keys;
  return out;
}

module.exports = { FILE, SCHEMA, newRequestId, emit, tail, sanitize, runWithContext, context, CONTENT_KEYS, PATH_KEYS };