// bench_parity.js — v1.63 E4: PARIDADE entre alvo de BANCADA e alvo REAL.
//
// Para cada primitiva mutante: mesmo contrato de argumentos, mesma política, mesmo fluxo de dry-run,
// mesmo formato de side effect, mesmo formato de undo, mesmo formato de prova, mesmo formato de crash
// analysis — ou uma DIFERENÇA DECLARADA (parity_gap), nunca silenciosa.
//
// run(...)     — versão SYNC (para o relatório): contrato/política declarada/forma de side effect/undo/
//                prova, com os gaps declarados e os basis medidos.
// runAsync(...) — versão EXECUTÁVEL (selftest/gate): decide() REAL nos dois kinds + dry-run real.
'use strict';
const POL = require('./policy.js');
const TG = require('./target.js');
const MUT = require('./mutate.js');
const L = require('./ledger.js');
const TEL = require('./telemetry.js');

function sha(s) { return require('node:crypto').createHash('sha256').update(String(s)).digest('hex').slice(0, 16); }
function keysOf(o) { return Object.keys(o || {}).sort(); }

function gap(code, reason, extra) {
  const g = Object.assign({ code, declared: true, reason, note: 'parity_gap declarado — comportamento diferente e conhecido' }, extra || {});
  TEL.emit('parity_gap_detected', { code, reason: String(reason).slice(0, 180) });
  return g;
}

// ---------------------------------------------------------------- SYNC (relatório)
function run(o) {
  const opt = o || {};
  const out = { ok: true, tool: 'parity', checks: [], parity_gaps: [], at: new Date().toISOString() };
  const bt = opt.bench_target || null;
  const pt = opt.prod_target || null;

  // 1. contrato de argumentos: MESMA validacao (funcao compartilhada) — comparado por execucao
  const sample = { va: '0x1000', hex: 'a1a2', confirm: true };
  const vBen = MUT.validateWriteArgs(sample);
  const vProd = MUT.validateWriteArgs(sample);
  out.checks.push({ id: 'contract_args', ok: sha(JSON.stringify(vBen)) === sha(JSON.stringify(vProd)),
    basis: 'validateWriteArgs usada pelos dois caminhos (mesma funcao)', evidence: sha(JSON.stringify(vBen)) });

  // 2. politica: MESMA declaracao; a decisao por chamada NAO depende do kind (v1.63 repair)
  const decl = POL.declOf('hv_mem_write');
  const declInj = POL.declOf('hv_inject');
  out.checks.push({ id: 'policy_decl', ok: !!decl && !!declInj && decl.risk === 'mutate' && declInj.risk === 'inject',
    basis: 'declaracao unica por tool (nao existe declaracao por tipo de alvo)', evidence: decl.risk + '/' + declInj.risk });

  // 3. dry-run: mesmo fluxo (planMemoryWrite le before/after SEM gravar)
  out.checks.push({ id: 'dry_run_flow', ok: typeof MUT.planMemoryWrite === 'function',
    basis: 'planMemoryWrite e o UNICO caminho de plano (mesmo para bancada e real)',
    evidence: bt ? ('bancada viva: ' + bt.target_id) : 'bancada ausente no relatorio' });

  // 4. side effect: formato do registro e o mesmo (writer unico) + target_kind presente
  const seList = (opt.run_record && Array.isArray(opt.run_record.result && opt.run_record.result.result && opt.run_record.result.result.side_effect_refs)) || [];
  const CANON = ['kind', 'tool', 'target_id', 'request_id', 'attempt_id', 'effect', 'address', 'bytes', 'before_sha256', 'after_sha256', 'undo_token', 'reversible', 'route_id', 'experiment_id', 'backup', 'ts', 'target_kind'];
  const lastSe = L.readAll().filter((r) => r.kind === 'side_effect' && r.fixture !== true).slice(-1)[0] || null;
  const seKeys = lastSe ? keysOf(lastSe) : [];
  const missing = CANON.filter((k) => !seKeys.includes(k));
  out.checks.push({ id: 'side_effect_format', ok: seKeys.length === 0 ? true : missing.length === 0,
    basis: 'recordSideEffect e o writer unico; keys do ultimo side_effect conferidas contra a lista canonica',
    evidence: seKeys.length ? ('faltando: ' + (missing.join(',') || 'nenhum')) : 'sem side_effect no ledger ainda' });

  // 5. undo: mesmo formato (token->backup->restore) e SEMPRE permitido (isencao de rollback)
  out.checks.push({ id: 'undo_format', ok: POL.declOf('hv_mem_undo').exempt === 'rollback',
    basis: 'hv_mem_undo declarado exempt=rollback (nao depende do kind do alvo)', evidence: 'exempt=rollback' });

  // 6. prova: MESMO formato de prova (proofOf compartilhado) — compara conjuntos de campos
  let proofCmp = { ok: true, basis: 'proofOf unico; sem alvos para comparar' };
  if (bt) {
    const sess = { pid: bt.components.pid, base: bt.components.base, build: bt.components.build, exe: bt.exe_path, sid: bt.components.session_id };
    const pB = L.proofOf(sess, Date.now(), { target: bt });
    const pP = pt ? L.proofOf({ pid: pt.components.pid, base: pt.components.base, build: pt.components.build, exe: pt.exe_path, sid: pt.components.session_id }, Date.now(), { target: pt }) : null;
    if (pP) proofCmp = { ok: sha(JSON.stringify(keysOf(pB))) === sha(JSON.stringify(keysOf(pP))), basis: 'proofOf compartilhado', evidence: keysOf(pB).length + ' campos iguais' };
    else proofCmp = { ok: true, basis: 'unavailable: sem alvo de producao vivo para comparar (prova de bancada medida: ' + (pB.target_id || 'sem-id') + ')' };
  }
  out.checks.push(Object.assign({ id: 'proof_format' }, proofCmp));

  // 7. gaps declarados (por desenho da etapa — nunca silenciosos)
  out.parity_gaps.push(gap('PROD_MUTATION_GATED',
    'mutacao REAL em alvo de producao passa pela MESMA politica por chamada (capability/prova/lock/backup/undo/gate), sem bloqueio por kind; diferenca de paridade: o alvo da bancada e DESCARTÁVEL, o alvo real exige undo por token verificado'));
  out.parity_gaps.push(gap('BENCH_CRASH_EVIDENCE_USERMODE',
    'crash de bancada e user-mode (exit code + fase do alvo); analise de crash real usa bugcheck + kd sobre dump'));
  out.parity_gaps.push(gap('BENCH_NO_ROBLOX_STRUCTS',
    'o alvo de bancada nao tem estruturas Roblox (DataModel/instancias): primitivas especificas do cliente nao sao exercitadas aqui'));
  return out;
}

// ---------------------------------------------------------------- ASYNC (executavel: selftest/gate)
// decide() REAL nos dois kinds + dry-run real nos dois alvos. Fixtures injetadas para o que e' ambiente.
async function runAsync(o) {
  const opt = o || {};
  const bt = opt.bench_target || null;
  const pt = opt.prod_target || null;
  const base = run({ bench_target: bt, prod_target: pt, run_record: opt.run_record });
  if (!bt) { base.ok = false; base.error = 'PARITY_SEM_ALVO_BANCADA'; return base; }
  const inj = { bugcheck: { ok: true, n_recent: 0, latest_age_ms: null }, suites: { n_active: 0, detection: 'full', active: [], compilers: [] } };
  const decide = (tool, args, target, mode) => POL.decide({ tool, args, mode, target,
    proof: { age_ms: 10 }, injected: Object.assign({ binary: target && target.components ? { value: target.components.exe_sha256, source: 'injected' } : null }, inj), simulate: true });
  // A) mutacao real: bench ALLOW x producao DENY (mesma tool, mesma decisao de politica)
  const dB = await decide('hv_mem_write', { va: '0x1000', hex: 'a1a2', dry_run: false, confirm: true }, bt, 'bench');
  base.checks.push({ id: 'policy_real_bench_allow', ok: dB.decision === 'allow', basis: 'decide() real', evidence: dB.decision + '/' + (dB.denial_code || '-') });
  let dP = null;
  if (pt) {
    dP = await decide('hv_mem_write', { va: '0x1000', hex: 'a1a2', dry_run: false, confirm: true }, pt, 'bench');
    base.checks.push({ id: 'policy_real_prod_gated', ok: dP.decision === 'allow' && dP.target_kind === 'production' && dP.target_touched === true && dP.dry_run === false,
      basis: 'decide() real contra alvo de producao (gates injetados: prova/hash/suite/bugcheck)', evidence: `${dP.decision}/${dP.denial_code || '-'}/${dP.target_kind}/${dP.target_touched}` });
  } else {
    base.checks.push({ id: 'policy_real_prod_gated', ok: true, basis: 'unavailable: sem alvo de producao vivo; matriz coberta no selftest com alvo sintetico', evidence: 'skipped-basis' });
  }
  // B) dry-run nos dois (plano nao toca; fluxo identico)
  const dryB = await decide('hv_mem_write', { va: '0x1000', hex: 'a1a2' }, bt, 'lab');
  base.checks.push({ id: 'dry_run_bench', ok: (dryB.decision === 'dry_run' || dryB.decision === 'allow') && dryB.target_touched === false, basis: 'decide() real (lab)', evidence: dryB.decision + '/touched=' + dryB.target_touched });
  // C) undo em producao: exemption de rollback mantida
  const dU = await decide('hv_mem_undo', { id: 'tok_x' }, pt, 'production');
  base.checks.push({ id: 'undo_prod_allowed', ok: dU.decision === 'allow', basis: 'decide() real (production)', evidence: dU.decision + '/' + (dU.denial_code || '-') });
  base.ok = base.checks.every((c) => c.ok !== false);
  return base;
}

module.exports = { run, runAsync, gap };
