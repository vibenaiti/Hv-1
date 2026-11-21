// freshness.js — v1.60 E1: MODELO EXPLICITO DE FRESCOR para todo estado em cache.
//
// Defeito medido que isto fecha: studio.mode veio de um cache das 06:28 e foi lido como estado ATUAL
// as 14h; offsets_ok.build dizia "desconhecida" sem distinguir nunca-medido de medido-e-invalido.
//
// Duas dimensoes, de proposito:
//   freshness: fresh | stale | expired | unknown      (idade contra TTL e contra a janela de graca)
//   state:     live | cache_fresh | cache_stale | cache_expired | unmeasured | invalid | unknown
// `staleness` resume fresh|stale para consumidores antigos que so' perguntam "posso usar isto?".
//
// Regra da casa: dado ausente NAO e' dado fresco. captured_at null -> state 'unmeasured' e
// freshness 'unknown' (nunca 'fresh'). Medido e refutado -> 'invalid' (nunca 'unknown').
'use strict';

const GRACE_X = 4;   // ate 4x o TTL: stale (utilizavel com aviso); acima: expired

function isoOf(v) {
  if (v === null || v === undefined) return null;
  if (typeof v === 'number') return new Date(v).toISOString();
  if (v instanceof Date) return v.toISOString();
  const t = Date.parse(String(v));
  return Number.isFinite(t) ? new Date(t).toISOString() : null;
}

function msOf(v) {
  if (v === null || v === undefined) return null;
  if (typeof v === 'number') return v;
  if (v instanceof Date) return v.getTime();
  const t = Date.parse(String(v));
  return Number.isFinite(t) ? t : null;
}

// cacheState({value, source, captured_at, ttl_ms, now, invalid_reason, live})
//   source: 'live' | 'cache' | 'derived'
//   invalid_reason: string quando o valor foi medido E refutado (ex.: build 'desconhecida')
function cacheState(o) {
  const x = o || {};
  const now = Number.isFinite(x.now) ? Number(x.now) : Date.now();
  const capturedIso = isoOf(x.captured_at);
  const capturedMs = msOf(x.captured_at);
  const ttl = Number.isFinite(x.ttl_ms) && x.ttl_ms > 0 ? Number(x.ttl_ms) : null;
  const source = x.source || (capturedIso ? 'cache' : 'derived');
  const value = x.value === undefined ? null : x.value;
  const evidence_ref = x.evidence_ref || null;

  if (x.invalid_reason) {
    return { value, source, captured_at: capturedIso, age_ms: capturedMs === null ? null : Math.max(0, now - capturedMs),
      ttl_ms: ttl, freshness: 'unknown', state: 'invalid', staleness: 'invalid',
      invalid_reason: String(x.invalid_reason), evidence_ref };
  }
  if (capturedMs === null) {
    return { value, source, captured_at: null, age_ms: null, ttl_ms: ttl, freshness: 'unknown',
      state: value === null || value === undefined ? 'unmeasured' : 'unknown', staleness: 'unknown',
      invalid_reason: x.why || 'sem captured_at (nunca medido)', evidence_ref };
  }
  const age = Math.max(0, now - capturedMs);
  if (source === 'live') {
    return { value, source, captured_at: capturedIso, age_ms: age, ttl_ms: ttl, freshness: 'fresh',
      state: 'live', staleness: 'fresh', invalid_reason: null, evidence_ref };
  }
  if (ttl === null) {
    // sem TTL declarado nao ha' como afirmar frescor -> unknown, nunca fresh
    return { value, source, captured_at: capturedIso, age_ms: age, ttl_ms: null, freshness: 'unknown',
      state: 'unknown', staleness: 'unknown', invalid_reason: 'ttl_ms nao declarado', evidence_ref };
  }
  let freshness, state;
  if (age <= ttl) { freshness = 'fresh'; state = 'cache_fresh'; }
  else if (age <= ttl * GRACE_X) { freshness = 'stale'; state = 'cache_stale'; }
  else { freshness = 'expired'; state = 'cache_expired'; }
  return {
    value, source, captured_at: capturedIso, age_ms: age, ttl_ms: ttl, freshness,
    state, staleness: freshness === 'fresh' ? 'fresh' : 'stale', invalid_reason: null, evidence_ref,
    warning: freshness === 'fresh' ? null : `cache ${freshness}: capturado ${capturedIso} (${Math.round(age / 1000)} s atras, ttl ${Math.round(ttl / 1000)} s)`,
  };
}

// buildState — offsets_ok.build tem de distinguir os tres "nao tenho um build valido":
//   measured   : sessao viva com build nao-vazio e plausivel
//   unmeasured : nunca houve sessao (nao ha' o que medir)
//   invalid    : foi medido e o valor e' refutado (ex.: 'desconhecida', vazio, placeholder)
//   unknown    : ha' registro mas nao da' para dizer a que build pertence
const BUILD_PLACEHOLDERS = new Set(['', 'desconhecida', 'desconhecido', 'unknown', 'none', 'null', '-', '?']);
function buildState(o) {
  const x = o || {};
  const raw = x.build === null || x.build === undefined ? null : String(x.build).trim();
  const hasSession = !!x.has_session;
  const nRecords = Number(x.n_records || 0);
  const valid = raw && !BUILD_PLACEHOLDERS.has(raw.toLowerCase()) && /^[\x20-\x7e]{3,80}$/.test(raw);
  let state, why;
  if (valid && hasSession) { state = 'measured'; why = null; }
  else if (!hasSession && nRecords === 0) { state = 'unmeasured'; why = 'nenhuma sessao e nenhum registro: o build nunca foi medido'; }
  else if (!hasSession) { state = 'unmeasured'; why = `ha' ${nRecords} registro(s) mas nenhuma sessao viva: build atual nao medido`; }
  else if (raw && !valid) { state = 'invalid'; why = `valor medido e refutado como build: "${raw}"`; }
  else { state = 'unknown'; why = 'sessao viva sem campo build no smap'; }
  return Object.assign(cacheState({ value: raw, source: hasSession ? 'live' : 'cache',
    captured_at: x.captured_at || (hasSession ? Date.now() : null), ttl_ms: x.ttl_ms || (hasSession ? 3000 : null),
    invalid_reason: state === 'invalid' ? why : null, now: x.now, evidence_ref: x.evidence_ref }), { build: raw, build_state: state, why: state === 'measured' ? null : why });
}

module.exports = { cacheState, buildState, isoOf, msOf, GRACE_X, BUILD_PLACEHOLDERS };