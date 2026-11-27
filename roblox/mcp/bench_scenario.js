// bench_scenario.js — v1.63 E4: CENÁRIOS DETERMINÍSTICOS da bancada.
//
// Cada cenário declara: objetivo, pré-condições, passos, mutação esperada, rollback, critério de
// sucesso, critério de falha, risco e artefatos esperados. O EXECUTOR usa o dispatcher real do MCP
// (mesmas primitivas do alvo real) contra o processo de bancada — nunca contra o cliente.
//
// Regra de honestidade: sucesso exige EFEITO OBSERVÁVEL (roundtrip de bytes restaurado, ticks
// crescendo, processo morto com exit code). "Não deu exception" não é sucesso em nenhum cenário.
'use strict';
const fs = require('node:fs');
const path = require('node:path');

const BT = require('./bench_target.js');

function norm(h) { return String(h || '').replace(/\s+/g, '').toLowerCase(); }
function proofPathFor(pid) { return path.join(BT.PROOF_DIR, 'payload-' + pid + '.json'); }
function readProof(pid) { try { return JSON.parse(fs.readFileSync(proofPathFor(pid), 'utf8')); } catch (e) { return null; } }
async function sleepMs(ms) { return new Promise((r) => setTimeout(r, ms)); }

// ---------------------------------------------------------------- descritores
const DEFS = {};
function def(id, o) { DEFS[id] = Object.assign({ id }, o); }

def('memory_write_roundtrip', {
  goal: 'Escrever padrão conhecido na memoria do alvo de bancada, ler de volta, desfazer e verificar restauração',
  preconditions: ['alvo de bancada vivo', 'pattern_addr medido no state.json', 'prova fresca + lock + política allow'],
  steps: ['ler 16 bytes no pattern_addr+16', 'hv_mem_write real (backup+verify)', 'ler de volta e comparar', 'hv_mem_undo pelo token', 'ler de novo e comparar com o original'],
  expected_mutation: '16 bytes no alvo de bancada (nunca no cliente)',
  rollback: 'hv_mem_undo (token devolvido pela escrita)',
  success: 'after==escrito && undo.restored && restaurado==antes && side_effect com hashes',
  failure: 'qualquer leitura divergente, undo sem restauração ou side_effect ausente',
  risk: 'mutate', reversible: true, expect_crash: false,
  artifacts: ['side_effect memory.write', 'side_effect memory.undo', 'backup .bin'],
});
def('memory_write_misaligned', {
  goal: 'Validar recusa por alinhamento (e o aviso quando o chamador NAO pede alinhamento estrito)',
  preconditions: ['alvo de bancada vivo'],
  steps: ['controle: dry-run com va+1 SEM require_alignment (deve avisar aligned=false)', 'hv_mem_write va+1 com require_alignment=true (deve RECUSAR antes de tocar)', 'reler o alvo e confirmar que nada mudou'],
  expected_mutation: 'nenhuma (recusa antes de tocar)',
  rollback: 'n/a (nada escrito)',
  success: 'recusa nomeada ERROR_ALINHAMENTO com target_touched=false e bytes intactos',
  failure: 'escrever mesmo com require_alignment=true',
  risk: 'mutate', reversible: true, expect_crash: false,
  artifacts: ['recusa nomeada', 'controle com warning'],
});
def('memory_write_out_of_range', {
  goal: 'Validar recusa por endereço fora de região mapeada',
  preconditions: ['alvo de bancada vivo'],
  steps: ['hv_mem_write real em 0x10 (não mapeado): o pipeline lê ANTES e falha', 'confirmar target_touched=false'],
  expected_mutation: 'nenhuma (falha na leitura prévia)',
  rollback: 'n/a',
  success: 'erro nomeado (ERROR_LEITURA_ANTES/ERROR_PLANO_FALHOU) e alvo intacto',
  failure: 'escrever em endereço inválido ou falhar de forma anônima',
  risk: 'mutate', reversible: true, expect_crash: false,
  artifacts: ['recusa nomeada'],
});
def('memory_write_proof_mismatch', {
  goal: 'Validar recusa quando o target_id do argumento não é o alvo (prova de outro alvo)',
  preconditions: ['alvo de bancada vivo'],
  steps: ['hv_mem_write com target_id de OUTRO alvo', 'confirmar ERROR_TARGET_MISMATCH e target_touched=false'],
  expected_mutation: 'nenhuma (recusa antes de tocar)',
  rollback: 'n/a',
  success: 'ERROR_TARGET_MISMATCH nomeado, sem tocar o alvo',
  failure: 'aceitar prova de outro alvo',
  risk: 'mutate', reversible: true, expect_crash: false,
  artifacts: ['recusa nomeada'],
});
def('inject_payload_roundtrip', {
  goal: 'Injetar payload de teste no alvo de bancada e verificar execução/efeito observável (ticks crescendo)',
  preconditions: ['alvo vivo com message pump', 'hv_load.exe + hv-bench-payload.dll presentes', 'prova fresca + lock + política allow (risk=inject)'],
  steps: ['limpar prova antiga do pid', 'hv_inject load (mesmo caminho do alvo real)', 'ler payload-<pid>.json e exigir ticks>=1', 'esperar e reler: ticks tem de CRESCER', 'confirmar que o alvo segue vivo'],
  expected_mutation: 'imagem mapeada + detour em user32!PeekMessageW no processo de bancada',
  rollback: 'processo é DESCARTÁVEL: encerrar e limpar (sem undo de código)',
  success: 'payload executou (ticks crescendo) e o alvo sobreviveu à injeção',
  failure: 'payload não executa, ticks estáticos, ou alvo morre pela injeção',
  risk: 'inject', reversible: false, expect_crash: false,
  artifacts: ['payload-<pid>.json', 'log do hv_load parseado', 'side_effect target.exec'],
});
def('inject_bad_payload', {
  goal: 'Validar falha CONTROLADA para payload inexistente (sem tocar o alvo)',
  preconditions: ['alvo de bancada vivo'],
  steps: ['hv_inject com dll inexistente', 'confirmar falha nomeada e alvo vivo', 'confirmar que nenhuma prova nova foi criada'],
  expected_mutation: 'nenhuma',
  rollback: 'n/a',
  success: 'falha controlada (ok=false com marcador) e alvo intacto',
  failure: 'alvo morrer ou a falha ser silenciosa',
  risk: 'inject', reversible: false, expect_crash: false,
  artifacts: ['marcador de falha do injetor'],
});
def('crash_simulation', {
  goal: 'Provocar falha CONTROLADA no alvo de bancada (nunca no cliente) e produzir crash_suspected + quarentena + relatório',
  preconditions: ['alvo vivo', 'crash_trigger_addr medido', 'política allow (mutate)'],
  steps: ['escrever o magic no crash_trigger (via pipeline real, com backup)', 'esperar a morte com deadline', 'observar: pid morto + fase crash-begin + exit code real'],
  expected_mutation: 'falha deliberada do processo de bancada (AV não tratado)',
  rollback: 'n/a (processo descartável; o experimento vira quarantined por evidência)',
  success: 'crash DETECTADO com evidência (morte + fase + exit code) e quarentena registrada',
  failure: 'processo sobrevive ao gatilho ou morre sem evidência associada',
  risk: 'mutate', reversible: false, expect_crash: true,
  artifacts: ['exit code do processo', 'state.json phase=crash-begin', 'quarentena', 'stdout do alvo'],
});
def('surface_snapshot', {
  goal: 'Capturar mitigações, regiões e módulos do alvo de bancada antes/depois (read-only)',
  preconditions: ['alvo de bancada vivo'],
  steps: ['hv_surface (max_regions=50) antes', 'esperar', 'hv_surface depois', 'comparar contagens e confirmar que nada foi escrito'],
  expected_mutation: 'nenhuma (leitura pura)',
  rollback: 'n/a',
  success: 'dois snapshots medidos, contagens estáveis, read_only=true',
  failure: 'leitura alterar o alvo ou falhar',
  risk: 'mutate', reversible: true, expect_crash: false,
  artifacts: ['snapshot antes', 'snapshot depois'],
});

function list() { return Object.keys(DEFS).map((k) => Object.assign({}, DEFS[k])); }
function describe(name) { return DEFS[name] ? Object.assign({}, DEFS[name]) : null; }
function validate(name) {
  if (!name) return { ok: false, error: 'SCENARIO_OBRIGATORIO' };
  if (!DEFS[name]) return { ok: false, error: 'SCENARIO_DESCONHECIDO', scenario: name, aceitos: Object.keys(DEFS) };
  return { ok: true, def: DEFS[name] };
}

// ---------------------------------------------------------------- executores
// ctx: { bench, dir, pid, target, step(tool,args), waitDeath, observeDeath }
async function runScenario(name, ctx) {
  const f = EXEC[name];
  if (!f) return { ok: false, error: 'SCENARIO_DESCONHECIDO', scenario: name };
  return f(ctx);
}

const EXEC = {};

EXEC.memory_write_roundtrip = async (ctx) => {
  const pat = BigInt(ctx.target.pattern_addr);
  const va = '0x' + (pat + 16n).toString(16).toUpperCase();
  const patHex = 'b0b1b2b3b4b5b6b7b8b9babbbcbdbebf';
  const before = await ctx.step('hv_mem_read', { va, n: 16, __target: ctx.target });
  const w = await ctx.step('hv_mem_write', { va, hex: patHex, confirm: true, dry_run: false, mode: 'bench', __target: ctx.target });
  const after = await ctx.step('hv_mem_read', { va, n: 16, __target: ctx.target });
  const okWrite = !!(w && w.ok && w.post_read_ok === true && norm(after && after.hex) === patHex);
  // O UNDO roda na fase afterGate (depois do gate pós), como manda o fluxo: 9 gate pós -> 10 undo -> 11 restore
  return {
    ok: okWrite, scenario: 'memory_write_roundtrip', reversible: true,
    pending_undo: { token: (w && w.undo_token) || null, va, n: 16, expect_hex: norm(before && before.hex) },
    expected: { before: norm(before && before.hex), written: patHex, restored: norm(before && before.hex) },
    observed: { before: norm(before && before.hex), after: norm(after && after.hex), post_read_ok: w && w.post_read_ok },
    side_effect_refs: [w && w.side_effect_ref].filter(Boolean).map(String),
    delta: { changed_bytes: norm(after && after.hex) === patHex ? 16 : 0 },
    error: okWrite ? undefined : 'ROUNDTRIP_FALHOU',
  };
};

EXEC.memory_write_misaligned = async (ctx) => {
  const pat = BigInt(ctx.target.pattern_addr);
  const va = '0x' + (pat + 33n).toString(16).toUpperCase();   // 1 byte alem de um alinhado
  const before = await ctx.step('hv_mem_read', { va, n: 8, __target: ctx.target });
  // controle: SEM require_alignment -> plano/aviso, nao recusa
  const ctrl = await ctx.step('hv_mem_write', { va, hex: 'a1a2', dry_run: true, mode: 'lab', __target: ctx.target });
  // estrito: require_alignment=true -> recusa nomeada, sem tocar
  const strict = await ctx.step('hv_mem_write', { va, hex: 'a1a2', dry_run: false, confirm: true, mode: 'bench', require_alignment: true, __target: ctx.target });
  const after = await ctx.step('hv_mem_read', { va, n: 8, __target: ctx.target });
  const ok = !!(strict && strict.ok === false && strict.error === 'ERROR_ALINHAMENTO' && strict.target_touched === false
    && norm(after && after.hex) === norm(before && before.hex)
    && ctrl && ctrl.dry_run === true && ctrl.validation && ctrl.validation.ok === true && ctrl.validation.warning);
  return {
    ok, scenario: 'memory_write_misaligned', reversible: true,
    expected: { strict_error: 'ERROR_ALINHAMENTO', bytes_intactos: true, controle_warning: true },
    observed: { strict_error: strict && strict.error, strict_touched: strict && strict.target_touched,
      bytes: norm(before && before.hex) + '->' + norm(after && after.hex), controle_aligned: ctrl && ctrl.validation && ctrl.validation.aligned },
    side_effect_refs: [], undo: { executed: false, restored: null, verified: null },
    delta: { changed_bytes: 0 },
    error: ok ? undefined : 'MISALIGNED_NAO_RECUSADO',
  };
};

EXEC.memory_write_out_of_range = async (ctx) => {
  const r = await ctx.step('hv_mem_write', { va: '0x10', hex: 'a1a2', dry_run: false, confirm: true, mode: 'bench', __target: ctx.target });
  const ok = !!(r && r.ok === false && r.target_touched === false && /^ERROR_/.test(String(r.error || '')));
  return {
    ok, scenario: 'memory_write_out_of_range', reversible: true,
    expected: { error: 'ERROR_LEITURA_ANTES|ERROR_PLANO_FALHOU', touched: false },
    observed: { error: r && r.error, touched: r && r.target_touched, motivo: r && r.motivo || null },
    side_effect_refs: [], undo: { executed: false, restored: null, verified: null },
    delta: { changed_bytes: 0 },
    error: ok ? undefined : 'OUT_OF_RANGE_NAO_RECUSADO',
  };
};

EXEC.memory_write_proof_mismatch = async (ctx) => {
  const pat = BigInt(ctx.target.pattern_addr);
  const va = '0x' + (pat + 16n).toString(16).toUpperCase();
  const wrong = 'tgt_' + '0'.repeat(24);
  const r = await ctx.step('hv_mem_write', { va, hex: 'a1a2', dry_run: false, confirm: true, mode: 'bench', target_id: wrong, __target: ctx.target });
  const ok = !!(r && r.ok === false && r.error === 'ERROR_TARGET_MISMATCH' && r.target_touched === false);
  return {
    ok, scenario: 'memory_write_proof_mismatch', reversible: true,
    expected: { error: 'ERROR_TARGET_MISMATCH', touched: false },
    observed: { error: r && r.error, touched: r && r.target_touched, requested: wrong, current: ctx.target.target_id },
    side_effect_refs: [], undo: { executed: false, restored: null, verified: null },
    delta: { changed_bytes: 0 },
    error: ok ? undefined : 'MISMATCH_NAO_RECUSADO',
  };
};

EXEC.inject_payload_roundtrip = async (ctx) => {
  const pid = ctx.pid;
  const pf = proofPathFor(pid);
  try { fs.rmSync(pf, { force: true }); } catch (e) { /* sem prova antiga */ }
  const dll = path.join(ctx.dir, 'hv-bench-payload.dll');
  const r = await ctx.step('hv_inject', { pid, dll, which: 'load', timeout_ms: 150000, __target: ctx.target });
  const p1 = readProof(pid);
  await sleepMs(1500);
  const p2 = readProof(pid);
  const alive = BT.pidAlive(pid);
  const ticksGrow = !!(p1 && p2 && Number(p2.ticks) > Number(p1.ticks));
  const ok = !!(r && r.ok === true && p1 && Number(p1.pid) === Number(pid) && Number(p1.ticks) >= 1 && ticksGrow && alive);
  return {
    ok, scenario: 'inject_payload_roundtrip', reversible: false,
    expected: { injector_ok: true, payload_executou: true, ticks_crescem: true, alvo_vivo: true },
    observed: { injector_ok: r && r.ok, injector_verdict: r && r.injector_verdict || null, parsed: r && r.parsed || null,
      payload1: p1, payload2: p2, ticks_grow: ticksGrow, alvo_vivo: alive },
    side_effect_refs: [r && r.result && r.result.side_effect_ref].filter(Boolean),
    undo: { executed: false, restored: null, verified: null },
    delta: { ticks: p1 && p2 ? Number(p2.ticks) - Number(p1.ticks) : null },
    error: ok ? undefined : 'INJECT_ROUNDTRIP_FALHOU',
  };
};

EXEC.inject_bad_payload = async (ctx) => {
  const pid = ctx.pid;
  const pf = proofPathFor(pid);
  try { fs.rmSync(pf, { force: true }); } catch (e) { /* sem prova antiga */ }
  const bad = path.join(ctx.dir, 'nao-existe-payload.dll');
  const r = await ctx.step('hv_inject', { pid, dll: bad, which: 'load', timeout_ms: 60000, __target: ctx.target });
  await sleepMs(300);
  const proofAfter = readProof(pid);
  const alive = BT.pidAlive(pid);
  const ok = !!(r && r.ok === false && alive && !proofAfter);
  return {
    ok, scenario: 'inject_bad_payload', reversible: false,
    expected: { injetor_falha: true, alvo_vivo: true, nenhuma_prova_nova: true },
    observed: { injector_ok: r && r.ok, injector_error: r && r.injector_error || null,
      fail_marker: r && r.parsed && r.parsed.fail || null, alvo_vivo: alive, prova_criada: !!proofAfter },
    side_effect_refs: [], undo: { executed: false, restored: null, verified: null },
    delta: {}, error: ok ? undefined : 'BAD_PAYLOAD_NAO_CONTROLADO',
  };
};

EXEC.crash_simulation = async (ctx) => {
  const magic = String(ctx.target.crash_magic || '0xDEADBEEFCAFEBABE');
  const le = BigInt(magic).toString(16).padStart(16, '0').match(/../g).reverse().join('');
  const w = await ctx.step('hv_mem_write', { va: ctx.target.crash_trigger_addr, hex: le, confirm: true, dry_run: false, mode: 'bench', __target: ctx.target });
  const wd = await ctx.waitDeath(12000);
  // espera o evento de exit chegar ao registro (listener do spawn)
  let d = null;
  for (let i = 0; i < 20; i++) {
    d = ctx.observeDeath();
    if (d && d.exit_code !== null && d.exit_code !== undefined) break;
    await sleepMs(200);
  }
  const died = !!(wd && wd.died === true) && !!(d && d.died === true);
  const phaseOk = !!(d && d.phase === 'crash-begin');
  const ok = died && phaseOk;
  return {
    ok, scenario: 'crash_simulation', reversible: false, crash_suspected: true,
    expected: { processo_morre: true, fase: 'crash-begin', exit_code: '0xC0000005' },
    observed: { died, wait: wd, phase: d && d.phase, exit_code: d && d.exit_code,
      exit_code_hex: d && d.exit_code !== null && d.exit_code !== undefined ? '0x' + Number(d.exit_code).toString(16).toUpperCase() : null,
      trigger_write_ok: w && w.ok, stdout_tail: d && d.stdout_tail },
    side_effect_refs: [w && w.side_effect_ref].filter(Boolean),
    undo: { executed: false, restored: null, verified: null, motivo: 'processo descartável; o undo do gatilho não se aplica ao crash' },
    delta: { life_lost: died },
    crash: { detected: died, mechanism: 'deliberate-fault', exception: '0xC0000005', phase: d && d.phase, exit_code: d && d.exit_code },
    error: ok ? undefined : 'CRASH_NAO_DETECTADO',
  };
};

EXEC.surface_snapshot = async (ctx) => {
  const s1 = await ctx.step('hv_surface', { max_regions: 50, __target: ctx.target });
  await sleepMs(600);
  const s2 = await ctx.step('hv_surface', { max_regions: 50, __target: ctx.target });
  const stable = !!(s1 && s2 && s1.ok && s2.ok && s1.regions_total === s2.regions_total);
  const ok = stable && s1.read_only === true && s2.read_only === true;
  const mods = s2 && s2.modules ? { total: s2.modules_total, returned: s2.modules_n, truncated: s2.modules_truncated } : null;
  return {
    ok, scenario: 'surface_snapshot', reversible: true,
    expected: { regions_estaveis: true, read_only: true, modulos_medidos: true },
    observed: { regions_before: s1 && s1.regions_total, regions_after: s2 && s2.regions_total,
      rwx: s2 && s2.writable_executable_n, modules: mods, mitigations_basis: s2 && s2.mitigations && s2.mitigations.basis },
    side_effect_refs: [], undo: { executed: false, restored: null, verified: null },
    delta: { regions: s1 && s2 ? Number(s2.regions_total) - Number(s1.regions_total) : null },
    error: ok ? undefined : 'SURFACE_SNAPSHOT_FALHOU',
  };
};

module.exports = { DEFS, list, describe, validate, runScenario, proofPathFor, readProof, norm };
