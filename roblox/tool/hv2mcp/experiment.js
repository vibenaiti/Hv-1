// experiment.js — v1.62 E3: EXPERIMENTO como entidade reproduzível (plano -> attempt -> execução -> gates).
//
// Regra que isto fecha: uma "tentativa" era um request solto; crash, side effect e quarentena se ligavam
// por tempo. Aqui a tentativa tem identidade (attempt_id) criada ANTES da execução, o experimento tem
// plano aprovado pela política e — para risco inject/driver — bench gate OBRIGATÓRIO antes e depois.
//
// Persistência: append-only em C:/hv/hv2mcp-experiments.jsonl (o estado é o fold dos eventos).
// Este módulo NÃO decide política nem fala com o alvo: recebe a decisão, orquestra gates e chama o
// dispatcher injetado pelo server (wrapper fino).
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const TG = require('./target.js');
const LK = require('./locks.js');
const TEL = require('./telemetry.js');
const MUT = require('./mutate.js');
const GATE = require('./bench_gate.js');
const AR = require('./active_runs.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const FILE = process.env.HV2_EXPERIMENTS || path.join(HV_ROOT, 'hv2mcp-experiments.jsonl');
const RISKS = ['inject', 'driver', 'mutate'];
const MODES = ['lab', 'bench', 'production'];
const PLAN_TTL_MS = 10 * 60 * 1000;
const MAX_ATTEMPTS_DEFAULT = 3;

let DISPATCH = null;   // (tool, args, decision) => Promise<result>
function bindDispatch(fn) { DISPATCH = fn; }

function nowMs() { return Date.now(); }
function iso(ms) { return new Date(ms || nowMs()).toISOString(); }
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
function expId(name) { return 'exp_' + crypto.createHash('sha1').update(String(name) + '|' + process.pid + '|' + nowMs() + '|' + Math.random()).digest('hex').slice(0, 12); }
function attId(exp) { return 'att_' + crypto.createHash('sha1').update(String(exp) + '|' + process.pid + '|' + nowMs() + '|' + Math.random()).digest('hex').slice(0, 12); }

// ---------------------------------------------------------------- estado (fold)
function fold() {
  const recs = readAll();
  const exps = new Map();
  const atts = new Map();
  for (const r of recs) {
    if (r.kind === 'experiment') {
      const cur = exps.get(r.experiment_id) || { experiment_id: r.experiment_id, attempts: [], crash_refs: [], side_effect_refs: [], gate_refs: [], next_best_actions: [] };
      if (r.op === 'create') Object.assign(cur, {
        name: r.name, hypothesis: r.hypothesis, route_id: r.route_id || null, primitive: r.primitive || null,
        target_id: r.target_id, mode: r.mode, risk: r.risk, created_at: r.created_at,
        max_attempts: r.max_attempts || MAX_ATTEMPTS_DEFAULT, status: 'planned', verdict: null,
      });
      if (r.op === 'plan') { cur.plan = r.plan; cur.planned_at = r.at; }
      if (r.op === 'status') {
        cur.status = r.status; cur.updated_at = r.at;
        if (r.verdict) cur.verdict = r.verdict;
        if (r.reason) cur.reason = r.reason;
        if (Array.isArray(r.next_best_actions) && r.next_best_actions.length) cur.next_best_actions = r.next_best_actions;
        if (r.finished_at) cur.finished_at = r.finished_at;
      }
      exps.set(r.experiment_id, cur);
    } else if (r.kind === 'attempt') {
      const cur = atts.get(r.attempt_id) || { attempt_id: r.attempt_id, experiment_id: r.experiment_id, target_id: r.target_id,
        tool: r.tool, status: 'unknown', side_effect_refs: [], crash_refs: [] };
      if (r.op === 'start') Object.assign(cur, { started_at: r.started_at, started_ts: r.started_ts, status: 'running',
        policy_decision_ref: r.policy_decision_ref || null, lock: r.lock || null, pre_run_ref: r.pre_run_ref || null,
        request_id: r.request_id || null, gated: !!r.gated });
      if (r.op === 'finish') Object.assign(cur, { status: r.status, finished_at: r.finished_at, finished_ts: r.finished_ts,
        exit_code: r.exit_code === undefined ? null : r.exit_code, error: r.error || null,
        post_run_ref: r.post_run_ref || cur.post_run_ref || null });
      if (r.op === 'gate') {
        if (r.pre_run_ref) cur.pre_run_ref = r.pre_run_ref;
        if (r.post_run_ref) cur.post_run_ref = r.post_run_ref;
      }
      if (r.op === 'orphan') Object.assign(cur, { status: 'aborted', finished_at: r.at, orphan: true, error: r.reason || 'orphan' });
      if (Array.isArray(r.side_effect_refs)) cur.side_effect_refs = [...new Set(cur.side_effect_refs.concat(r.side_effect_refs))];
      if (Array.isArray(r.crash_refs)) cur.crash_refs = [...new Set(cur.crash_refs.concat(r.crash_refs))];
      atts.set(r.attempt_id, cur);
    }
  }
  // liga attempts ao experimento e detecta orfaos (running sem lock ativo / pid morto)
  const locks = LK.list().locks;
  for (const a of atts.values()) {
    const e = exps.get(a.experiment_id);
    if (e && !e.attempts.includes(a.attempt_id)) e.attempts.push(a.attempt_id);
    if (e && a.side_effect_refs.length) e.side_effect_refs = [...new Set(e.side_effect_refs.concat(a.side_effect_refs))];
    if (e && a.crash_refs.length) e.crash_refs = [...new Set(e.crash_refs.concat(a.crash_refs))];
    if (a.status === 'running') {
      const held = a.lock && a.lock.resource ? locks.find((l) => l.resource === a.lock.resource && l.owner === a.lock.owner) : null;
      a.lock_active = !!held;
      a.orphaned = !held;
      a.age_ms = a.started_ts ? nowMs() - a.started_ts : null;
    }
  }
  for (const e of exps.values()) {
    e.attempts_detail = e.attempts.map((id) => atts.get(id)).filter(Boolean);
    e.n_attempts = e.attempts_detail.length;
    e.running_attempts = e.attempts_detail.filter((a) => a.status === 'running').map((a) => a.attempt_id);
    e.orphaned_attempts = e.attempts_detail.filter((a) => a.orphaned).map((a) => a.attempt_id);
    e.gates = GATE.readAll().filter((g) => g.experiment_id === e.experiment_id).map((g) => ({ gate_id: g.gate_id, phase: g.phase, verdict: g.verdict, ts: g.ts }));
    e.gate_refs = e.gates.map((g) => g.gate_id);
  }
  return { exps, atts };
}

function stateOf(id) {
  const { exps } = fold();
  return exps.get(String(id)) || null;
}
function attemptOf(id) {
  const { atts } = fold();
  return atts.get(String(id)) || null;
}
function list() {
  const { exps } = fold();
  return [...exps.values()].sort((a, b) => (String(a.created_at) < String(b.created_at) ? 1 : -1));
}
// attempts running sem lock ativo (ou de experimento inexistente)
function orphans() {
  const { atts, exps } = fold();
  return [...atts.values()].filter((a) => a.status === 'running' && (a.orphaned || !exps.has(a.experiment_id)));
}

// ---------------------------------------------------------------- create / plan
function create(o) {
  const opt = o || {};
  const missing = [];
  if (!opt.name) missing.push('name');
  if (!opt.hypothesis || String(opt.hypothesis).trim().length < 8) missing.push('hypothesis(>=8 chars)');
  if (!opt.target_id) missing.push('target_id');
  if (!opt.mode) missing.push('mode');
  if (!opt.risk) missing.push('risk');
  if (missing.length) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_ARG_OBRIGATORIO', missing };
  if (!/^tgt_[0-9a-f]{24}$/.test(String(opt.target_id))) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_TARGET_INVALIDO', target_id: opt.target_id,
      motivo: 'target_id tem de ser tgt_<sha256[0:24]> (medido por hv_target)' };
  }
  if (!MODES.includes(String(opt.mode))) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_MODE_INVALIDO', aceitos: MODES };
  if (!RISKS.includes(String(opt.risk))) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_RISK_INVALIDO', aceitos: RISKS };
  const id = expId(opt.name);
  const rec = { kind: 'experiment', op: 'create', experiment_id: id, name: String(opt.name), hypothesis: String(opt.hypothesis),
    route_id: opt.route_id || null, primitive: opt.primitive || opt.tool || null, target_id: String(opt.target_id),
    mode: String(opt.mode), risk: String(opt.risk), max_attempts: Number(opt.max_attempts || MAX_ATTEMPTS_DEFAULT),
    created_at: iso(), ts: nowMs() };
  append(rec);
  TEL.emit('experiment', { action: 'create', experiment_id: id, risk: rec.risk, mode: rec.mode, target_id: rec.target_id, name: rec.name });
  return Object.assign({ ok: true, exit: 0, verdict: 'ok', tool: 'hv_experiment' }, rec, { status: 'planned' });
}

// plan(id, {decision}) — grava o PLANO APROVADO (decision de policy.decide). Sem allow nao executa.
function plan(id, d) {
  const cur = stateOf(id);
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: id };
  const dec = d && d.decision ? d : null;
  if (!dec) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_DECISAO_OBRIGATORIA' };
  if (cur.status !== 'planned') return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_STATUS_INVALIDO', status: cur.status, aceitos: ['planned'] };
  const rec = { kind: 'experiment', op: 'plan', experiment_id: cur.experiment_id, at: iso(), ts: nowMs(),
    plan: { decision: dec.decision, denial_code: dec.denial_code || null, audit_ref: dec.audit_ref || null,
      mode: dec.mode || null, risk: dec.risk || null, required_actions: dec.required_actions || [],
      tool: cur.primitive || null, policy_version: dec.policy_version || null } };
  append(rec);
  TEL.emit('experiment', { action: 'plan', experiment_id: cur.experiment_id, decision: dec.decision, audit_ref: dec.audit_ref || null, ok: true });
  const approved = dec.decision === 'allow';
  return { ok: approved, exit: approved ? 0 : 3, verdict: approved ? 'ok' : 'sem_premissa',
    error: approved ? undefined : 'EXP_PLANO_NAO_APROVADO', experiment_id: cur.experiment_id, plan: rec.plan,
    motivo: approved ? undefined : 'a politica devolveu ' + dec.decision + (dec.denial_code ? ' (' + dec.denial_code + ')' : '') };
}

// ---------------------------------------------------------------- run (orquestra UMA tentativa)
async function run(o) {
  const opt = o || {};
  const id = opt.experiment_id;
  const cur = stateOf(id);
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: id };
  if (!['planned', 'running'].includes(cur.status)) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_STATUS_INVALIDO', status: cur.status, aceitos: ['planned', 'running'] };
  }
  if (!cur.target_id) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_TARGET_OBRIGATORIO' };
  if (!cur.plan) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_SEM_PLANO',
    destrava: 'hv_experiment op=plan {experiment_id} (policy.decide simulado/allow) antes de executar' };
  if (cur.plan.decision !== 'allow') return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_PLANO_NAO_APROVADO', plan: cur.plan };
  if (cur.planned_at && (nowMs() - Date.parse(cur.planned_at)) > PLAN_TTL_MS) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_PLANO_EXPIRADO', planned_at: cur.planned_at, ttl_ms: PLAN_TTL_MS,
      destrava: 'replanejar (op=plan) antes de executar' };
  }
  if (cur.n_attempts >= (cur.max_attempts || MAX_ATTEMPTS_DEFAULT)) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_MAX_ATTEMPTS', n_attempts: cur.n_attempts, max_attempts: cur.max_attempts };
  }
  if (!opt.tool) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_TOOL_OBRIGATORIO' };
  if (!DISPATCH) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_SEM_DISPATCH' };

  const target = opt.target || null;
  if (!target || !target.target_id) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_NOT_BOUND' };
  if (target.target_id !== cur.target_id) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_MISMATCH', experiment_target: cur.target_id, atual: target.target_id };
  }
  const gated = cur.risk === 'inject' || cur.risk === 'driver' || opt.gate === 'on';
  const aid = attId(cur.experiment_id);
  const ownRun = 'run_' + aid;
  // 1. DECISAO REAL — request_id = attempt_id: o lock nasce com o dono = tentativa
  const dec = await opt.decide({ tool: String(opt.tool), args: opt.args || {}, mode: cur.mode, request_id: aid, target });
  if (dec.decision !== 'allow') {
    append({ kind: 'attempt', op: 'start', attempt_id: aid, experiment_id: cur.experiment_id, target_id: cur.target_id,
      tool: String(opt.tool), started_at: iso(), started_ts: nowMs(), status: 'failed', policy_decision_ref: dec.audit_ref || null,
      lock: null, gated, request_id: aid });
    append({ kind: 'attempt', op: 'finish', attempt_id: aid, status: 'failed', finished_at: iso(), finished_ts: nowMs(),
      error: dec.denial_code || dec.decision, side_effect_refs: [], crash_refs: [] });
    TEL.emit('experiment', { action: 'attempt_denied', experiment_id: cur.experiment_id, attempt_id: aid,
      decision: dec.decision, denial_code: dec.denial_code || null });
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: dec.denial_code || 'POLICY_DENIED',
      decision: dec, attempt: { attempt_id: aid, status: 'failed' }, target_touched: false };
  }
  if (dec.decision === 'dry_run') {
    append({ kind: 'attempt', op: 'start', attempt_id: aid, experiment_id: cur.experiment_id, target_id: cur.target_id,
      tool: String(opt.tool), started_at: iso(), started_ts: nowMs(), status: 'aborted', policy_decision_ref: dec.audit_ref || null, lock: null, gated, request_id: aid });
    append({ kind: 'attempt', op: 'finish', attempt_id: aid, status: 'aborted', finished_at: iso(), finished_ts: nowMs(),
      error: 'DRY_RUN', side_effect_refs: [], crash_refs: [] });
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DRY_RUN', decision: dec,
      motivo: 'modo ' + dec.mode + ' devolveu plano; experimento exige execucao real (mode=bench, dry_run=false)' };
  }
  // a tentativa CANONICA e' a do experimento: side effects/undo passam a citar ESTE attempt_id
  dec.attempt_id = aid;
  // lock efetivo = o que a decisao adquiriu (owner = attempt_id)
  const lock = dec.lock && dec.lock.acquired ? { resource: dec.lock.resource, owner: dec.lock.owner, ttl_ms: dec.lock.ttl_ms, expires_at: dec.lock.expires_at } : null;
  if (gated && !lock) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ATTEMPT_SEM_LOCK',
      motivo: 'experimento com gate exige lock ativo do alvo', attempt: { attempt_id: aid, status: 'failed' } };
  }
  append({ kind: 'attempt', op: 'start', attempt_id: aid, experiment_id: cur.experiment_id, target_id: cur.target_id,
    tool: String(opt.tool), started_at: iso(), started_ts: nowMs(), status: 'running', policy_decision_ref: dec.audit_ref || null,
    lock, gated, request_id: aid });
  append({ kind: 'experiment', op: 'status', experiment_id: cur.experiment_id, status: 'running', at: iso(), ts: nowMs() });
  TEL.emit('experiment', { action: 'attempt_start', experiment_id: cur.experiment_id, attempt_id: aid, tool: String(opt.tool),
    lock: lock ? lock.resource : null, gated, mode: cur.mode, risk: cur.risk });

  let pre = null, post = null, result = null, error = null;
  const finish = (status, extra) => {
    append({ kind: 'attempt', op: 'finish', attempt_id: aid, status, finished_at: iso(), finished_ts: nowMs(),
      exit_code: result && result.exit !== undefined ? result.exit : null, error: error || (extra && extra.error) || null,
      side_effect_refs: extra && extra.side_effect_refs ? extra.side_effect_refs : [], crash_refs: extra && extra.crash_refs ? extra.crash_refs : [],
      post_run_ref: post ? post.gate_id : null });
    AR.finish('run_' + aid, { exit_code: result && result.exit !== undefined ? result.exit : null, status: status === 'success' ? 'finished' : status });
    if (lock) { try { LK.release(lock.resource, lock.owner); } catch (e) { /* TTL cobre */ } }
  };
  const setStatus = (status, verdict, reason, next) => {
    append({ kind: 'experiment', op: 'status', experiment_id: cur.experiment_id, status, verdict, reason,
      at: iso(), finished_at: ['completed', 'aborted', 'quarantined'].includes(status) ? iso() : null, ts: nowMs(),
      next_best_actions: next || [] });
  };

  try {
    if (gated) {
      pre = await GATE.run({ phase: 'pre', experiment_id: cur.experiment_id, attempt_id: aid, target,
        listener: opt.listener, rows: opt.rows, client_ready: opt.client_ready, client_place: opt.client_place,
        ignore_run_ids: [ownRun] });
      append({ kind: 'attempt', op: 'gate', attempt_id: aid, side_effect_refs: [], crash_refs: [], pre_run_ref: pre.gate_id });
      if (pre.verdict !== 'pass') {
        finish('aborted', { error: 'GATE_PRE_BLOCKED' });
        setStatus('aborted', 'blocked', 'GATE_PRE_BLOCKED: ' + (pre.blockers || []).map((b) => b.code).join(','),
          ['resolver os blockers do gate pre', 'hv_bench_gate op=pre para detalhe']);
        return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'GATE_PRE_BLOCKED', attempt: { attempt_id: aid, status: 'aborted' },
          gates: { pre }, blockers: pre.blockers, target_touched: false };
      }
    }
    // a execucao do experimento entra no registro SO' depois do gate pre (senao ela se auto-conflita)
    AR.start({ run_id: ownRun, resource: 'experiment', command: 'experiment ' + cur.experiment_id + ' -> ' + opt.tool,
      lock_ref: lock ? lock.resource : null, owner: aid, pid: process.pid });
    // 2. EXECUCAO (dispatcher injetado; a politica/dono do lock ja' foram resolvidos aqui)
    // E4: opt.executor permite cenario multi-passo (bancada) mantendo attempt/lock/gates no MESMO lugar.
    try {
      if (typeof opt.executor === 'function') {
        const estep = (t, a2) => DISPATCH(String(t), a2 || {}, dec);
        result = await opt.executor({ step: estep, attempt_id: aid, decision: dec, target });
      } else {
        result = await DISPATCH(String(opt.tool), opt.args || {}, dec);
      }
    }
    catch (e) { error = String((e && e.message) || e); result = { ok: false, exit: 1, error }; }
    const seRefs = [];
    if (result && Array.isArray(result.side_effect_refs)) for (const rr of result.side_effect_refs) if (!seRefs.includes(rr)) seRefs.push(rr);
    const decl = opt.decl || null;
    if (decl && decl.side_effect && result && result.ok !== false && result.side_effect_registered !== true) {
      const se = MUT.genericSideEffect({ tool: String(opt.tool), decl, args: opt.args || {}, target, decision: dec, result, request_id: aid });
      if (se && se.ref) seRefs.push(se.ref);
      if (result && typeof result === 'object') { result.side_effect_ref = (se && se.ref) || null; result.side_effect_registered = true; }
    } else if (result && result.side_effect_ref) seRefs.push(result.side_effect_ref);
    if (gated) {
      post = await GATE.run({ phase: 'post', experiment_id: cur.experiment_id, attempt_id: aid, target, pre,
        listener: opt.listener, rows: opt.rows, client_ready: opt.client_ready, client_place: opt.client_place,
        ignore_run_ids: [ownRun] });
      append({ kind: 'attempt', op: 'gate', attempt_id: aid, side_effect_refs: seRefs, post_run_ref: post.gate_id,
        crash_refs: (post.blockers || []).filter((b) => /BUGCHECK|MINIDUMP/.test(b.code)).map((b) => b.code) });
      if (post.verdict !== 'pass') {
        const codes0 = (post.blockers || []).map((b) => b.code);
        const crashRefs0 = codes0.filter((c2) => /BUGCHECK|MINIDUMP/.test(c2));
        if (opt.expect_crash === true && codes0.length > 0 && codes0.every((c2) => c2 === 'GATE_CLIENT_DIED') && crashRefs0.length === 0) {
          // E4 crash SIMULADO: o gate pos viu o processo de BANCADA morto = evidencia ESPERADA.
          // Nunca e' sucesso: status crash_suspected + quarentena + relatorio.
          finish('crash_suspected', { side_effect_refs: seRefs, crash_refs: codes0, error: 'CRASH_SIMULADO' });
          let quar = null;
          try {
            const P2 = require('./policy.js');
            quar = P2.quarantineRecord({ attempt_id: aid, experiment_id: cur.experiment_id, tool: 'hv_bench_exec',
              target_id: cur.target_id, crash_id: 'bench_crash_' + aid, mechanism: 'bench-crash-simulation',
              association: 'context', confidence: 'high',
              evidence: { gate_post: post.gate_id, client_died: true, crash: (result && result.crash) || null },
              note: 'crash SIMULADO de bancada (deliberado): quarentena para revisao humana; nao e atribuicao de causa' });
            TEL.emit('crash_quarantine', { action: 'quarantine', tool: 'hv_bench_exec', attempt_id: aid, target_id: cur.target_id, bench: true });
          } catch (e2) { /* quarentena best-effort; o fato fica no attempt/relatorio */ }
          setStatus('quarantined', 'refuted', 'CRASH_SIMULADO: GATE_CLIENT_DIED (esperado) — crash_suspected + quarentena',
            ['hv_bench_report', 'hv_policy op=quarantine_release {attempt_id, justification}']);
          return { ok: false, exit: 4, verdict: 'crash_suspected', experiment_id: cur.experiment_id,
            attempt: { attempt_id: aid, status: 'crash_suspected' }, gates: { pre, post }, blockers: post.blockers,
            crash: (result && result.crash) || { detected: true, mechanism: 'bench-crash-simulation' },
            quarantined: !!quar, result, target_touched: true };
        }
        const crashRefs = crashRefs0;
        finish(post.verdict === 'fail' ? 'crash_suspected' : 'aborted', { error: 'GATE_POST_' + String(post.verdict).toUpperCase(), side_effect_refs: seRefs, crash_refs: crashRefs });
        setStatus(post.verdict === 'fail' ? 'quarantined' : 'aborted', post.verdict === 'fail' ? 'refuted' : 'blocked',
          'GATE_POST_' + String(post.verdict).toUpperCase() + ': ' + (post.blockers || []).map((b) => b.code).join(','),
          post.verdict === 'fail' ? ['investigar crash (hv_crash_analyze)', 'hv_policy op=quarantine_list'] : ['restaurar ambiente (cliente/boot/binario) e repetir']);
        return { ok: false, exit: post.verdict === 'fail' ? 4 : 3, verdict: post.verdict === 'fail' ? 'falso_positivo' : 'sem_premissa',
          error: 'GATE_POST_' + String(post.verdict).toUpperCase(), attempt: { attempt_id: aid, status: 'finished' },
          gates: { pre, post }, blockers: post.blockers, result, target_touched: true };
      }
    }
    // E4: fase pos-gates (undo + verificacao de restauracao + encerramento do alvo) — DEPOIS do gate pos.
    if (typeof opt.afterGate === 'function') {
      try {
        const ag = await opt.afterGate({ out: result, step: (t, a2) => DISPATCH(String(t), a2 || {}, dec), attempt_id: aid, target });
        if (ag && ag.update && result && typeof result === 'object') Object.assign(result, ag.update);
      } catch (e3) {
        if (result && typeof result === 'object') { result.after_gate_error = String((e3 && e3.message) || e3).slice(0, 200); }
      }
    }
    const ok = !!(result && result.ok !== false && (result.exit === undefined || result.exit === 0));
    finish(ok ? 'success' : 'failed', { side_effect_refs: seRefs, error: ok ? null : ((result && (result.error || result.verdict)) || 'tool_falhou') });
    setStatus('completed', ok ? 'supported' : 'refuted', ok ? null : 'tool devolveu ' + String((result && (result.error || result.exit)) || 'falha'),
      ok ? [] : ['ver o resultado da tool no attempt', 'hv_experiment op=status para detalhe']);
    return { ok: ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo', tool: 'hv_experiment',
      experiment_id: cur.experiment_id, attempt: { attempt_id: aid, status: ok ? 'success' : 'failed' },
      gates: { pre, post }, result, target_touched: ok };
  } catch (e) {
    error = String((e && e.message) || e);
    finish('failed', { error });
    setStatus('aborted', 'inconclusive', 'exception: ' + error.slice(0, 120), ['rever o experimento']);
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_EXCEPTION', detail: error,
      experiment_id: cur.experiment_id, attempt: { attempt_id: aid, status: 'failed' } };
  }
}

// ---------------------------------------------------------------- abort / status / reap
function abort(id, reason, o) {
  const cur = stateOf(id);
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: id };
  if (!reason || String(reason).trim().length < 5) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_MOTIVO_OBRIGATORIO', hint: 'minimo 5 caracteres' };
  }
  const released = [];
  for (const a of cur.attempts_detail || []) {
    if (a.status === 'running' && a.lock) {
      const r = LK.release(a.lock.resource, a.lock.owner, { admin: (o && o.admin) === true });
      released.push({ attempt_id: a.attempt_id, resource: a.lock.resource, ok: !!r.ok, code: r.code || null });
      append({ kind: 'attempt', op: 'finish', attempt_id: a.attempt_id, status: 'aborted', finished_at: iso(), finished_ts: nowMs(),
        error: 'experiment abort: ' + String(reason).slice(0, 120), side_effect_refs: [], crash_refs: [] });
    }
  }
  append({ kind: 'experiment', op: 'status', experiment_id: cur.experiment_id, status: 'aborted', verdict: 'inconclusive',
    reason: String(reason).slice(0, 300), at: iso(), finished_at: iso(), ts: nowMs(),
    next_best_actions: ['revisar hipotese', 'criar novo experimento com plano aprovado'] });
  TEL.emit('experiment', { action: 'abort', experiment_id: cur.experiment_id, reason: String(reason).slice(0, 120), released_n: released.length });
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_experiment', experiment_id: cur.experiment_id, status: 'aborted',
    reason: String(reason).slice(0, 300), released };
}

// reap(): fecha attempts running cujo lock sumiu (nunca deixa orfao em running)
function reap() {
  const orfs = orphans();
  for (const a of orfs) {
    append({ kind: 'attempt', op: 'orphan', attempt_id: a.attempt_id, at: iso(), reason: 'lock ausente/inativo (reap)' });
    TEL.emit('experiment', { action: 'reap_orphan', attempt_id: a.attempt_id, experiment_id: a.experiment_id });
  }
  return { ok: true, exit: 0, verdict: 'ok', n: orfs.length, reaped: orfs.map((a) => a.attempt_id) };
}

function status(id) {
  const cur = stateOf(id);
  if (!cur) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: id };
  const gates = GATE.readAll().filter((g) => g.experiment_id === cur.experiment_id);
  const attIds = new Set((cur.attempts_detail || []).map((a) => a.attempt_id));
  const se = require('./ledger.js').readAll().filter((r) => r.kind === 'side_effect' && attIds.has(r.attempt_id));
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_experiment', experiment: cur, gates,
    side_effects: se.map((r) => ({ effect: r.effect, attempt_id: r.attempt_id, ts: r.ts, undo_token: r.undo_token || null })),
    orphans: (cur.orphaned_attempts || []).length };
}

module.exports = { FILE, PLAN_TTL_MS, MAX_ATTEMPTS_DEFAULT, RISKS, MODES, bindDispatch, create, plan, run, abort, status, list, orphans, reap, stateOf, attemptOf, fold, readAll };