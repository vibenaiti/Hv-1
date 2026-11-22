// mutate.js — v1.61 E2: DRY-RUN -> BACKUP -> ESCRITA -> VERIFICACAO -> SIDE EFFECT -> UNDO.
//
// Regra que isto fecha: hv_mem_write escrevia com um flag e devolvia um registro solto. Aqui a mutacao tem
// contrato: PLANO (sem tocar o alvo) -> validacao de novo -> backup OBRIGATORIO com undo_token -> leitura
// pos-escrita -> evento side_effect no ledger (hashes, nunca conteudo) -> undo pelo token.
//
// Nada aqui decide politica: recebe a decisao ja' tomada (policy.decide) e executa SO' se allow+real.
'use strict';
const crypto = require('node:crypto');
const fs = require('node:fs');
const L = require('./ledger.js');
const TEL = require('./telemetry.js');
const SEC = require('./security.js');
const ST = require('./state.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const BACKUP_DIR = process.env.HV2_BACKUPS || 'C:\\hv\\backups';

function sha256Bytes(buf) { return crypto.createHash('sha256').update(buf).digest('hex'); }
function sha256Text(s) { return sha256Bytes(Buffer.from(String(s), 'utf8')); }
function decodeHex(h) {
  try { return Buffer.from(String(h).replace(/\s+/g, ''), 'hex'); } catch (e) { return null; }
}
function normHex(h) { return String(h || '').replace(/\s+/g, '').toLowerCase(); }
function isHex(h) { const s = String(h || '').replace(/\s+/g, ''); return s.length > 0 && s.length % 2 === 0 && /^[0-9a-fA-F]+$/.test(s); }
function isVa(v) { return /^0x[0-9a-fA-F]+$/.test(String(v || '')) || /^\d+$/.test(String(v || '')); }
function vaNumber(v) { try { return BigInt(String(v)); } catch (e) { return null; } }

// ---------------------------------------------------------------- validacao de argumentos da escrita
// Tudo que o LLM manda e' validado aqui: endereco, hex, tamanho, alinhamento. Nunca "confia no argumento".
function validateWriteArgs(args, opts) {
  const a = args || {};
  const o = opts || {};
  const problems = [];
  if (!a.va) problems.push('va obrigatorio');
  else if (!isVa(a.va)) problems.push('va nao e hex 0x... nem decimal: ' + String(a.va).slice(0, 40));
  if (!a.hex) problems.push('hex obrigatorio');
  else if (!isHex(a.hex)) problems.push('hex invalido (esperado numero par de digitos hex)');
  const hex = normHex(a.hex);
  const bytes = hex.length / 2;
  if (bytes < 1) problems.push('bytes tem de ser >= 1');
  if (bytes > 4096) problems.push('bytes > 4096 (limite de escrita desta etapa)');
  let aligned = null, warn = null, align_error = false;
  const n = vaNumber(a.va);
  if (n !== null) {
    aligned = (n % 8n) === 0n;
    if (!aligned) {
      if (o.require_alignment === true) { align_error = true; problems.push('va nao e 8-alinhado (require_alignment=true)'); }
      else warn = 'va nao e 8-alinhado (permitido, mas leitura/escrita parciais podem cruzar pagina)';
    }
  }
  return { ok: problems.length === 0, problems, hex, bytes, aligned, warning: warn, align_error, require_alignment: o.require_alignment === true };
}

function backupCount() {
  try { return fs.readdirSync(BACKUP_DIR).filter((f) => /\.bin$/.test(f)).length; } catch (e) { return 0; }
}

// ---------------------------------------------------------------- PLANO (dry-run): nao toca o alvo
function planMemoryWrite(o) {
  const opt = o || {};
  const v = validateWriteArgs(opt.args, { require_alignment: (opt.args && opt.args.require_alignment) === true });
  const target = opt.target || null;
  const plan = {
    tool: 'hv_mem_write', dry_run: true, applied: false, target_touched: false,
    target_id: (target && target.target_id) || null, target_pid: (target && target.components && target.components.pid) || null,
    target_kind: (opt.target && opt.target.kind) || null,
    would: { va: opt.args && opt.args.va, hex: v.hex, bytes: v.bytes, aligned: v.aligned },
    validation: { ok: v.ok, problems: v.problems, warning: v.warning, align_error: v.align_error || false },
    requires: ['target_bound', 'proof_fresh', 'binary_hash', 'backup', 'undo_token', 'confirm:true', 'mode:bench'],
    rollback: 'hv_mem_undo (token devolvido pela escrita)',
    policy: { audit_ref: opt.decision && opt.decision.audit_ref, decision: opt.decision && opt.decision.decision, mode: opt.decision && opt.decision.mode, reason: opt.decision && opt.decision.reason },
    steps: ['validar (esta resposta)', 'hv_mem write SEM --confirm: le before/after e protect', 'confirm:true: backup + aplica + verifica', 'ler depois e comparar', 'gravar side_effect com before_sha256/after_sha256/undo_token'],
    note: 'NENHUM byte foi escrito: esta resposta e o plano. Para executar: dry_run=false + confirm=true + mode=bench.',
  };
  if (!v.ok) return Object.assign(plan, { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_ARG_INVALIDO', problems: v.problems });
  if (!target || !target.target_id) return Object.assign(plan, { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_NOT_BOUND' });
  // dry-run do BINARIO: le before/after/protect sem gravar (sem --confirm). Prova de que nao haver backup novo.
  const b0 = backupCount();
  const r = ST.memWrite({ pid: target.components.pid, va: opt.args.va, hex: v.hex, confirm: false, __target: target });
  const b1 = backupCount();
  plan.readback = { ok: !!r.ok, before: r.before || null, after: r.after || null, n: r.n || null, protect: r.protect, error: r.error || null };
  plan.backups_before = b0; plan.backups_after = b1; plan.backup_created = b1 !== b0;
  plan.plan_valid = !!(r.ok && !plan.backup_created && r.before !== undefined);
  if (!r.ok) {
    return Object.assign(plan, { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_PLANO_FALHOU',
      motivo: 'o dry-run do binario nao conseguiu ler o endereco: ' + String(r.error || 'sem detalhe').slice(0, 160) });
  }
  return Object.assign(plan, { ok: true, exit: 0, verdict: 'ok', dry_run: true });
}

// ---------------------------------------------------------------- EXECUCAO real
function executeMemoryWrite(o) {
  const opt = o || {};
  const target = opt.target || null;
  const decision = opt.decision || {};
  const requestId = opt.request_id || decision.request_id || null;
  const v = validateWriteArgs(opt.args, { require_alignment: (opt.args && opt.args.require_alignment) === true });

  if (!v.ok) return { ok: false, exit: 3, verdict: 'sem_premissa', error: v.align_error ? 'ERROR_ALINHAMENTO' : 'ERROR_ARG_INVALIDO',
    problems: v.problems, target_touched: false };
  if (decision.decision !== 'allow') return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_NOT_ALLOWED', decision: decision.decision, denial_code: decision.denial_code || null, target_touched: false };
  if (!target || !target.target_id) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_NOT_BOUND', target_touched: false };
  if (decision.target_id && decision.target_id !== target.target_id) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_MISMATCH', want: target.target_id, got: decision.target_id, target_touched: false };
  }
  if ((opt.args && opt.args.confirm) !== true) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_CONFIRM_REQUIRED',
      hint: 'execucao real exige confirm=true (o dry-run devolve o plano)', target_touched: false };
  }
  const pid = target.components.pid;
  const t0 = Date.now();
  // io injetavel: o teste unitario exercita o pipeline sem escrever em processo nenhum
  const io = opt.io || { read: ST.memRead, write: ST.memWrite };
  // 1. leitura ANTES (fonte do before_sha256; independente do que o binario reporta)
  const before = io.read({ pid, va: opt.args.va, n: v.bytes, __target: target });
  if (!before || before.ok === false || !before.hex) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_LEITURA_ANTES',
      motivo: String((before && before.error) || 'sem hex'), target_touched: false };
  }
  // 2. escrita com backup (o binario grava backups/<id>.bin e o ledger dele)
  const w = io.write({ pid, va: opt.args.va, hex: v.hex, confirm: true, __target: target });
  const backupOk = !!(w && w.id && w.backup && fs.existsSync(w.backup));
  if (!w || w.ok === false) {
    return { ok: false, exit: 4, verdict: 'falso_positivo', error: 'ERROR_WRITE_FALHOU', write: w, target_touched: false,
      backup: w && w.backup ? w.backup : null };
  }
  // 3. backup/undo OBRIGATORIOS: sem eles a escrita nao pode ser considerada segura
  if (!backupOk) {
    const se = recordSideEffect({
      tool: 'hv_mem_write', effect: 'memory.write', target_id: target.target_id, target_kind: (target && target.kind) || null,
      request_id: requestId, attempt_id: decision.attempt_id || null, address: opt.args.va, bytes: v.bytes,
      before_hex: before.hex, after_hex: w.after || null, undo_token: null, reversible: false, backup: null,
      extra: { backup_missing: true, write_ok: !!w.ok, verified: !!w.verified, mode: decision.mode },
    });
    return { ok: false, exit: 4, verdict: 'falso_positivo', error: 'POLICY_BACKUP_MISSING',
      motivo: 'escrita reportou ok mas nao devolveu id/backup verificavel: estado NAO e' + ' reversivel',
      write: { id: w.id || null, verified: w.verified || null, after: w.after || null },
      applied: true, reversible: false, side_effect_ref: se && se.ref, target_touched: true };
  }
  // 4. leitura DEPOIS
  const after = io.read({ pid, va: opt.args.va, n: v.bytes, __target: target });
  const afterHex = after && after.hex ? after.hex : null;
  const matches = !!afterHex && normHex(afterHex) === v.hex;
  // 5. side effect (hashes, nunca conteudo)
  const se = recordSideEffect({
    tool: 'hv_mem_write', effect: 'memory.write', target_id: target.target_id, target_kind: (target && target.kind) || null,
    request_id: requestId, attempt_id: decision.attempt_id || null, address: opt.args.va, bytes: v.bytes,
    before_hex: before.hex, after_hex: afterHex || w.after || null, undo_token: w.id, reversible: true,
    backup: w.backup, extra: { verified: !!w.verified, post_read_ok: matches, mode: decision.mode,
      policy_audit_ref: decision.audit_ref || null, duration_ms: Date.now() - t0 },
  });
  TEL.emit('side_effect', { tool: 'hv_mem_write', effect: 'memory.write', target_id: target.target_id,
    address: opt.args.va, bytes: v.bytes, undo_token: w.id, reversible: true, post_read_ok: matches });
  return {
    ok: matches, exit: matches ? 0 : 4, verdict: matches ? 'ok' : 'falso_positivo',
    tool: 'hv_mem_write', applied: true, dry_run: false, target_touched: true,
    va: opt.args.va, n: v.bytes, before: before.hex, after: afterHex, requested: v.hex,
    post_read_ok: matches, verified: !!w.verified, undo_token: w.id, backup: w.backup,
    reversible: true, attempt_id: decision.attempt_id || null, policy_audit_ref: decision.audit_ref || null,
    side_effect_ref: se && se.ref, duration_ms: Date.now() - t0,
    error: matches ? undefined : 'ERROR_POS_WRITE_MISMATCH',
    destrava: matches ? undefined : 'usar hv_mem_undo ' + w.id + ' (o estado anterior esta no backup)',
  };
}

// ---------------------------------------------------------------- UNDO
function undoMemoryWrite(o) {
  const opt = o || {};
  const id = opt.args && opt.args.id;
  if (!id) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ID_OBRIGATORIO' };
  const t0 = Date.now();
  // o undo pertence ao alvo da ESCRITA ORIGINAL (token -> side_effect), nao ao alvo corrente:
  // um undo de fixture nao pode ser atribuido ao cliente.
  let orig = null;
  try { orig = L.readAll().filter((r) => r.kind === 'side_effect' && r.undo_token === id && r.effect === 'memory.write').pop() || null; } catch (e) { orig = null; }
  const r = ST.memUndo({ id });
  TEL.emit('undo', { tool: 'hv_mem_undo', id, ok: !!(r && r.ok), restored: !!(r && r.restored), verified: !!(r && r.verified) });
  if (!r || r.ok === false) {
    return { ok: false, exit: 4, verdict: 'falso_positivo', error: 'ERROR_UNDO_FALHOU', undo_token: id, undo: r,
      destrava: 'verificar se backups/<id>.bin existe e se o pid original ainda esta vivo' };
  }
  const se = recordSideEffect({
    tool: 'hv_mem_undo', effect: 'memory.undo', target_id: (orig && orig.target_id) || (opt.target && opt.target.target_id) || null,
    target_kind: (orig && orig.target_kind) || (opt.target && opt.target.kind) || null,
    request_id: opt.request_id || null, attempt_id: (opt.decision && opt.decision.attempt_id) || null,
    address: r.va || null, bytes: r.n || null, before_hex: null, after_hex: null, undo_token: id,
    reversible: true, backup: 'C:/hv/backups/' + id + '.bin',
    extra: { undo_of: id, restored: !!r.restored, verified: !!r.verified, duration_ms: Date.now() - t0,
      target_of_write: (orig && orig.target_id) || null, attempt_of_write: (orig && orig.attempt_id) || null },
  });
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_mem_undo', applied: true, restored: !!r.restored,
    verified: !!r.verified, undo_token: id, va: r.va || null, n: r.n || null, target_touched: true,
    side_effect_ref: se && se.ref, duration_ms: Date.now() - t0 };
}

// ---------------------------------------------------------------- side effect (ledger)
// REGRA: hash/endereco/tamanho/referencia. NUNCA o conteudo (hex, codigo, script).
function recordSideEffect(f) {
  const x = f || {};
  // hash SO' quando ha bytes de verdade: `sha256("")` num efeito sem before/after seria evidencia falsa
  const beforeBuf = x.before_hex ? decodeHex(x.before_hex) : null;
  const afterBuf = x.after_hex ? decodeHex(x.after_hex) : null;
  const rec = {
    kind: 'side_effect', tool: x.tool, target_id: x.target_id || null, request_id: x.request_id || null,
    attempt_id: x.attempt_id || null, effect: x.effect,
    address: x.address || null, bytes: x.bytes === undefined ? null : x.bytes,
    before_sha256: beforeBuf && beforeBuf.length ? sha256Bytes(beforeBuf) : null,
    after_sha256: afterBuf && afterBuf.length ? sha256Bytes(afterBuf) : (x.payload_sha256 || null),
    undo_token: x.undo_token === undefined ? null : x.undo_token,
    target_kind: x.target_kind || null,
    reversible: !!x.reversible, route_id: x.route_id || null, experiment_id: x.experiment_id || null,
    backup: x.backup || null, ts: Date.now(),
  };
  if (x.extra) rec.detail = x.extra;
  let written = false;
  try { L.appendLocked(rec, { owner: 'se-' + (x.request_id || process.pid) }); written = true; }
  catch (e) { TEL.emit('side_effect', { tool: x.tool, effect: x.effect, ledger_error: String((e && e.message) || e).slice(0, 160) }); }
  return { ref: 'se_' + crypto.createHash('sha1').update(JSON.stringify(rec)).digest('hex').slice(0, 12), recorded: written, rec };
}

// side effect generico para tools que mudam o alvo/lugar sem diff de bytes (inject/exec/place_run/...)
function genericSideEffect(o) {
  const opt = o || {};
  const decl = opt.decl || {};
  const args = opt.args || {};
  const target = opt.target || null;
  let payload = null, bytes = null;
  if (typeof args.code === 'string') { payload = sha256Text(args.code); bytes = Buffer.byteLength(args.code); }
  else if (typeof args.hex === 'string') { const b = decodeHex(args.hex); payload = b ? sha256Bytes(b) : null; bytes = b ? b.length : null; }
  else if (typeof args.script === 'string') { payload = sha256Text(args.script); bytes = Buffer.byteLength(args.script); }
  else if (typeof args.url === 'string') { payload = sha256Text(args.url); bytes = Buffer.byteLength(args.url); }
  const rec = recordSideEffect({
    tool: opt.tool, effect: decl.side_effect || 'effect.generic', target_id: (target && target.target_id) || null,
    target_kind: (target && target.kind) || null,
    request_id: opt.request_id || null, attempt_id: (opt.decision && opt.decision.attempt_id) || null,
    address: args.va || null, bytes, before_hex: null, after_hex: null, payload_sha256: payload,
    undo_token: null, reversible: !!decl.reversible, route_id: null,
    extra: { mode: opt.decision && opt.decision.mode, policy_audit_ref: opt.decision && opt.decision.audit_ref,
      ok: opt.result ? opt.result.ok !== false : null, irreversible_reason: decl.irreversible_reason || null,
      payload_kind: typeof args.code === 'string' ? 'code' : typeof args.hex === 'string' ? 'hex' : typeof args.script === 'string' ? 'script' : typeof args.url === 'string' ? 'url' : null },
  });
  TEL.emit('side_effect', { tool: opt.tool, effect: rec.rec.effect, target_id: rec.rec.target_id,
    bytes: rec.rec.bytes, reversible: rec.rec.reversible, recorded: rec.recorded });
  return rec;
}

// attempt: registra a TENTATIVA (usada pela associacao de crash -> quarentena)
function recordAttempt(o) {
  const opt = o || {};
  const rec = { kind: 'attempt', tool: opt.tool, attempt_id: opt.attempt_id || null, target_id: opt.target_id || null,
    request_id: opt.request_id || null, effect: opt.effect || null, mode: opt.mode || null, ts: Date.now() };
  try { L.appendLocked(rec, { owner: 'att-' + (opt.request_id || process.pid) }); } catch (e) { /* auditoria best-effort */ }
  return rec;
}

module.exports = {
  validateWriteArgs, planMemoryWrite, executeMemoryWrite, undoMemoryWrite,
  recordSideEffect, genericSideEffect, recordAttempt,
  sha256Bytes, sha256Text, decodeHex, normHex, isHex, isVa, backupCount, BACKUP_DIR,
};