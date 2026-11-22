// bench_run.js — v1.63 E4: EXECUÇÃO COMPLETA de um cenário de bancada como EXPERIMENTO.
//
// Fluxo obrigatório (ordem da ordem E4): alvo de bancada (cria/seleciona) -> target_id -> experimento ->
// attempt -> gate pré -> execução -> side effects -> gate pós -> undo -> verificação de restauração ->
// encerrar/limpar alvo -> relatório. Nada mutante roda sem experimento, attempt, gate, lock e política:
// a decisão REAL é tomada dentro do EXPERIMENTO (tool hv_bench_exec, contrato mutate), com o lock do
// alvo de bancada — a mesma maquinaria da E3.
//
// Escopo do run: toda mutação acontece no processo de bancada (o cliente nunca e' alvo do run); escrita
// real em qualquer alvo passa pela POLITICA POR CHAMADA (prova/lock/backup/undo). O relatório separa
// esperado/observado/delta/side effects/undo/crash/veredito e só permite `passed` com evidência de
// pré-run, execução, pós-run e undo VERIFICADO quando o cenário é reversível.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const BT = require('./bench_target.js');
const SCEN = require('./bench_scenario.js');
const MUT = require('./mutate.js');
const EXP = require('./experiment.js');
const GATE = require('./bench_gate.js');
const TEL = require('./telemetry.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const RUNS = process.env.HV2_BENCH_RUNS || path.join(HV_ROOT, 'hv2mcp-bench-runs.jsonl');

function nowMs() { return Date.now(); }
function runId() { return 'brun_' + crypto.randomBytes(6).toString('hex'); }
function readAll() {
  try {
    return fs.readFileSync(RUNS, 'utf8').split(/\r?\n/).filter(Boolean)
      .map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
  } catch (e) { return []; }
}
function append(rec) {
  try { fs.mkdirSync(path.dirname(RUNS), { recursive: true }); fs.appendFileSync(RUNS, JSON.stringify(rec) + '\n'); return true; }
  catch (e) { return false; }
}

// ---------------------------------------------------------------- run
// o = { scenario, bench_id?, ttl_seconds?, decide, listener?, rows?, client_ready?, request_id }
async function run(o) {
  const opt = o || {};
  const v = SCEN.validate(opt.scenario);
  if (!v.ok) return { ok: false, exit: 5, verdict: 'instrumento_invalido', tool: 'hv_bench_run', error: v.error, scenario: opt.scenario || null, aceitos: v.aceitos || null };
  const def = v.def;
  const rid = opt.request_id || null;

  // 1. alvo: seleciona o ativo OU cria+inicia um novo (descartável)
  let bench = null, created = false, started = null;
  if (opt.bench_id) {
    bench = BT.stateOf(opt.bench_id);
    if (!bench) return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_run', error: 'BENCH_TARGET_DESCONHECIDO', bench_id: opt.bench_id };
  } else {
    const act = BT.activeTarget();
    if (act && act.bench_id) bench = BT.stateOf(act.bench_id);
  }
  if (!bench || (bench.pid && !BT.pidAlive(bench.pid) && !opt.bench_id)) {
    const c = BT.create({ ttl_seconds: opt.ttl_seconds || 240 });
    if (!c.ok) return c;
    bench = BT.stateOf(c.bench_id);
    created = true;
  }
  if (!bench) return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_run', error: 'BENCH_TARGET_DESCONHECIDO' };
  let st = BT.readState(bench.dir);
  if (!st || !bench.pid || !BT.pidAlive(bench.pid)) {
    const s = await BT.start({ bench_id: bench.bench_id });
    if (!s.ok) return s;
    started = s;
    bench = BT.stateOf(bench.bench_id) || bench;   // re-fold: o pid NASCE no start (ctx.pid tem de ser o vivo)
    st = BT.readState(bench.dir);
  }
  // 2. identidade (mesmo formato do alvo real)
  const target = BT.targetForState(bench.bench_id, bench.dir, st);
  if (!target || !target.target_id) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_run', error: 'POLICY_TARGET_NOT_BOUND',
      destrava: 'hv_bench_target op=inspect para ver a identidade da bancada', target_present: !!(target && target.target_present) };
  }
  if (target.kind !== 'bench') {
    return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_run', error: 'POLICY_TARGET_KIND_FORBIDDEN',
      motivo: 'bancada exige target.kind=bench', kind: target.kind };
  }
  // durante o run, o alvo EFETIVO do servidor e' a bancada (steps/politica/prova veem o MESMO alvo);
  // o server limpa a selecao no finally da chamada de hv_bench_run.
  BT.setSelected(target);
  // 3. experimento (risco do cenário; gate obrigatório por opt.gate)
  const ex = EXP.create({ name: 'bench_' + def.id + '_' + nowMs().toString(36), hypothesis: def.goal,
    target_id: target.target_id, mode: 'bench', risk: def.risk, primitive: 'hv_bench_exec', max_attempts: 2 });
  // 4. plano aprovado pela política (simulado, contra o alvo de bancada)
  let decPlan;
  try {
    decPlan = await opt.decide({ tool: 'hv_bench_exec', args: { scenario: def.id }, mode: 'bench', request_id: (rid || '') + '_plan', simulate: true, target });
  } catch (e) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', tool: 'hv_bench_run', error: 'BENCH_PLAN_DECIDE_FALHOU', detail: String((e && e.message) || e).slice(0, 200) };
  }
  const plan = EXP.plan(ex.experiment_id, decPlan);
  if (!plan.ok) return Object.assign({ tool: 'hv_bench_run', scenario: def.id, bench_id: bench.bench_id }, plan);

  TEL.emit('bench_run_start', { scenario: def.id, bench_id: bench.bench_id, experiment_id: ex.experiment_id, target_id: target.target_id, risk: def.risk });
  TEL.emit('bench_scenario_start', { scenario: def.id, bench_id: bench.bench_id, experiment_id: ex.experiment_id });

  // 5..12: executar como EXPERIMENTO (attempt + gate pré + execução + gate pós + undo/verify + stop/cleanup)
  const r = await EXP.run({
    experiment_id: ex.experiment_id,
    tool: 'hv_bench_exec',
    args: { scenario: def.id },
    target,
    gate: 'on',
    expect_crash: def.expect_crash === true,
    listener: opt.listener || null,
    rows: opt.rows || [],
    client_ready: true,
    client_place: null,
    decide: opt.decide,
    executor: async (exec) => {
      const ctx = {
        bench, dir: bench.dir, pid: bench.pid, target,
        step: async (tool, args) => {
          const a = Object.assign({}, args || {});
          const tid = a.target_id; delete a.target_id; delete a.__target;
          if (tid && tid !== target.target_id) {
            return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_MISMATCH',
              requested_target_id: tid, target_id: target.target_id, target_touched: false };
          }
          // dry_run segue o MESMO caminho do servidor: hv_mem_write com dry_run devolve PLANO (nao executa)
          if (tool === 'hv_mem_write' && a.dry_run === true) {
            return MUT.planMemoryWrite({ args: a, target, decision: exec.decision });
          }
          return exec.step(tool, a);
        },
        waitDeath: (ms) => BT.waitDeath(bench.bench_id, ms),
        observeDeath: () => BT.observeDeath({ bench_id: bench.bench_id }),
      };
      const out = await SCEN.runScenario(def.id, ctx);
      out.side_effect_registered = true;   // os passos registram os próprios side effects
      out.attempt_id = exec.attempt_id;
      return out;
    },
    afterGate: async (ag) => {
      const out = ag.out || {};
      // 10+11. undo (quando reversível) + verificação de restauração
      const upd = {};
      const pend = out.pending_undo;
      if (pend && pend.token) {
        const undo = await ag.step('hv_mem_undo', { id: pend.token });
        const reread = await ag.step('hv_mem_read', { va: pend.va, n: pend.n || 16 });
        const restored = !!(undo && undo.ok && undo.restored === true && SCEN.norm(reread && reread.hex) === SCEN.norm(pend.expect_hex));
        upd.undo = { executed: true, token: pend.token, restored: !!(undo && undo.restored), verified: !!(undo && undo.verified), reread_hex: SCEN.norm(reread && reread.hex), expect_hex: SCEN.norm(pend.expect_hex) };
        upd.restore_verified = restored;
        if (!restored) upd.ok = false;
        if (undo && undo.side_effect_ref) upd.side_effect_refs = (out.side_effect_refs || []).concat([undo.side_effect_ref]);
      }
      // 12. encerrar e limpar o alvo (kill garantido + remoção dos temporários)
      const stop = BT.stop({ bench_id: bench.bench_id });
      const clean = BT.cleanup({ bench_id: bench.bench_id });
      upd.target_lifecycle = { stopped: stop.dead === true, was_alive: stop.was_alive, cleaned: clean.dir_removed === true,
        stop_ok: stop.ok === true, cleanup_ok: clean.ok === true };
      if (stop.ok !== true || clean.ok !== true) upd.ok = false;
      return { update: upd };
    },
  });

  // 13. relatório: persiste a corrida com TODA a evidência (o relatório formatado sai do hv_bench_report)
  const rec = {
    kind: 'bench_run', run_id: runId(), scenario: def.id, risk: def.risk, reversible: def.reversible,
    bench_id: bench.bench_id, pid: bench.pid, target_id: target.target_id, experiment_id: ex.experiment_id,
    attempt_id: (r.attempt && r.attempt.attempt_id) || null, created_bench: created,
    result: r, at: new Date().toISOString(), ts: nowMs(), request_id: rid,
  };
  append(rec);
  TEL.emit('bench_scenario_complete', { scenario: def.id, bench_id: bench.bench_id, experiment_id: ex.experiment_id,
    ok: !!(r.result && r.result.ok), verdict: r.verdict });
  TEL.emit('bench_run_complete', { scenario: def.id, bench_id: bench.bench_id, experiment_id: ex.experiment_id,
    run_id: rec.run_id, verdict: r.verdict, ok: r.ok === true });
  return {
    ok: r.ok === true, exit: r.exit, verdict: r.verdict, tool: 'hv_bench_run',
    scenario: def.id, bench_id: bench.bench_id, target_id: target.target_id,
    experiment_id: ex.experiment_id, attempt: r.attempt || null, gates: { pre: r.gates && r.gates.pre ? { gate_id: r.gates.pre.gate_id, verdict: r.gates.pre.verdict } : null,
      post: r.gates && r.gates.post ? { gate_id: r.gates.post.gate_id, verdict: r.gates.post.verdict } : null },
    crash: r.crash || (r.result && r.result.crash) || null,
    quarantined: r.quarantined === true ? true : undefined,
    scenario_result: r.result || null,
    run_id: rec.run_id,
    expected: r.result && r.result.expected || null,
    observed: r.result && r.result.observed || null,
    delta: r.result && r.result.delta || null,
    undo: (r.result && r.result.undo) || null,
    target_lifecycle: (r.result && r.result.target_lifecycle) || null,
  };
}

// ---------------------------------------------------------------- report (baseado em EVIDÊNCIA)
// o = { experiment_id | attempt_id | run_id | since_min, parity? }
function report(o) {
  const opt = o || {};
  const runs = readAll().filter((r) => r.kind === 'bench_run');
  let rec = null;
  if (opt.run_id) rec = runs.find((r) => r.run_id === opt.run_id) || null;
  else if (opt.experiment_id) rec = runs.find((r) => r.experiment_id === opt.experiment_id) || null;
  else if (opt.attempt_id) rec = runs.find((r) => r.attempt_id === opt.attempt_id) || null;
  else if (Number.isFinite(opt.since_min)) rec = runs.filter((r) => nowMs() - r.ts <= opt.since_min * 60000).sort((a, b) => b.ts - a.ts)[0] || null;
  else rec = runs.sort((a, b) => b.ts - a.ts)[0] || null;
  if (!rec) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_report', error: 'BENCH_RUN_DESCONHECIDO',
      filtro: { experiment_id: opt.experiment_id || null, attempt_id: opt.attempt_id || null, run_id: opt.run_id || null, since_min: opt.since_min || null } };
  }
  const r = rec.result || {};
  const res = r.result || {};
  const ex = EXP.stateOf(rec.experiment_id);
  const att = (ex && (ex.attempts_detail || []).find((a) => a.attempt_id === rec.attempt_id)) || null;
  const gates = GATE.readAll().filter((g) => g.experiment_id === rec.experiment_id);
  const gatePre = gates.find((g) => g.phase === 'pre') || null;
  const gatePost = gates.find((g) => g.phase === 'post') || null;
  const seRefs = [];
  const L = require('./ledger.js');
  const se = L.readAll().filter((s) => s.kind === 'side_effect' && rec.attempt_id && s.attempt_id === rec.attempt_id);
  for (const s of se) seRefs.push({ effect: s.effect, undo_token: s.undo_token || null, reversible: !!s.reversible,
    before_sha256: s.before_sha256 || null, after_sha256: s.after_sha256 || null, target_kind: s.target_kind || null, ts: s.ts });

  const crashDetected = !!(res.crash && res.crash.detected) || rec.scenario === 'crash_simulation' && (r.verdict === 'crash_suspected');
  const undo = res.undo || (r.result && r.result.undo) || null;
  const mutated = !!(res.pending_undo && res.pending_undo.token) || !!(undo && undo.executed) || (se.length > 0) || ((res.observed && res.observed.died === true) === true && rec.scenario === 'crash_simulation');
  const revertReq = rec.reversible === true && mutated;
  const evidence = {
    pre_run: !!gatePre, post_run: !!gatePost, attempt: !!att,
    exec_ok: !!(res && res.ok === true), gates_pass: !!(gatePre && gatePre.verdict === 'pass' && gatePost && gatePost.verdict === 'pass'),
    undo_executed: !!(undo && undo.executed), undo_restored: !!(undo && undo.restored),
    side_effects_n: se.length, crash_detected: crashDetected,
  };
  let verdict;
  if (crashDetected) verdict = 'crash_suspected';
  else if (!gatePre || !gatePost) verdict = 'inconclusive';
  else if (gatePre.verdict !== 'pass') verdict = 'blocked';
  else if (gatePost.verdict === 'fail') verdict = 'failed';
  else if (res && res.ok === false) verdict = 'failed';
  else if (revertReq && !(undo && undo.executed && undo.restored === true)) verdict = 'failed';
  else if (res && res.ok === true) verdict = 'passed';
  else verdict = 'inconclusive';

  const out = {
    ok: true, exit: 0, verdict, tool: 'hv_bench_report',
    run_id: rec.run_id, experiment_id: rec.experiment_id, attempt_id: rec.attempt_id,
    scenario: rec.scenario,
    target: { target_id: rec.target_id, kind: 'bench', bench_id: rec.bench_id, pid: rec.pid || null, binary: 'hv-bench-target.exe' },
    expected: res.expected || null,
    observed: res.observed || null,
    delta: res.delta || null,
    side_effects: seRefs,
    undo: undo || { executed: false, restored: null, verified: null },
    crash: { detected: crashDetected, refs: crashDetected ? [rec.scenario + ':' + rec.run_id] : [],
      exit_code: res.crash && res.crash.exit_code !== undefined ? res.crash.exit_code : null,
      phase: res.crash && res.crash.phase || null },
    target_lifecycle: res.target_lifecycle || null,
    gates: { pre: gatePre ? gatePre.gate_id : null, post: gatePost ? gatePost.gate_id : null },
    evidence, evidence_refs: [rec.run_id].concat(gatePre ? [gatePre.gate_id] : []).concat(gatePost ? [gatePost.gate_id] : []),
    quarantined: r.quarantined === true || (crashDetected && true) || false,
    gate_pre: gatePre ? { gate_id: gatePre.gate_id, verdict: gatePre.verdict, target_kind: gatePre.captured ? gatePre.captured.target_kind : null } : null,
    gate_post: gatePost ? { gate_id: gatePost.gate_id, verdict: gatePost.verdict, target_kind: gatePost.captured ? gatePost.captured.target_kind : null } : null,
    ts: new Date().toISOString(),
  };
  // paridade: declarada no relatório (nunca silenciosa)
  try {
    const PAR = require('./bench_parity.js');
    out.parity = PAR.run({ bench_target: BT.targetFor({ bench_id: rec.bench_id }) || null, prod_target: opt.prod_target || null,
      tool: 'hv_mem_write', run_record: rec, gates: { pre: gatePre, post: gatePost } });
  } catch (e) {
    out.parity = { ok: false, error: 'PARITY_FALHOU: ' + String((e && e.message) || e).slice(0, 160) };
  }
  append({ kind: 'bench_report', run_id: rec.run_id, verdict, at: new Date().toISOString(), ts: nowMs() });
  TEL.emit('bench_report_generated', { run_id: rec.run_id, scenario: rec.scenario, verdict, experiment_id: rec.experiment_id });
  return out;
}

// list() — corridas recentes (para o operador)
function listRuns(limit) {
  const runs = readAll().filter((r) => r.kind === 'bench_run').sort((a, b) => b.ts - a.ts).slice(0, Math.max(1, Math.min(50, Number(limit) || 10)));
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_report', file: RUNS, n: runs.length, runs: runs.map((r) => ({ run_id: r.run_id, scenario: r.scenario, bench_id: r.bench_id, experiment_id: r.experiment_id, verdict: r.result && r.result.verdict, ok: r.result && r.result.ok === true, ts: new Date(r.ts).toISOString() })) };
}

module.exports = { RUNS, run, report, listRuns, readAll };
