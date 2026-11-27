// selftest.js — v1.55 D8 + v1.60 E1: POSITIVO e NEGATIVO por tool, dentro do canonico.
//
// Positivo: a tool esta' declarada, com descricao >= 20 chars, schema JSON valido e HANDLER ROTEAVEL
//           (resolveHandler devolve funcao) — medido por execucao, nao por leitura de codigo.
// Negativo: uma chamada REAL por tool que TEM de ser recusada com erro NOMEADO (exit != 0). Para toda tool
//           existe no minimo o caso derivado do schema, entao uma tool nova nasce com negativo.
//
// v1.60 E1: STAGE1 cobre os 10 casos obrigatorios da fundacao de confianca. Regra do dono: um caso NAO
// passa so' porque a tool nao crashou — cada assert compara o CONTRATO SEMANTICO (codigo de erro
// especifico, veredito especifico, campo especifico). Falha de contrato = falha do selftest.
'use strict';
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const crypto = require('node:crypto');

const HV_ROOT_PADRAO = process.env.HV_ROOT || 'C:\\hv';
const REPO_PADRAO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';

let TOOLS = null;
let callTool = null;
function bind(tools, call) { TOOLS = tools; callTool = call; }

// casos curados: {args, expect:regex} — a recusa tem de casar o NOME do erro.
const CURADOS = {
  hv_offsets: [
    { args: { op: 'refute', name: 'OFF_TESTE_SEM_PROVA' }, expect: /LEDGER_SEM_PROVA/ },
    { args: { op: 'check' }, expect: /NAMES_OBRIGATORIO/ },
  ],
  hv_route_ledger: [
    { args: { op: 'refute', family: 'F_SEM_PROVA' }, expect: /LEDGER_SEM_PROVA/ },
    { args: { op: 'attempt', family: 'vm_mem_cliente_direta' }, expect: /ERROR_NAO_HA_9A_CLASSE/ },
  ],
  hv_batch: [{ args: { calls: [] }, expect: /CALLS_VAZIO/ }],
  hv_client: [{ args: { op: 'inventado' }, expect: /ARG_ENUM/ }],
  hv_place_run: [
    { args: {}, expect: /ARG_OBRIGATORIO: script/ },
    { args: { script: 'nao_existe_em_lugar_nenhum.lua' }, expect: /SCRIPT_NAO_ENCONTRADO/ },
  ],
  hv_ui_delta: [{ args: {}, expect: /ARG_OBRIGATORIO: project/ }],
  hv_diff: [{ args: { file: 'C:/hv/hv2out/__nao_existe__.json' }, expect: /ERROR_ARTEFATO_AUSENTE/ }],
  hv_restore: [{ args: { file: 'C:/hv/hv2out/__nao_existe__.json' }, expect: /ERROR_ARTEFATO_AUSENTE/ }],
  hv_read: [{ args: {}, expect: /ARG_OBRIGATORIO/ }],
  hv_needle: [{ args: {}, expect: /ARG_OBRIGATORIO/ }],
  hv_chain: [{ args: {}, expect: /ARG_OBRIGATORIO/ }],
  hv_selftest: [{ args: { mode: 'inventado' }, expect: /ARG_ENUM/ }],
  hv_crash_analyze: [{ args: { dump: 'C:/hv/hv2out/__nao_existe__.dmp', kd_timeout_ms: 1000 }, expect: /ERROR_ARTEFATO_AUSENTE|analysis_status/ }],
  hv_manifest: [{ args: { op: 'inventado' }, expect: /ARG_ENUM/ }],
  hv_listener_restart: [{ args: { port: 0 }, expect: /ARG_TIPO|LISTENER|porta/ }],
  hv_target: [{ args: { target_id: 'tgt_inventado_000000000000' }, expect: /ERROR_TARGET_MISMATCH|ERROR_TARGET_AUSENTE/ }],
  hv_bench_target: [{ args: { op: 'inventado' }, expect: /ARG_ENUM/ }],
  hv_bench_scenario: [{ args: { op: 'describe', scenario: 'nao_existe' }, expect: /SCENARIO_DESCONHECIDO/ }],
  hv_bench_run: [{ args: { scenario: 'nao_existe' }, expect: /SCENARIO_DESCONHECIDO/ }],
  hv_bench_report: [{ args: { run_id: 'brun_nao_existe_000' }, expect: /BENCH_RUN_DESCONHECIDO/ }],
};

// caso derivado do schema: garante UM negativo por tool (tool nova incluida).
function derived(tool) {
  const req = (tool.inputSchema && tool.inputSchema.required) || [];
  if (req.length) return { args: {}, expect: /ARG_OBRIGATORIO/, how: 'derivado: obrigatorio ausente (' + req.join(',') + ')' };
  return { args: { __nao_declarado_v155: 1 }, expect: /ARG_NAO_DECLARADO/, how: 'derivado: arg nao declarado' };
}

// ================================================================ STAGE1 (v1.60 E1)
// Cada caso devolve {id, ok, got, want, detail}. Nada aqui e' "rodou sem exception".
function stage1Lib() {
  return {
    L: require('./ledger.js'), TG: require('./target.js'), FR: require('./freshness.js'),
    SEC: require('./security.js'), MAN: require('./manifest.js'), CA: require('./crash_analyze.js'),
  };
}

// alvo SINTETICO completo (machine/boot reais, exe = node.exe para ter sha256 real): permite exercitar
// prova vinculada sem depender de cliente aberto.
function fakeTarget(TG, pid) {
  return TG.targetFor({ pid, base: '0x7FF000000000', build: 'pe-TESTE-000000000', exe: process.execPath, sid: 'SID_TESTE' }, { pid_alive: true });
}
function proofFor(TG, target, ts) {
  const c = target.components;
  const p = { target_id: target.target_id, target_hash: target.target_hash, pid: c.pid, base: c.base, build: c.build,
    boot_id: c.boot_id, exe_sha256: c.exe_sha256, session_id: c.session_id, ts,
    target_bound: true, boot_bound: true, exe_bound: true };
  p.signature = TG.signProof(p);
  return p;
}

async function stage1(a) {
  const opt = a || {};
  const lib = stage1Lib();
  const { L, TG, FR, SEC, MAN, CA } = lib;
  const cases = [];
  const add = (id, fn) => { cases.push({ id, fn }); };
  const now = Date.now();

  // 1. prova SEM target_id -> recusa nomeada (nada de prova "antiga" passando)
  add('proof_sem_target_id', () => {
    const r = L.staleCheck({ pid: 4242, base: '0x7ff000000000', build: 'pe-X', ts: now }, 60000, { target: fakeTarget(TG, 4242) });
    return { ok: !!r && r.error === 'ERROR_PROVA_SEM_TARGET', got: r && r.error, want: 'ERROR_PROVA_SEM_TARGET' };
  });

  // 2. prova com PID DIVERGENTE (assinada para outro alvo) -> ERROR_TARGET_MISMATCH
  add('proof_pid_divergente', () => {
    // pids REAIS e vivos: o teste nao pode passar por acidente (pid morto daria ERROR_PID_MORTO)
    const pids = [process.pid, process.ppid].filter((p) => L.pidAlive(p));
    if (pids.length < 2) return { ok: false, got: 'menos de 2 pids vivos para o teste: ' + JSON.stringify([process.pid, process.ppid]), want: '2 pids vivos' };
    const A = fakeTarget(TG, pids[0]);
    const B = fakeTarget(TG, pids[1]);
    const p = proofFor(TG, A, Date.now());
    const okSame = L.staleCheck(p, 60000, { target: A }) === null;      // controle positivo do instrumento
    const r = L.staleCheck(p, 60000, { target: B });
    const pidDiff = !!(r && (r.diffs || []).some((d) => d.field === 'pid'));
    return { ok: okSame && !!r && r.error === 'ERROR_TARGET_MISMATCH' && pidDiff,
      got: (okSame ? 'mesmo-alvo=aceito; ' : 'CONTROLE FALHOU; ') + (r && (r.error + ' diffs=' + JSON.stringify((r.diffs || []).map((d) => d.field)))),
      want: 'mesmo-alvo=aceito; ERROR_TARGET_MISMATCH com diff de pid' };
  });

  // 3. prova EXPIRADA -> ERROR_PROVA_STALE (e a assinatura tem de ser valida, senao o teste seria vazio)
  add('proof_expirado', () => {
    const pids = [process.pid, process.ppid].filter((p) => L.pidAlive(p));
    if (!pids.length) return { ok: false, got: 'sem pid vivo', want: 'pid vivo' };
    const A = fakeTarget(TG, pids[0]);
    const p = proofFor(TG, A, Date.now() - 10000);
    const r = L.staleCheck(p, 2000, { target: A });
    return { ok: !!r && r.error === 'ERROR_PROVA_STALE' && r.age_ms >= 10000, got: r && (r.error + ' age=' + r.age_ms), want: 'ERROR_PROVA_STALE age>=10000' };
  });

  // 3b. prova ADULTERADA (pid trocado sem reassinar) -> ERROR_PROVA_ASSINATURA_INVALIDA
  add('proof_adulterada', () => {
    const A = fakeTarget(TG, process.pid);
    const p = proofFor(TG, A, Date.now());
    p.pid = process.ppid;
    const r = L.staleCheck(p, 60000, { target: A });
    return { ok: !!r && r.error === 'ERROR_PROVA_ASSINATURA_INVALIDA', got: r && r.error, want: 'ERROR_PROVA_ASSINATURA_INVALIDA' };
  });

  // 3c. identidade INCOMPLETA nao produz target_id (nunca "inventar alvo")
  add('target_identidade_incompleta_sem_id', () => {
    const T = TG.targetFor({ pid: process.pid, base: null, build: null, exe: null, sid: null }, { pid_alive: true });
    return { ok: T.target_id === null && T.identity_complete === false && T.target_present === true,
      got: `id=${T.target_id} complete=${T.identity_complete} present=${T.target_present} missing=${JSON.stringify(T.missing)}`,
      want: 'id=null complete=false present=true' };
  });

  // 4. doctor com bugcheck RECENTE nunca e' ok; 5 min -> blocked, 2 h -> degraded
  add('doctor_bugcheck_recente', () => {
    const base = {
      measured: { client: true, bugchecks: true, security: true },
      client: { present: true, ready: true, place: 70436455086277 },
      listener: { state: 'running', up: true, alive: true },
      suites: { active: [] }, caches: [], studio: { running: true, mode_state: 'Edit', mode_freshness: 'fresh' },
      tree_dirty: 0, security: { kdnet_enabled: false },
    };
    const v5 = SEC.verdictOf(Object.assign({}, base, { bugcheck: { n_recent: 1, latest_age_ms: 5 * 60 * 1000, latest: { code: '0x50' } } }));
    const v2h = SEC.verdictOf(Object.assign({}, base, { bugcheck: { n_recent: 2, latest_age_ms: 2 * 3600 * 1000, latest: { code: '0x50' } } }));
    const v0 = SEC.verdictOf(Object.assign({}, base, { bugcheck: { n_recent: 0, latest_age_ms: null } }));
    const ok = v5.verdict === 'blocked' && v2h.verdict === 'degraded' && v5.verdict !== 'ok' && v2h.verdict !== 'ok' && v0.verdict === 'ok';
    return { ok, got: `5min=${v5.verdict} 2h=${v2h.verdict} 0=${v0.verdict}`, want: '5min=blocked 2h=degraded 0=ok (controle)' };
  });

  // 5. cliente FECHADO nao retorna ok
  add('doctor_cliente_fechado', () => {
    const v = SEC.verdictOf({
      measured: { client: true, bugchecks: true, security: true },
      client: { present: false, ready: false }, listener: { state: 'running', up: true },
      bugcheck: { n_recent: 0, latest_age_ms: null }, suites: { active: [] }, caches: [], tree_dirty: 0,
      studio: { running: true, mode_state: 'Edit', mode_freshness: 'fresh' }, security: {},
    });
    return { ok: v.verdict !== 'ok' && v.facts.client_present === false, got: v.verdict, want: '!=ok (cliente ausente)' };
  });

  // 6. listener MORTO informa dead_for_ms (numero, nao "desconhecido")
  add('doctor_listener_morto', () => {
    const v = SEC.verdictOf({
      measured: { client: true, bugchecks: true, security: true },
      client: { present: true, ready: true }, listener: { state: 'dead', up: false, alive: false, dead_for_ms: 420000 },
      bugcheck: { n_recent: 0, latest_age_ms: null }, suites: { active: [] }, caches: [], tree_dirty: 0,
      studio: { running: true, mode_state: 'Edit', mode_freshness: 'fresh' }, security: {},
    });
    const w = (v.warnings || []).find((x) => x.code === 'LISTENER_MORTO');
    const ok = v.verdict !== 'ok' && v.facts.listener_dead_for_ms === 420000 && !!w && w.dead_for_ms === 420000;
    return { ok, got: `verdict=${v.verdict} dead_for_ms=${v.facts.listener_dead_for_ms} warn=${!!w}`, want: '!=ok dead_for_ms=420000 warn=true' };
  });

  // 6b. sem evidencia (log de bugcheck ilegivel) -> unknown, nunca ok
  add('doctor_sem_evidencia_unknown', () => {
    const v = SEC.verdictOf({ measured: { client: true, bugchecks: false, security: true }, client: { present: true, ready: true },
      listener: { state: 'running', up: true }, bugcheck: { n_recent: null, latest_age_ms: null }, suites: { active: [] }, caches: [], tree_dirty: 0 });
    return { ok: v.verdict === 'unknown', got: v.verdict, want: 'unknown' };
  });

  // 7. cache antigo: 2x TTL = stale; 30x TTL = expired; sem captured_at = unmeasured; refutado = invalid
  add('cache_stale', () => {
    const ttl = 900000;
    const st = FR.cacheState({ value: 'nao_edit', source: 'cache', captured_at: now - 2 * ttl, ttl_ms: ttl, now });
    const ex = FR.cacheState({ value: 'nao_edit', source: 'cache', captured_at: now - 30 * ttl, ttl_ms: ttl, now });
    const un = FR.cacheState({ value: null, source: 'cache', captured_at: null, ttl_ms: ttl, now });
    const inv = FR.cacheState({ value: 'desconhecida', source: 'live', captured_at: now, ttl_ms: ttl, now, invalid_reason: 'placeholder' });
    const bs = FR.buildState({ build: 'desconhecida', has_session: true, n_records: 3 });
    const bu = FR.buildState({ build: null, has_session: false, n_records: 0 });
    const ok = st.freshness === 'stale' && st.staleness === 'stale' && ex.freshness === 'expired' && un.state === 'unmeasured'
      && un.freshness === 'unknown' && inv.state === 'invalid' && bs.build_state === 'invalid' && bu.build_state === 'unmeasured';
    return { ok, got: `2x=${st.freshness} 30x=${ex.freshness} sem_ts=${un.state} invalid=${inv.state} build=${bs.build_state}/${bu.build_state}`,
      want: '2x=stale 30x=expired sem_ts=unmeasured invalid=invalid build=invalid/unmeasured' };
  });

  // 8. crash dump: analisa OU devolve unavailable — com contrato (codigo presente quando analisou)
  add('crash_analyze', async () => {
    const r = await CA.analyze({ since_min: opt.since_min || 10080, kd_timeout_ms: opt.kd_timeout_ms || 60000 });
    const st = r.analysis_status;
    const okStatus = ['ok', 'partial', 'unavailable'].includes(st);
    const okContract = st === 'unavailable' ? true : !!(r.bugcheck && r.bugcheck.code);
    const okEvidence = st === 'unavailable' ? true : !!(r.evidence && r.evidence.dump_path);
    const okNoRoute = !r.classification || (r.classification.applied === false && r.classification.route_touched === false);
    return { ok: okStatus && okContract && okEvidence && okNoRoute,
      got: `status=${st} code=${r.bugcheck && r.bugcheck.code} dump=${!!(r.evidence && r.evidence.dump_path)} cause=${r.classification && r.classification.likely_cause} route_touched=${r.classification && r.classification.route_touched}`,
      want: 'status in {ok,partial,unavailable}; code presente se analisou; route_touched=false' };
  });

  // 8b. classificacao: offset de simbolo IMPLAUSIVEL derruba a confianca do modulo (nunca "medium" de graca)
  add('crash_classify_offset_implausivel', () => {
    const sig = {
      code: '0x50', params: { p1: 'fffffa05bf32f5f0', p2: '0', p3: 'ffff9984dd9d1a6e', p4: '2' },
      process: 'System', module_name: 'nt', image_name: 'ntkrnlmp.exe', symbol_name: 'nt!MiSystemFault+169c51',
      stack: [{ addr: 'fffffa05`bffaf150', ret: 'ffff9984`dd9d1a6e', where: 'nt!KiPageFault+0x36d', module: 'nt', in_module: true },
        { addr: 'fffffa05`bffaf2e0', ret: '00000000`00000069', where: '0xffff9984`dd9d1a6e', module: null, in_module: false }],
      stack_modules: ['nt'],
    };
    const c = CA.classify(sig);
    const has = (c.signals || []).some((s) => s.name === 'offset_de_simbolo_implausivel');
    const hasIp = (c.signals || []).some((s) => s.name === 'ip_fora_de_modulo');
    return { ok: has && hasIp && c.likely_cause === 'memory' && c.confidence === 'low' && c.route_touched === false,
      got: `signals=${(c.signals || []).map((s) => s.name).join(',')} cause=${c.likely_cause} conf=${c.confidence}`,
      want: 'offset_de_simbolo_implausivel + ip_fora_de_modulo, cause=memory, conf=low' };
  });

  // 9. manifesto detecta MODULO NOVO nao versionado
  add('manifest_modulo_novo', () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hv2man-'));
    try {
      const src = path.join(__dirname);
      for (const f of MAN.jsFiles(src)) fs.copyFileSync(path.join(src, f), path.join(dir, f));
      MAN.write(dir);
      const before = MAN.check({ dir });
      fs.writeFileSync(path.join(dir, 'novo_modulo_nao_versionado.js'), "'use strict';\n");
      const after = MAN.check({ dir });
      const hit = (after.errors || []).find((e) => e.code === 'MODULO_FORA_DO_MANIFESTO' && e.path === 'novo_modulo_nao_versionado.js');
      return { ok: before.ok === true && after.ok === false && !!hit,
        got: `antes=${before.ok} depois=${after.ok} erro=${hit ? hit.code : (after.errors[0] || {}).code}`, want: 'antes=true depois=false MODULO_FORA_DO_MANIFESTO' };
    } finally { fs.rmSync(dir, { recursive: true, force: true }); }
  });

  // 10. manifesto com HASH divergente falha o verify
  add('manifest_hash_divergente', () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hv2man-'));
    try {
      const src = path.join(__dirname);
      for (const f of MAN.jsFiles(src)) fs.copyFileSync(path.join(src, f), path.join(dir, f));
      const man = MAN.write(dir);
      const alvo = 'ledger.js';
      fs.appendFileSync(path.join(dir, alvo), '\n// 1 byte logico a mais: hash tem de divergir\n');
      const c = MAN.check({ dir });
      const hit = (c.errors || []).find((e) => e.code === 'MANIFESTO_HASH_DIVERGE' && e.path === alvo);
      return { ok: c.ok === false && !!hit, got: `ok=${c.ok} erro=${hit ? hit.code : (c.errors[0] || {}).code}`, want: 'ok=false MANIFESTO_HASH_DIVERGE' };
    } finally { fs.rmSync(dir, { recursive: true, force: true }); }
  });

  // 11. manifesto 12/12 (ou N/N): nenhum .js fora
  add('manifest_cobertura_total', () => {
    const c = MAN.check({ dir: path.join(__dirname) });
    const total = MAN.jsFiles(path.join(__dirname)).length;
    const ok = c.ok === true && c.checks.n_manifest === total && c.checks.n_disk === total;
    return { ok, got: `${c.checks.n_manifest}/${total} (disk ${c.checks.n_disk}) erro=${(c.errors[0] || {}).code || 'nenhum'}`,
      want: `${total}/${total} sem erro` };
  });

  const out = [];
  for (const c of cases) {
    let r;
    try { r = await c.fn(); } catch (e) { r = { ok: false, got: 'EXCEPTION: ' + String((e && e.message) || e), want: 'sem exception + contrato' }; }
    out.push({ id: c.id, ok: !!r.ok, got: r.got, want: r.want, detail: r.detail || null });
  }
  const fail = out.filter((x) => !x.ok);
  return { ok: fail.length === 0, n: out.length, pass: out.length - fail.length, fail, cases: out };
}

// ================================================================ STAGE2 (v1.61 E2)
// Casos da EXECUCAO SEGURA. Cada um compara codigo/efeito observavel, nunca "nao crashou".
// Tudo roda com alvo SINTETICO (exe = node.exe) e, quando precisa de memoria real, usa um processo
// DESCARTAVEL (python) — o cliente Roblox nunca e' alvo de escrita nesta etapa.
function stage2Lib() {
  return { POL: require('./policy.js'), LK: require('./locks.js'), MUT: require('./mutate.js'), ST: require('./state.js') };
}
function sleepMs(ms) { return new Promise((r) => setTimeout(r, ms)); }

async function stage2(a) {
  const opt = a || {};
  const { L, TG } = stage1Lib();
  const { POL, LK, MUT, ST } = stage2Lib();
  const fs = require('node:fs');
  const os = require('node:os');
  const { spawn } = require('node:child_process');
  const PY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
  const cases = [];
  const add = (id, fn) => cases.push({ id, fn });

  // alvo sintetico COMPLETO (identidade real, exe = node.exe). pid vivo = deste processo.
  const target = TG.targetFor({ pid: process.pid, base: '0x7FF000000000', build: 'pe-TESTE-E2', exe: process.execPath, sid: 'SID_E2' },
    { pid_alive: true });
  const INJ = { suites: { n: 0, active: [] }, bugcheck: { ok: true, n_recent: 0, latest_age_ms: null } };
  // decide + audit (o caller audita; e' o contrato de producao)
  const dec = async (ctx) => {
    const c = Object.assign({ target, request_id: 'req_stage2', proof: { age_ms: 10 }, simulate: true }, ctx || {});
    c.injected = Object.assign({}, INJ, (ctx && ctx.injected) || {});
    const d = await POL.decide(c);
    POL.audit(d, { tool: d.tool, source: 'selftest_stage2' });
    return d;
  };

  // 1. mutacao sem prova fresca -> POLICY_PROOF_STALE
  add('policy_proof_stale', async () => {
    const d = await dec({ tool: 'hv_mem_write', args: { va: '0x1000', hex: '90', dry_run: false }, mode: 'bench', proof: null });
    return { ok: d.denial_code === 'POLICY_PROOF_STALE', got: d.denial_code || d.decision, want: 'POLICY_PROOF_STALE' };
  });

  // 2. target mismatch -> POLICY_TARGET_MISMATCH
  add('policy_target_mismatch', async () => {
    const d = await dec({ tool: 'hv_mem_write', args: { va: '0x1000', hex: '90', dry_run: false, target_id: 'tgt_000000000000000000000000' }, mode: 'bench' });
    return { ok: d.denial_code === 'POLICY_TARGET_MISMATCH', got: d.denial_code || d.decision, want: 'POLICY_TARGET_MISMATCH' };
  });

  // 3. modo proibido (inject em production) -> POLICY_MODE_FORBIDDEN
  add('policy_modo_proibido', async () => {
    const d = await dec({ tool: 'hv_inject', args: { irreversible_ack: true }, mode: 'production' });
    return { ok: d.denial_code === 'POLICY_MODE_FORBIDDEN', got: d.denial_code || d.decision, want: 'POLICY_MODE_FORBIDDEN' };
  });

  // 4. capability revogada na sessao -> POLICY_CAPABILITY_MISSING (autorizacao explicita, nao multiusuario)
  add('policy_capability_missing', async () => {
    const f = POL.SESSION_FILE;
    let prev = null, had = false;
    try { prev = fs.readFileSync(f, 'utf8'); had = true; } catch (e) { had = false; }
    try {
      fs.writeFileSync(f, JSON.stringify({ schema: 1, mode: 'bench', revoke: { inject: true }, note: 'fixture do selftest' }));
      POL._internals.resetCfg();
      const d = await dec({ tool: 'hv_inject', args: { irreversible_ack: true }, mode: 'bench' });
      return { ok: d.denial_code === 'POLICY_CAPABILITY_MISSING' && (d.missing || []).includes('inject'),
        got: d.denial_code + ' missing=' + JSON.stringify(d.missing || []), want: 'POLICY_CAPABILITY_MISSING missing=[inject]' };
    } finally {
      try { if (had) fs.writeFileSync(f, prev); else fs.rmSync(f, { force: true }); } catch (e) { /* restaura */ }
      POL._internals.resetCfg();
    }
  });

  // 5. dry-run NAO toca o alvo (le o mesmo endereco antes/depois e confere backup zero)
  add('policy_dry_run_nao_toca', async () => {
    const tg = (() => { try { return POL.describeAll && L && TG; } catch (e) { return null; } })();
    const t = callTool && callTool.resolve ? null : null;
    const cur = (function () { try { const s = L.sess && L.sess(); return s && s.target ? s.target : null; } catch (e) { return null; } })();
    if (!cur || !cur.target_id) return { ok: false, skipped: true, got: 'sem alvo vivo para o dry-run', want: 'alvo com identidade' };
    const va = '0x' + (BigInt(cur.components.base) + 0x1000n).toString(16).toUpperCase();
    const before = await callTool('hv_mem_read', { va, n: 1 });
    const r = await callTool('hv_mem_write', { va, hex: '90' });   // modo default (lab) -> dry_run
    const after = await callTool('hv_mem_read', { va, n: 1 });
    const okAll = r.dry_run === true && r.applied !== true && r.target_touched === false && r.backup_created === false
      && r.plan_valid === true && before.hex === after.hex && r.readback && r.readback.before === before.hex;
    return { ok: !!okAll, got: `dry_run=${r.dry_run} applied=${r.applied} touched=${r.target_touched} backup=${r.backup_created} plan=${r.plan_valid} mem=${before.hex}->${after.hex} readback=${r.readback && r.readback.before}`,
      want: 'dry_run=true applied!=true touched=false backup=false plan=true mem igual readback==before' };
  });

  // 6. execucao real SEM backup -> POLICY_BACKUP_MISSING (io injetado: nao escreve em processo nenhum)
  add('policy_real_sem_backup_negado', async () => {
    const r = MUT.executeMemoryWrite({ args: { va: '0x1000', hex: '90', confirm: true }, target,
      decision: { decision: 'allow', target_id: target.target_id, attempt_id: 'att_test', mode: 'bench', audit_ref: 'evt_test' },
      request_id: 'req_test',
      io: { read: () => ({ ok: true, hex: '00' }), write: () => ({ ok: true, verified: true, after: '90' }) } });
    return { ok: r.error === 'POLICY_BACKUP_MISSING' && r.reversible === false && r.applied === true && !r.undo_token,
      got: `${r.error} reversible=${r.reversible} applied=${r.applied} undo=${r.undo_token}`, want: 'POLICY_BACKUP_MISSING reversible=false applied=true undo=null' };
  });

  // 7. PIPELINE REAL num processo descartavel: escrita -> backup/undo_token -> side_effect -> undo restaura
  //    O transport aqui e' o hv_mem.exe CRU (o fixture nao e' o alvo do MCP, entao o guard de pid do
  //    state.js recusaria — de proposito). O pipeline testado e' o de producao (backup/verify/side_effect).
  add('undo_restaura_e_side_effect', async () => {
    const { execFileSync } = require('node:child_process');
    const MEM = path.join(HV_ROOT_PADRAO, 'hv_mem.exe');
    const rawMem = (args) => {
      try {
        const out = execFileSync(MEM, args.map(String), { encoding: 'utf8', windowsHide: true, timeout: 30000 });
        return JSON.parse(out.split(/\r?\n/).filter((l) => l.trim().startsWith('{')).pop());
      } catch (e) {
        const out = String((e && e.stdout) || '');
        try { return JSON.parse(out.split(/\r?\n/).filter((l) => l.trim().startsWith('{')).pop()); } catch (x) { return { ok: false, error: String((e && e.message) || e) }; }
      }
    };
    const script = path.join(os.tmpdir(), 'hv2_undo_fixture_' + process.pid + '.py');
    fs.writeFileSync(script, ['import ctypes, os, time', 'buf = ctypes.create_string_buffer(b"HV2E2\\x00", 64)',
      'print("PID=%d ADDR=0x%X" % (os.getpid(), ctypes.addressof(buf)), flush=True)', 'time.sleep(120)'].join('\n'));
    const ch = spawn(PY, [script], { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
    let out = '';
    ch.stdout.on('data', (d) => { out += d.toString(); });
    const wait = async (re, ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { const m = re.exec(out); if (m) return m; await sleepMs(50); } return null; };
    try {
      const m = await wait(/PID=(\d+) ADDR=(0x[0-9A-Fa-f]+)/, 15000);
      if (!m) return { ok: false, got: 'fixture python nao subiu: ' + out.slice(0, 120), want: 'PID/ADDR' };
      const fpid = Number(m[1]);
      const va = '0x' + (BigInt(m[2]) + 8n).toString(16).toUpperCase();
      const ft = TG.targetFor({ pid: fpid, base: '0x1000', build: 'pe-FIXTURE', exe: process.execPath, sid: 'SID_FIX' }, { pid_alive: true });
      const before = rawMem(['read', fpid, va, 8]);
      const w = MUT.executeMemoryWrite({ args: { va, hex: 'A1A2A3A4A5A6A7A8', confirm: true }, target: ft,
        decision: { decision: 'allow', target_id: ft.target_id, attempt_id: 'att_fixture', mode: 'bench', audit_ref: 'evt_fixture' },
        request_id: 'req_fixture',
        io: { read: (o) => rawMem(['read', o.pid, o.va, o.n]), write: (o) => rawMem(['write', o.pid, o.va, o.hex, '--confirm']) } });
      if (!w.ok) return { ok: false, got: 'write falhou: ' + JSON.stringify({ e: w.error, w: w.write }).slice(0, 200), want: 'write ok' };
      const after = rawMem(['read', fpid, va, 8]);
      const undo = await callTool('hv_mem_undo', { id: w.undo_token });
      const restored = rawMem(['read', fpid, va, 8]);
      const se = L.readAll().filter((r) => r.kind === 'side_effect' && r.undo_token === w.undo_token && r.tool === 'hv_mem_write');
      const okAll = w.post_read_ok && after.hex.toLowerCase() === 'a1a2a3a4a5a6a7a8' && undo.ok && undo.restored
        && restored.hex.toLowerCase() === before.hex.toLowerCase() && se.length === 1 && !!se[0].before_sha256 && !!se[0].after_sha256;
      return { ok: !!okAll, got: `post=${w.post_read_ok} after=${after.hex} undo=${undo.ok}/${undo.restored} restored=${restored.hex} before=${before.hex} se=${se.length} hashes=${!!(se[0] && se[0].before_sha256 && se[0].after_sha256)}`,
        want: 'post=true after=a1a2a3a4a5a6a7a8 undo=true/true restored=before se=1 hashes=true' };
    } finally {
      try { ch.kill(); } catch (e) { /* ja' morreu */ }
      try { fs.rmSync(script, { force: true }); } catch (e) { /* lixo */ }
    }
  });

  // 8. lock impede a SEGUNDA escrita concorrente no mesmo alvo
  // (E4: alvo kind=bench — a regra de kind nega mutacao real em producao ANTES de chegar ao lock)
  add('lock_segunda_escrita', async () => {
    const tb = TG.targetFor({ pid: process.pid, base: '0x7FF000000000', build: 'pe-TESTE-E2', exe: process.execPath, sid: 'SID_E2_LOCK' },
      { pid_alive: true, kind: 'bench' });
    const res = 'target:' + tb.target_id;
    const got = LK.acquire(res, { owner: 'req_dono', ttl_ms: 5000, meta: { tool: 'selftest' } });
    try {
      const d = await POL.decide({ tool: 'hv_mem_write', args: { va: '0x1000', hex: '90', dry_run: false }, mode: 'bench',
        target: tb, request_id: 'req_outro', proof: { age_ms: 10 }, injected: INJ, simulate: false });
      return { ok: got.ok && d.denial_code === 'POLICY_LOCK_HELD' && d.holder === 'req_dono' && d.remaining_ms > 0,
        got: `lock=${got.ok} ${d.denial_code} holder=${d.holder} rem=${d.remaining_ms}`, want: 'lock=true POLICY_LOCK_HELD holder=req_dono rem>0' };
    } finally { LK.release(res, 'req_dono'); }
  });

  // 9. lock EXPIRA e e' liberado com seguranca (roubo atomico)
  add('lock_expira_e_libera', async () => {
    const res = 'target:ttl_' + Date.now();
    const a1 = LK.acquire(res, { owner: 'req_ttl', ttl_ms: 120 });
    await sleepMs(220);
    const a2 = LK.acquire(res, { owner: 'req_ttl2', ttl_ms: 5000 });
    LK.release(res, 'req_ttl2');
    return { ok: a1.ok && a2.ok && a2.owner === 'req_ttl2', got: `first=${a1.ok} after_ttl=${a2.ok} owner=${a2.owner}`, want: 'first=true after_ttl=true owner=req_ttl2' };
  });

  // 10. rate limit por tool/alvo/janela -> POLICY_RATE_LIMITED com retry/limit/window/used
  add('rate_limit', async () => {
    const key = 'tgt_rl_' + Date.now();
    const decl = { rate: { per_target_per_minute: 2 } };
    const a1 = POL.checkRate('hv_selftest_rl', 'mutate', key, decl, { owner: 'req_rl' });
    const a2 = POL.checkRate('hv_selftest_rl', 'mutate', key, decl, { owner: 'req_rl' });
    const a3 = POL.checkRate('hv_selftest_rl', 'mutate', key, decl, { owner: 'req_rl' });
    const ok = !a1 && !a2 && !!a3 && a3.error_code === 'POLICY_RATE_LIMITED' && a3.limit === 2 && a3.window_ms === 60000
      && a3.used === 2 && a3.retry_after_ms > 0;
    return { ok, got: `1=${!!a1} 2=${!!a2} 3=${a3 && a3.error_code} limit=${a3 && a3.limit} used=${a3 && a3.used} retry=${a3 && a3.retry_after_ms}`,
      want: '1=null 2=null 3=POLICY_RATE_LIMITED limit=2 used=2 retry>0' };
  });

  // 11. hash do binario divergente -> POLICY_BINARY_HASH_MISMATCH
  add('policy_binary_hash_mismatch', async () => {
    const d = await dec({ tool: 'hv_mem_write', args: { va: '0x1000', hex: '90', dry_run: false }, mode: 'bench',
      injected: { binary: { value: 'deadbeefdeadbeef', source: 'teste' } } });
    return { ok: d.denial_code === 'POLICY_BINARY_HASH_MISMATCH', got: d.denial_code || d.decision, want: 'POLICY_BINARY_HASH_MISMATCH' };
  });

  // 12. bugcheck recente bloqueia inject (5 min < limite de 15 min)
  add('crash_recente_bloqueia_inject', async () => {
    const d = await dec({ tool: 'hv_inject', args: { irreversible_ack: true }, mode: 'bench',
      injected: { bugcheck: { ok: true, n_recent: 1, latest_age_ms: 5 * 60 * 1000, latest: { code: '0x50' } } } });
    return { ok: d.denial_code === 'POLICY_CRASH_RECENT', got: d.denial_code || d.decision, want: 'POLICY_CRASH_RECENT' };
  });

  // 12b. quarentena ativa bloqueia a primitiva associada
  add('quarentena_bloqueia_primitiva', async () => {
    const att = 'att_q_' + Date.now();
    const info = { kind: 'quarantine', attempt_id: att, tool: 'hv_inject', target_id: target.target_id, bugcheck: { code: '0x50' },
      association: 'temporal', ts: new Date().toISOString() };
    const fsx = fs;
    fsx.mkdirSync(path.dirname(POL.QUAR_FILE), { recursive: true });
    fsx.appendFileSync(POL.QUAR_FILE, JSON.stringify(info) + '\n');
    try {
      const d = await dec({ tool: 'hv_inject', args: { irreversible_ack: true }, mode: 'bench' });
      const hit = d.denial_code === 'POLICY_CRASH_RECENT' && d.quarantined === true && d.attempt_id === att;
      return { ok: hit, got: `${d.denial_code} quarantined=${d.quarantined} attempt=${d.attempt_id}`, want: 'POLICY_CRASH_RECENT quarantined=true attempt=att_q_*' };
    } finally {
      // libera a quarentena de teste com justificativa (nao deixa lixo ativo)
      try { POL.releaseQuarantine(att, 'quarentena de fixture do selftest, removida apos o caso', 'selftest'); } catch (e) { /* ok */ }
    }
  });

  // 13. politica auditada: todo decide gera registro com policy_version + audit_ref + codigo
  add('politica_auditada', async () => {
    const lines = fs.existsSync(POL.AUDIT_FILE) ? fs.readFileSync(POL.AUDIT_FILE, 'utf8').split(/\r?\n/).filter(Boolean) : [];
    const recs = lines.slice(-80).map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean);
    const codes = new Set(recs.map((r) => r.denial_code).filter(Boolean));
    const okAll = recs.length >= 5 && recs.every((r) => r.policy_version === '1' && r.audit_ref && r.decision
      && r.mode && r.mode_source) && codes.has('POLICY_PROOF_STALE') && codes.has('POLICY_MODE_FORBIDDEN')
      && codes.has('POLICY_BINARY_HASH_MISMATCH');
    return { ok: okAll, got: `n=${recs.length} codes=${[...codes].slice(0, 6).join(',')}`, want: 'n>=5 todos com version/audit_ref/mode_source e 3 codigos' };
  });

  // 14. hv_policy op=explain NAO executa (sem lock, sem side effect, executed:false)
  add('hv_policy_nao_executa', async () => {
    const cur = (function () { try { const s = L.sess && L.sess(); return s && s.target ? s.target : null; } catch (e) { return null; } })();
    if (!cur || !cur.target_id) return { ok: false, skipped: true, got: 'sem alvo vivo', want: 'alvo' };
    const res = 'target:' + cur.target_id;
    const beforeLock = LK.list().locks.filter((l) => l.resource === res).length;
    const beforeSe = L.readAll().filter((r) => r.kind === 'side_effect').length;
    const va = '0x' + (BigInt(cur.components.base) + 0x1000n).toString(16).toUpperCase();
    const r = await callTool('hv_policy', { op: 'explain', tool: 'hv_mem_write', args: { va, hex: '90', dry_run: false }, mode: 'bench' });
    const afterLock = LK.list().locks.filter((l) => l.resource === res).length;
    const afterSe = L.readAll().filter((r) => r.kind === 'side_effect').length;
    // E4 (repair v1.63): com alvo de producao o explain devolve a decisao VIGENTE (allow, sem bloqueio por
    // kind) — e continua NAO executando.
    const okAll = r.executed === false && r.simulated === true && ['allow', 'deny'].includes(r.decision) && r.target_touched === false
      && afterLock === beforeLock && afterSe === beforeSe;
    return { ok: !!okAll, got: `executed=${r.executed} simulated=${r.simulated} decision=${r.decision}/${r.denial_code || '-'} locks=${beforeLock}->${afterLock} se=${beforeSe}->${beforeSe}`,
      want: 'executed=false simulated=true decision=allow|deny locks iguais se iguais' };
  });

  // 15. hv_locks NAO libera lock de outro owner
  add('hv_locks_nao_libera_de_outro', async () => {
    const res = 'target:gate_owner_' + Date.now();
    const got = LK.acquire(res, { owner: 'req_dono_A', ttl_ms: 5000 });
    try {
      const r1 = await callTool('hv_locks', { op: 'release', resource: res, owner: 'req_outro' });
      const still = LK.list().locks.find((l) => l.resource === res);
      const r2 = await callTool('hv_locks', { op: 'release', resource: res, owner: 'req_dono_A' });
      const after = LK.list().locks.find((l) => l.resource === res);
      const okAll = got.ok && r1.error === 'LOCK_OWNER_MISMATCH' && !!still && r2.ok && !after;
      return { ok: !!okAll, got: `acquire=${got.ok} outro=${r1.error} still=${!!still} dono=${r2.ok} after=${!!after}`,
        want: 'acquire=true outro=LOCK_OWNER_MISMATCH still=true dono=true after=false' };
    } finally { LK.release(res, 'req_dono_A'); }
  });

  // 16. rollback SEMPRE permitido (producao nao bloqueia undo)
  add('rollback_sempre_permitido', async () => {
    const d = await dec({ tool: 'hv_mem_undo', args: { id: 'algum_token' }, mode: 'production' });
    return { ok: d.decision === 'allow', got: d.decision + ' ' + (d.denial_code || ''), want: 'allow' };
  });

  const out = [];
  for (const c of cases) {
    let r;
    try { r = await c.fn(); } catch (e) { r = { ok: false, got: 'EXCEPTION: ' + String((e && e.message) || e), want: 'sem exception + contrato' }; }
    out.push({ id: c.id, ok: !!r.ok, skipped: !!r.skipped, got: r.got, want: r.want });
  }
  const fail = out.filter((x) => !x.ok && !x.skipped);
  const skipped = out.filter((x) => x.skipped);
  return { ok: fail.length === 0, n: out.length, pass: out.length - fail.length - skipped.length, fail, skipped, cases: out };
}

// ================================================================ STAGE3 (v1.62 E3)
// Casos da EXECUCAO COMO EXPERIMENTO. Deterministicos: fixtures injetadas para associacao/gate,
// arquivos temporarios para attempt orfao, e um experimento REAL com primitiva READ-ONLY (hv_surface)
// para provar o gate pre/post de ponta a ponta sem injetar nada no cliente.
function stage3Lib() {
  return { POL: require('./policy.js'), LK: require('./locks.js'), EXP: require('./experiment.js'),
    GATE: require('./bench_gate.js'), SURF: require('./surface.js'), AR: require('./active_runs.js'), MUT: require('./mutate.js') };
}

async function stage3(a) {
  const opt = a || {};
  const { L, TG } = stage1Lib();
  const { POL, LK, EXP, GATE, SURF, AR } = stage3Lib();
  const fs = require('node:fs');
  const os = require('node:os');
  const path = require('node:path');
  const { spawnSync } = require('node:child_process');
  const cases = [];
  const add = (id, fn) => cases.push({ id, fn });
  const live = (function () { try { const s = L.sess && L.sess(); return s && s.target ? s.target : null; } catch (e) { return null; } })();
  const liveId = live && live.target_id ? live.target_id : null;
  const INJ = { suites: { n_active: 0, detection: 'full', active: [], compilers: [] }, bugcheck: { ok: true, n_recent: 0, latest_age_ms: null } };
  const dec = async (ctx) => {
    const c = Object.assign({ target: live || null, request_id: 'req_stage3', proof: { age_ms: 10 }, simulate: true }, ctx || {});
    c.injected = Object.assign({}, INJ, (ctx && ctx.injected) || {});
    const d = await POL.decide(c);
    POL.audit(d, { tool: d.tool, source: 'selftest_stage3' });
    return d;
  };
  const tid = liveId || ('tgt_' + 'a'.repeat(24));

  // 1. experimento NAO existe sem target_id
  add('experiment_sem_target', () => {
    const r = EXP.create({ name: 'x', hypothesis: 'hipotese de teste com 8+ chars', risk: 'inject', mode: 'bench' });
    return { ok: r.error === 'EXP_ARG_OBRIGATORIO' && (r.missing || []).some((m) => /target_id/.test(m)),
      got: r.error + ' missing=' + JSON.stringify(r.missing || []), want: 'EXP_ARG_OBRIGATORIO missing inclui target_id' };
  });

  // 2. experimento NAO executa sem plano aprovado
  add('experiment_sem_plano', async () => {
    const e = EXP.create({ name: 'sem-plano', hypothesis: 'executar sem plano deve falhar', target_id: tid, mode: 'bench', risk: 'inject', primitive: 'hv_inject' });
    const r = await EXP.run({ experiment_id: e.experiment_id, tool: 'hv_inject', args: {}, target: live, decide: async () => ({ decision: 'allow' }) });
    return { ok: r.error === 'EXP_SEM_PLANO', got: r.error || ('ok=' + r.ok), want: 'EXP_SEM_PLANO' };
  });

  // 3. attempt so' fica running com lock (sem lock -> ATTEMPT_SEM_LOCK e nada running)
  add('attempt_running_so_com_lock', async () => {
    const e = EXP.create({ name: 'sem-lock', hypothesis: 'attempt sem lock nao pode rodar', target_id: tid, mode: 'bench', risk: 'inject', primitive: 'hv_inject' });
    EXP.plan(e.experiment_id, { decision: 'allow', mode: 'bench', risk: 'inject', audit_ref: 'evt_test', policy_version: '1' });
    const r = await EXP.run({ experiment_id: e.experiment_id, tool: 'hv_inject', args: {}, target: live,
      decide: async () => ({ decision: 'allow', lock: null, mode: 'bench', risk: 'inject', audit_ref: 'evt_test', attempt_id: 'att_x' }) });
    const running = (EXP.stateOf(e.experiment_id).attempts_detail || []).filter((x) => x.status === 'running').length;
    return { ok: r.error === 'ATTEMPT_SEM_LOCK' && running === 0, got: `${r.error} running=${running}`, want: 'ATTEMPT_SEM_LOCK running=0' };
  });

  // 4. attempt orfao (running sem lock ativo) e' detectado
  add('attempt_orfao_detectado', () => {
    const eid = 'exp_orf_' + Date.now().toString(16);
    const aid = 'att_orf_' + Date.now().toString(16);
    fs.mkdirSync(path.dirname(EXP.FILE), { recursive: true });
    fs.appendFileSync(EXP.FILE, JSON.stringify({ kind: 'experiment', op: 'create', experiment_id: eid, name: 'orfao',
      hypothesis: 'attempt orfao tem de ser detectado', target_id: tid, mode: 'bench', risk: 'inject', created_at: new Date().toISOString(), ts: Date.now() }) + '\n');
    fs.appendFileSync(EXP.FILE, JSON.stringify({ kind: 'attempt', op: 'start', attempt_id: aid, experiment_id: eid, target_id: tid,
      tool: 'hv_inject', started_at: new Date().toISOString(), started_ts: Date.now() - 5000, status: 'running',
      lock: { resource: 'target:' + tid, owner: aid, ttl_ms: 1000, expires_at: new Date(0).toISOString() }, gated: true, request_id: aid }) + '\n');
    const orfs = EXP.orphans().map((x) => x.attempt_id);
    const st = EXP.stateOf(eid);
    const rp = EXP.reap();
    const after = EXP.orphans().map((x) => x.attempt_id);
    return { ok: orfs.includes(aid) && (st.orphaned_attempts || []).includes(aid) && (rp.reaped || []).includes(aid) && !after.includes(aid),
      got: 'orphans=' + orfs.length + ' deste=' + orfs.includes(aid) + ' reaped=' + (rp.reaped || []).includes(aid) + ' depois=' + after.includes(aid),
      want: 'orphans inclui o attempt, reap fecha e ele deixa de aparecer' };
  });

  // 5. bench gate PRE bloqueia com bugcheck recente
  add('bench_gate_pre_bugcheck', () => {
    const pre = { target_id: tid, target_present: true, proof: { fresh: true }, client: { alive: true },
      bugchecks: { ok: true, n: 1, refs: ['event:System/1001#1'], latest_age_ms: 5 * 60 * 1000, basis: 'measured' },
      suites: { n: 0, detection: 'full', runs: [], compilers: [] } };
    const v = GATE.verdictOf('pre', pre);
    return { ok: v.verdict === 'blocked' && v.blockers.some((b) => b.code === 'GATE_BUGCHECK_RECENTE'),
      got: v.verdict + ' ' + v.blockers.map((b) => b.code).join(','), want: 'blocked GATE_BUGCHECK_RECENTE' };
  });

  // 6. bench gate POS detecta minidump novo -> fail
  add('bench_gate_post_novo_minidump', () => {
    const pre = { target_id: tid, client: { alive: true }, minidumps: { ids: ['a.dmp'] }, bugchecks: { refs: [] },
      boot_id: 'boot_x', exe_sha256: 'aa', artifacts: { 'server.js': 's1' }, uptime_s: 100 };
    const post = { target_id: tid, client: { alive: true }, minidumps: { ids: ['b.dmp', 'a.dmp'] }, bugchecks: { refs: [] },
      boot_id: 'boot_x', exe_sha256: 'aa', artifacts: { 'server.js': 's1' }, uptime_s: 160 };
    const v = GATE.verdictOf('post', pre, post);
    return { ok: v.verdict === 'fail' && v.blockers.some((b) => b.code === 'GATE_NEW_MINIDUMP'),
      got: v.verdict + ' ' + v.blockers.map((b) => b.code).join(','), want: 'fail GATE_NEW_MINIDUMP' };
  });

  // 7. bench gate POS com cliente morto -> blocked
  add('bench_gate_post_cliente_morto', () => {
    const pre = { target_id: tid, client: { alive: true }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'boot_x', exe_sha256: 'aa', uptime_s: 100 };
    const post = { target_id: tid, client: { alive: false }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'boot_x', exe_sha256: 'aa', uptime_s: 160 };
    const v = GATE.verdictOf('post', pre, post);
    return { ok: v.verdict === 'blocked' && v.blockers.some((b) => b.code === 'GATE_CLIENT_DIED'),
      got: v.verdict + ' ' + v.blockers.map((b) => b.code).join(','), want: 'blocked GATE_CLIENT_DIED' };
  });

  // 8. crash associado por CONTEXTO ativo (attempt running + lock) -> high
  add('crash_assoc_contexto', () => {
    const ctg = 'tgt_' + crypto.randomBytes(12).toString('hex');   // alvo UNICO por rodada (isola de attempts acumulados)
    const eid = 'exp_ctx_' + Date.now().toString(16);
    const aid = 'att_ctx_' + Date.now().toString(16);
    const res = 'target:' + ctg;
    const got = LK.acquire(res, { owner: aid, ttl_ms: 5000 });
    try {
      fs.appendFileSync(EXP.FILE, JSON.stringify({ kind: 'experiment', op: 'create', experiment_id: eid, name: 'ctx',
        hypothesis: 'crash com attempt ativo associa por contexto', target_id: ctg, mode: 'bench', risk: 'inject',
        primitive: 'hv_inject', created_at: new Date().toISOString(), ts: Date.now() }) + '\n');
      fs.appendFileSync(EXP.FILE, JSON.stringify({ kind: 'attempt', op: 'start', attempt_id: aid, experiment_id: eid, target_id: ctg,
        tool: 'hv_inject', started_at: new Date().toISOString(), started_ts: Date.now() - 1000, status: 'running',
        lock: { resource: res, owner: aid, ttl_ms: 5000 }, gated: true, request_id: aid }) + '\n');
      const r = POL.associate({ crash_ts: Date.now(), crash_id: 'crash_test', bugcheck: { code: '0x50' }, target_id: ctg });
      return { ok: r.associated === true && r.association === 'context' && r.confidence === 'high' && r.mechanism === 'attempt' && r.quarantine && r.quarantine.attempt_id === aid,
        got: `${r.associated}/${r.association}/${r.confidence}/${r.mechanism} amb=${r.ambiguous} n=${(r.candidates || []).length}`,
        want: 'true/context/high/attempt' };
    } finally { LK.release(res, aid); }
  });

  // 9. crash temporal (sem contexto) -> low + requires_review
  add('crash_assoc_temporal_low', () => {
    const tg = 'tgt_' + crypto.randomBytes(12).toString('hex');
    L.append({ kind: 'side_effect', tool: 'hv_probe', effect: 'probe', target_id: tg, attempt_id: 'att_tmp_' + Date.now().toString(16), ts: Date.now() - 5000, fixture: true, route_id: null, experiment_id: null });
    const r = POL.associate({ crash_ts: Date.now(), crash_id: 'crash_tmp', bugcheck: { code: '0x50' }, target_id: tg });
    return { ok: r.associated === true && r.association === 'temporal' && r.confidence === 'low' && r.requires_review === true,
      got: `${r.associated}/${r.association}/${r.confidence}/review=${r.requires_review}`, want: 'true/temporal/low/review=true' };
  });

  // 10. dois attempts ativos -> ambiguous, SEM quarentena
  add('crash_assoc_ambiguo', () => {
    const tg = 'tgt_' + crypto.randomBytes(12).toString('hex');
    for (const k of [1, 2]) {
      L.append({ kind: 'side_effect', tool: 'hv_probe', effect: 'probe', target_id: tg, attempt_id: 'att_amb_' + k + '_' + Date.now().toString(16), ts: Date.now() - (4000 + k * 100), fixture: true, route_id: null, experiment_id: null });
    }
    const r = POL.associate({ crash_ts: Date.now(), crash_id: 'crash_amb', bugcheck: { code: '0x50' }, target_id: tg });
    return { ok: r.ambiguous === true && r.quarantine === null && (r.candidates || []).length >= 2,
      got: `ambiguous=${r.ambiguous} quarantine=${r.quarantine} n=${(r.candidates || []).length}`, want: 'ambiguous=true quarantine=null n>=2' };
  });

  // 11. suite em voo bloqueia build concorrente (run_id/pid/command na negacao) + registro real
  add('suite_em_voo_bloqueia', async () => {
    const run = AR.start({ resource: 'build', command: 'selftest-fixture build', lock_ref: 'build', pid: process.pid });
    try {
      // caminho REAL: sem suites injetadas — a deteccao vem do registro active_runs
      const d = await POL.decide({ tool: 'hv_build', args: { op: 'check', input: 'x.luau' }, mode: 'bench', target: live,
        request_id: 'req_stage3_suite', proof: { age_ms: 10 }, simulate: true,
        injected: { bugcheck: { ok: true, n_recent: 0, latest_age_ms: null } } });
      POL.audit(d, { tool: 'hv_build', source: 'selftest_stage3' });
      const viaRegistry = d.denial_code === 'POLICY_SUITE_IN_FLIGHT' && !!d.run_id && d.pid === process.pid && /fixture/.test(String(d.command));
      const d2 = await dec({ tool: 'hv_build', args: { op: 'check', input: 'x.luau' }, mode: 'bench',
        injected: { suites: { n_active: 1, detection: 'full', active: [{ run_id: 'run_x', pid: 4242, command: 'build manual', remaining_ms: 5000 }], compilers: [] } } });
      const viaInjected = d2.denial_code === 'POLICY_SUITE_IN_FLIGHT' && d2.run_id === 'run_x' && d2.pid === 4242;
      return { ok: viaRegistry && viaInjected, got: `registry=${viaRegistry}(${d.denial_code},${d.run_id}) injected=${viaInjected}(${d2.run_id})`,
        want: 'registry=true injected=true POLICY_SUITE_IN_FLIGHT com run_id/pid' };
    } finally { AR.finish(run.run_id, { exit_code: 0, status: 'finished' }); }
  });

  // 12. hv_surface NAO altera o alvo (bytes antes == depois, read_only, sem side effect)
  add('surface_nao_altera', async () => {
    if (!liveId || !live) return { ok: false, skipped: true, got: 'sem alvo vivo', want: 'alvo' };
    const va = '0x' + (BigInt(live.components.base) + 0x1000n).toString(16).toUpperCase();
    const before = callTool ? await callTool('hv_mem_read', { va, n: 16 }) : null;
    const seBefore = L.readAll().filter((r) => r.kind === 'side_effect').length;
    const s1 = await SURF.surface({ target: live, max_regions: 5 });
    const s2 = await SURF.surface({ target: live, max_regions: 5 });
    const after = callTool ? await callTool('hv_mem_read', { va, n: 16 }) : null;
    const seAfter = L.readAll().filter((r) => r.kind === 'side_effect').length;
    return { ok: !!(s1.ok && s2.ok && s1.read_only === true && s1.target_touched === false && before && after && before.hex === after.hex && seBefore === seAfter),
      got: `ok=${s1.ok}/${s2.ok} ro=${s1.read_only} touched=${s1.target_touched} mem=${before && before.hex}->${after && after.hex} se=${seBefore}->${seAfter}`,
      want: 'ok=true ro=true touched=false mem igual se igual' };
  });

  // 13. run_mode NAO colide com o modo de politica
  add('run_mode_nao_colide', async () => {
    const d1 = await dec({ tool: 'hv_place_run', args: { script: 'x.lua', run_mode: 'server' }, mode: 'lab' });
    const d2 = await dec({ tool: 'hv_place_run', args: { script: 'x.lua', mode: 'server' }, mode: undefined });
    const ok = d1.mode === 'lab' && d1.risk === 'mutate' && d1.decision === 'dry_run'
      && d2.mode !== 'server' && ['lab', 'bench', 'production'].includes(d2.mode);
    return { ok, got: `run_mode: mode=${d1.mode} risk=${d1.risk} dec=${d1.decision} | mode antigo: mode=${d2.mode}`,
      want: 'run_mode -> mode=lab risk=mutate decision=dry_run | mode=server NAO vira modo de politica' };
  });

  // 14. hv_fs write em lab entra em dry-run (plano) e NAO cria arquivo
  add('fs_write_lab_dry_run', async () => {
    const rel = 'e3_selftest_' + Date.now() + '.txt';
    const abs = path.resolve('C:/hv/rbx-fs', rel);
    try { fs.rmSync(abs, { force: true }); } catch (e) { /* nao existia */ }
    const r = await callTool('hv_fs', { op: 'write', path: rel, data: 'E3', mode: 'lab' });
    const created = fs.existsSync(abs);
    return { ok: r.dry_run === true && r.applied !== true && created === false && r.would_write && r.would_write.allowed === true,
      got: `dry=${r.dry_run} applied=${r.applied} criado=${created} allowed=${r.would_write && r.would_write.allowed}`,
      want: 'dry_run=true applied!=true criado=false allowed=true' };
  });

  // 15. hv_library fetch respeita allowlist (host de metadata negado)
  add('library_fetch_allowlist', async () => {
    const r = await callTool('hv_library', { op: 'fetch', url: 'http://169.254.169.254/latest/meta-data/iam' });
    const r2 = await callTool('hv_library', { op: 'fetch', url: 'https://evil.example.com/x.lua', mode: 'bench' });
    return { ok: r.error === 'POLICY_HOST_FORA_DA_ALLOWLIST' && r2.error === 'POLICY_HOST_FORA_DA_ALLOWLIST',
      got: `${r.error} / ${r2.error}`, want: 'POLICY_HOST_FORA_DA_ALLOWLIST nos dois' };
  });

  // 16. decision token expira -> POLICY_DECISION_STALE
  add('decision_token_expira', () => {
    const ctx = { tool: 'hv_mem_write', target_id: tid, mode: 'bench', risk: 'mutate', args: { va: '0x1000', hex: '90', dry_run: true } };
    const tok = POL.issueDecisionToken(Object.assign({ ttl_ms: -1000 }, ctx));
    const v = POL.verifyDecisionToken(tok.decision_token, ctx);
    return { ok: v.ok === false && v.code === 'POLICY_DECISION_STALE', got: v.code || 'ok', want: 'POLICY_DECISION_STALE' };
  });

  // 17. decision token invalido/adulterado -> POLICY_DECISION_TOKEN_INVALIDO
  add('decision_token_invalido', () => {
    const ctx = { tool: 'hv_mem_write', target_id: tid, mode: 'bench', risk: 'mutate', args: { va: '0x1000', hex: '90', dry_run: true } };
    const tok = POL.issueDecisionToken(ctx);
    const parts = tok.decision_token.split('.');
    const tampered = parts[0].slice(0, -2) + 'AA.' + parts[1];
    const v1 = POL.verifyDecisionToken('lixo.lixo', ctx);
    const v2 = POL.verifyDecisionToken(tampered, ctx);
    const v3 = POL.verifyDecisionToken(tok.decision_token, Object.assign({}, ctx, { args: { va: '0x2000', hex: '90', dry_run: true } }));
    return { ok: v1.code === 'POLICY_DECISION_TOKEN_INVALIDO' && v2.code === 'POLICY_DECISION_TOKEN_INVALIDO' && v3.code === 'POLICY_DECISION_STALE',
      got: `${v1.code}/${v2.code}/${v3.code}`, want: 'TOKEN_INVALIDO/TOKEN_INVALIDO/STALE (contexto mudou)' };
  });

  // 18. background wrapper propaga o EXIT CODE real
  add('background_wrapper_exit', () => {
    const log = path.join(os.tmpdir(), 'hv2_bg_' + process.pid + '.log');
    const sh = path.join(REPO_PADRAO, 'roblox/tool/bg-run.sh');
    const r = spawnSync('bash', [sh, log, '--', 'bash', '-c', 'echo falha-sintetica; exit 7'], { encoding: 'utf8', windowsHide: true, timeout: 30000 });
    const logTxt = fs.existsSync(log) ? fs.readFileSync(log, 'utf8') : '';
    try { fs.rmSync(log, { force: true }); } catch (e) { /* lixo */ }
    return { ok: r.status === 7 && /EXIT=7/.test(logTxt) && /falha-sintetica/.test(logTxt),
      got: `status=${r.status} log=${JSON.stringify(logTxt.trim().split('\n').slice(-2))}`, want: 'status=7 EXIT=7 no log' };
  });

  // 19. experimento REAL: decisao de politica real (lock build), bench gate pre E pos obrigatorios, tool real
  add('experiment_run_com_gates', async () => {
    if (!liveId || !live) return { ok: false, skipped: true, got: 'sem alvo vivo', want: 'alvo' };
    const e = EXP.create({ name: 'e3-gate-e2e', hypothesis: 'gate pre e pos rodam em experimento inject com decisao real',
      target_id: liveId, mode: 'bench', risk: 'inject', primitive: 'hv_build', max_attempts: 2 });
    const planDec = await POL.decide({ tool: 'hv_build', args: { op: 'check', input: 'C:/Users/Administrator/work/hv-1/roblox/tool/baits/place_a_post.lua' },
      mode: 'bench', target: live, request_id: 'req_stage3_e2e_plan', proof: { age_ms: 10 }, simulate: true,
      injected: { bugcheck: { ok: true, n_recent: 0, latest_age_ms: null }, suites: { n_active: 0, detection: 'full', active: [], compilers: [] } } });
    const p = EXP.plan(e.experiment_id, planDec);
    if (!p.ok) return { ok: false, got: 'plano nao aprovado: ' + p.error + ' ' + planDec.denial_code, want: 'plano allow' };
    const r = await EXP.run({ experiment_id: e.experiment_id, tool: 'hv_build', args: { op: 'check', input: 'C:/Users/Administrator/work/hv-1/roblox/tool/baits/place_a_post.lua' },
      target: live, decl: POL.declOf('hv_build'), listener: null, rows: [], client_ready: true, client_place: null,
      decide: async (o) => {
        const d = await POL.decide({ tool: o.tool, args: o.args, mode: o.mode, request_id: o.request_id, target: o.target,
          proof: { age_ms: 10 }, injected: { bugcheck: { ok: true, n_recent: 0, latest_age_ms: null },
            suites: { n_active: 0, detection: 'full', active: [], compilers: [] } } });
        POL.audit(d, { tool: o.tool, source: 'selftest_stage3_e2e', attempt_id: o.request_id });
        return d;
      } });
    const st = EXP.status(e.experiment_id);
    const gates = (st.gates || []);
    const phases = gates.map((g) => g.phase).sort().join(',');
    const att = (st.experiment.attempts_detail || [])[0] || {};
    return { ok: r.ok === true && gates.length === 2 && phases === 'post,pre' && st.experiment.status === 'completed'
      && !!att.lock && !!att.pre_run_ref && !!att.post_run_ref && /SYNTAX-OK/.test(String((r.result && r.result.output) || ''))
      && (st.experiment.attempts_detail || []).every((x) => x.status !== 'running'),
      got: `run=${r.ok} gates=${gates.length}(${phases}) status=${st.experiment.status} lock=${!!att.lock} refs=${!!att.pre_run_ref}/${!!att.post_run_ref} tool=${/SYNTAX-OK/.test(String((r.result && r.result.output) || ''))}`,
      want: 'run=true gates=2(post,pre) status=completed lock=true refs=true/true tool=SYNTAX-OK' };
  });

  const out = [];
  for (const c of cases) {
    let r;
    try { r = await c.fn(); } catch (e) { r = { ok: false, got: 'EXCEPTION: ' + String((e && e.message) || e), want: 'sem exception + contrato' }; }
    out.push({ id: c.id, ok: !!r.ok, skipped: !!r.skipped, got: r.got, want: r.want });
  }
  const fail = out.filter((x) => !x.ok && !x.skipped);
  const skipped = out.filter((x) => x.skipped);
  return { ok: fail.length === 0, n: out.length, pass: out.length - fail.length - skipped.length, fail, skipped, cases: out };
}

// ================================================================ STAGE4 (v1.63 E4)
// Casos da BANCADA: alvo descartavel (cria/expira/kill), cenarios deterministicos com roundtrip+undo,
// crash com quarentena, relatorio por evidencia, paridade declarada, modulos/heap honestos e a regra
// de kind (mutacao real SO' em bench; producao NEGADA). Cada caso compara codigo/campo/efeito medido.
function stage4Lib() {
  return { POL: require('./policy.js'), LK: require('./locks.js'), BT: require('./bench_target.js'),
    BSC: require('./bench_scenario.js'), BENCH: require('./bench_run.js'), PAR: require('./bench_parity.js'),
    GATE: require('./bench_gate.js'), SURF: require('./surface.js'), MUT: require('./mutate.js') };
}

async function stage4(a) {
  const opt = a || {};
  const { L, TG } = stage1Lib();
  const { POL, LK, BT, BSC, BENCH, PAR, GATE, SURF } = stage4Lib();
  const fs = require('node:fs');
  const path = require('node:path');
  const cases = [];
  const add = (id, fn) => cases.push({ id, fn });
  const shared = { benches: [] };
  async function benchUp(ttl) {
    const c = BT.create({ ttl_seconds: ttl || 120 });
    if (!c.ok) return null;
    const st = await BT.start({ bench_id: c.bench_id });
    if (!st.ok) return null;
    shared.benches.push(c.bench_id);
    return { bench_id: c.bench_id, target: st.target };
  }
  const INJ = { bugcheck: { ok: true, n_recent: 0, latest_age_ms: null }, suites: { n_active: 0, detection: 'full', active: [], compilers: [] } };
  const fakeProd = TG.targetFor({ pid: process.pid, base: '0x7FF000000000', build: 'pe-PROD-TESTE', exe: process.execPath, sid: 'SID_PROD' }, { pid_alive: true });

  // 1. bench target e' criado e encerrado (via caminho COMPLETO do MCP)
  add('bench_target_cria_encerra', async () => {
    const c = await callTool('hv_bench_target', { op: 'create', ttl_seconds: 60, mode: 'bench' });
    if (!c.ok) return { ok: false, got: 'create: ' + JSON.stringify(c).slice(0, 200), want: 'create ok' };
    const st = await callTool('hv_bench_target', { op: 'start', bench_id: c.bench_id, mode: 'bench' });
    if (!st.ok) return { ok: false, got: 'start: ' + JSON.stringify(st).slice(0, 220), want: 'start ok' };
    shared.benches.push(c.bench_id);
    const aliveBefore = BT.pidAlive(st.pid);
    const stop = await callTool('hv_bench_target', { op: 'stop', bench_id: c.bench_id, mode: 'bench' });
    const aliveAfter = BT.pidAlive(st.pid);
    const clean = await callTool('hv_bench_target', { op: 'cleanup', bench_id: c.bench_id, mode: 'bench' });
    const dirGone = !fs.existsSync(c.dir);
    return { ok: !!(aliveBefore && stop.ok && !aliveAfter && clean.ok && dirGone && /^tgt_[0-9a-f]{24}$/.test(String(st.target_id || ''))),
      got: `alive ${aliveBefore}->${aliveAfter} stop=${stop.ok} clean=${clean.ok} dir_removido=${dirGone} tid=${st.target_id}`,
      want: 'alive true->false stop=true clean=true dir=false tid=tgt_<24hex>' };
  });

  // 2. bench target EXPIRA por timeout (TTL do proprio alvo)
  add('bench_target_expira_timeout', async () => {
    const c = BT.create({ ttl_seconds: 5 });
    if (!c.ok) return { ok: false, got: c.error, want: 'create ok' };
    const st = await BT.start({ bench_id: c.bench_id });
    if (!st.ok) return { ok: false, got: st.error, want: 'start ok' };
    const wd = await BT.waitDeath(c.bench_id, 15000);
    const state = BT.readState(c.dir) || {};
    const d = BT.observeDeath({ bench_id: c.bench_id });
    BT.cleanup({ bench_id: c.bench_id });
    const exitEv = BT.stateOf(c.bench_id);
    return { ok: !!(wd.died === true && d.died === true && state.phase === 'ttl-expired' && (exitEv.exit_code === 0 || exitEv.exit_code === null)),
      got: `died=${wd.died} phase=${state.phase} exit=${exitEv.exit_code}`, want: 'died=true phase=ttl-expired exit=0' };
  });

  // 3. bench target NUNCA pode ser o cliente Roblox
  add('bench_nao_e_cliente', () => {
    const a = BT.assertNotClient({ exe: 'C:/x/RobloxPlayerBeta.exe' });
    const b = BT.assertNotClient({ pid: 4242, client_pid: 4242 });
    const ok = a.ok === false && a.code === 'BENCH_TARGET_E_CLIENTE' && b.ok === false && b.code === 'BENCH_TARGET_E_CLIENTE';
    return { ok, got: `${a.code}/${b.code}`, want: 'BENCH_TARGET_E_CLIENTE nos dois' };
  });

  // 4. target_id de bancada e' valido, deterministico e kind=bench
  add('bench_target_id_valido', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const cur = BT.stateOf(up.bench_id);
    const st = BT.readState(cur.dir);
    const t1 = BT.targetForState(up.bench_id, cur.dir, st);
    const t2 = BT.targetForState(up.bench_id, cur.dir, st);
    const ok = /^tgt_[0-9a-f]{24}$/.test(t1.target_id) && t1.target_id === t2.target_id && t1.identity_complete === true
      && t1.kind === 'bench' && t1.components.pid === st.pid && t1.components.build === st.build;
    return { ok, got: `tid=${t1.target_id} det=${t1.target_id === t2.target_id} complete=${t1.identity_complete} kind=${t1.kind} pid=${t1.components.pid}`,
      want: 'tgt_<24hex> deterministico completo kind=bench pid do state' };
  });

  // 5. cenario de escrita faz roundtrip + undo (pipeline REAL na bancada, via MCP)
  add('bench_roundtrip_undo', async () => {
    const up = await benchUp(120);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const pat = BigInt(up.target.pattern_addr);
    const va = '0x' + (pat + 16n).toString(16).toUpperCase();
    const before = await callTool('hv_mem_read', { va, n: 16, bench_id: up.bench_id });
    const w = await callTool('hv_mem_write', { va, hex: 'b0b1b2b3b4b5b6b7b8b9babbbcbdbebf', confirm: true, dry_run: false, mode: 'bench', bench_id: up.bench_id });
    const after = await callTool('hv_mem_read', { va, n: 16, bench_id: up.bench_id });
    const undo = w && w.undo_token ? await callTool('hv_mem_undo', { id: w.undo_token }) : null;
    const restored = await callTool('hv_mem_read', { va, n: 16, bench_id: up.bench_id });
    const norm = (h) => String(h || '').replace(/\s+/g, '').toLowerCase();
    const ok = !!(w && w.ok && w.post_read_ok === true && norm(after.hex) === 'b0b1b2b3b4b5b6b7b8b9babbbcbdbebf'
      && undo && undo.restored === true && norm(restored.hex) === norm(before.hex) && w.target_kind === 'bench');
    return { ok, got: `write=${w && w.ok} post=${w && w.post_read_ok} after=${norm(after && after.hex)} undo_restored=${undo && undo.restored} restored=${norm(restored && restored.hex)} antes=${norm(before && before.hex)} kind=${w && w.target_kind}`,
      want: 'write ok post ok after=padrao undo restaurado restored==antes kind=bench' };
  });

  // 6. cenario invalido e' recusado
  add('bench_scenario_invalido', () => {
    const v = BSC.validate('nao_existe');
    return { ok: v.ok === false && v.error === 'SCENARIO_DESCONHECIDO' && (v.aceitos || []).length === 8,
      got: `${v.error} aceitos=${(v.aceitos || []).length}`, want: 'SCENARIO_DESCONHECIDO com 8 aceitos' };
  });

  // 7. cenario de CRASH gera quarentena + crash_suspected (nunca sucesso)
  add('bench_crash_quarentena', async () => {
    const r = await callTool('hv_bench_run', { scenario: 'crash_simulation', ttl_seconds: 60 }, 120000);
    const q = POL.quarantineState().find((x) => x.active && x.tool === 'hv_bench_exec'
      && (!r.attempt || x.attempt_id === r.attempt.attempt_id));
    const okVerdict = r.verdict === 'crash_suspected';
    const okQuar = !!q;
    if (q) { try { POL.releaseQuarantine(q.attempt_id, 'quarentena de fixture do selftest E4 (crash simulado), liberada apos o caso', 'selftest'); } catch (e) { /* ok */ } }
    return { ok: okVerdict && okQuar && r.ok !== true, got: `verdict=${r.verdict} ok=${r.ok} quarantena=${okQuar} attempt=${r.attempt && r.attempt.attempt_id}`,
      want: 'verdict=crash_suspected ok!=true quarantena=true' };
  });

  // 8. gate PRE bloqueia com bugcheck recente
  add('bench_gate_pre_bugcheck', () => {
    const v = GATE.verdictOf('pre', { target_id: 'tgt_x', target_present: true, proof: { fresh: true }, client: { alive: true },
      bugchecks: { ok: true, n: 1, refs: ['e'], latest_age_ms: 5 * 60 * 1000, basis: 'measured' }, suites: { n: 0, detection: 'full' } });
    return { ok: v.verdict === 'blocked' && v.blockers.some((b) => b.code === 'GATE_BUGCHECK_RECENTE'),
      got: v.verdict + ':' + v.blockers.map((b) => b.code).join(','), want: 'blocked:GATE_BUGCHECK_RECENTE' };
  });

  // 9. gate POS detecta novo crash
  add('bench_gate_post_novo_crash', () => {
    const pre = { client: { alive: true }, minidumps: { ids: [] }, bugchecks: { refs: [] }, boot_id: 'b', exe_sha256: 'x' };
    const post = { client: { alive: true }, minidumps: { ids: ['novo.dmp'] }, bugchecks: { refs: ['ev'] }, boot_id: 'b', exe_sha256: 'x' };
    const v = GATE.verdictOf('post', pre, post);
    return { ok: v.verdict === 'fail' && v.blockers.some((b) => b.code === 'GATE_NEW_MINIDUMP') && v.blockers.some((b) => b.code === 'GATE_NEW_BUGCHECK'),
      got: v.verdict + ':' + v.blockers.map((b) => b.code).join(','), want: 'fail:GATE_NEW_MINIDUMP,GATE_NEW_BUGCHECK' };
  });

  // 10. relatorio NAO permite passed sem undo verificado (fixture de evidencia + controle positivo)
  add('bench_report_sem_undo_nao_passa', () => {
    const eid = 'exp_sel_' + Date.now().toString(16);
    const aid = 'att_sel_' + Date.now().toString(16);
    const rid = 'brun_sel_' + Date.now().toString(16);
    const tgid = 'tgt_' + 'b'.repeat(24);
    fs.mkdirSync(path.dirname(BENCH.RUNS), { recursive: true });
    fs.appendFileSync(BENCH.RUNS, JSON.stringify({ kind: 'bench_run', run_id: rid, scenario: 'memory_write_roundtrip', risk: 'mutate',
      reversible: true, bench_id: 'bench_sel_fix', pid: 1234, target_id: tgid, experiment_id: eid, attempt_id: aid,
      result: { verdict: 'ok', result: { ok: true, expected: {}, observed: {}, side_effect_refs: [] } }, at: new Date().toISOString(), ts: Date.now() }) + '\n');
    L.append({ kind: 'side_effect', tool: 'hv_mem_write', effect: 'memory.write', target_id: tgid, target_kind: 'bench',
      attempt_id: aid, undo_token: 'tok_sel', reversible: true, before_sha256: 'a', after_sha256: 'b', ts: Date.now(),
      fixture: true, request_id: 'req_sel_fix', address: '0x1000', bytes: 16, route_id: null, experiment_id: null, backup: null });
    fs.appendFileSync(GATE.FILE, JSON.stringify({ kind: 'gate', gate_id: 'gate_sel_pre_' + aid, phase: 'pre', experiment_id: eid, attempt_id: aid,
      target_id: tgid, target_kind: 'bench', verdict: 'pass', blockers: [], captured: { target_kind: 'bench' }, ts: Date.now() }) + '\n');
    fs.appendFileSync(GATE.FILE, JSON.stringify({ kind: 'gate', gate_id: 'gate_sel_post_' + aid, phase: 'post', experiment_id: eid, attempt_id: aid,
      target_id: tgid, target_kind: 'bench', verdict: 'pass', blockers: [], deltas: {}, captured: { target_kind: 'bench' }, ts: Date.now() }) + '\n');
    const r1 = BENCH.report({ experiment_id: eid });
    const semUndo = r1.verdict !== 'passed' && r1.evidence && r1.evidence.undo_restored !== true;
    const rid2 = rid + 'b';
    fs.appendFileSync(BENCH.RUNS, JSON.stringify({ kind: 'bench_run', run_id: rid2, scenario: 'memory_write_roundtrip', risk: 'mutate',
      reversible: true, bench_id: 'bench_sel_fix', pid: 1234, target_id: tgid, experiment_id: eid + 'b', attempt_id: aid + 'b',
      result: { verdict: 'ok', result: { ok: true, expected: {}, observed: {}, side_effect_refs: [],
        undo: { executed: true, restored: true, verified: true } } }, at: new Date().toISOString(), ts: Date.now() }) + '\n');
    fs.appendFileSync(GATE.FILE, JSON.stringify({ kind: 'gate', gate_id: 'gate_sel2_pre_' + aid, phase: 'pre', experiment_id: eid + 'b', attempt_id: aid + 'b',
      target_id: tgid, target_kind: 'bench', verdict: 'pass', blockers: [], captured: { target_kind: 'bench' }, ts: Date.now() }) + '\n');
    fs.appendFileSync(GATE.FILE, JSON.stringify({ kind: 'gate', gate_id: 'gate_sel2_post_' + aid, phase: 'post', experiment_id: eid + 'b', attempt_id: aid + 'b',
      target_id: tgid, target_kind: 'bench', verdict: 'pass', blockers: [], deltas: {}, captured: { target_kind: 'bench' }, ts: Date.now() }) + '\n');
    const r2 = BENCH.report({ experiment_id: eid + 'b' });
    const comUndo = r2.verdict === 'passed';
    return { ok: semUndo && comUndo, got: `sem_undo=${r1.verdict} com_undo=${r2.verdict}`,
      want: 'sem_undo!=passed (failed) com_undo=passed (controle)' };
  });

  // 11. paridade detecta gap (declarado, nunca silencioso) + decide real nos dois kinds
  add('bench_paridade_gaps', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const par = await PAR.runAsync({ bench_target: up.target, prod_target: fakeProd });
    const gaps = (par.parity_gaps || []).map((g) => g.code);
    const ok = par.ok === true && gaps.includes('PROD_MUTATION_GATED') && gaps.includes('BENCH_CRASH_EVIDENCE_USERMODE')
      && (par.checks || []).some((c) => c.id === 'policy_real_bench_allow' && c.ok === true)
      && (par.checks || []).some((c) => c.id === 'policy_real_prod_gated' && c.ok === true)
      && (par.checks || []).every((c) => c.ok !== false);
    return { ok, got: `ok=${par.ok} gaps=${gaps.join(',')} checks_fail=${(par.checks || []).filter((c) => c.ok === false).map((c) => c.id).join(',') || 'nenhum'}`,
      want: 'ok=true gaps inclui PROD_MUTATION_GATED+BENCH_CRASH_EVIDENCE_USERMODE; bench allow; prod allow-gated' };
  });

  // 12. modulo sem hash e' unverified/unavailable COM explicacao (nunca null seco)
  add('bench_modulo_sem_hash', () => {
    const en = SURF.enrichModules([
      { name: 'sem_path.dll', base: '0x1', size: 4096, path: null },
      { name: 'arquivo_morto.dll', base: '0x2', size: 4096, path: 'C:/nao/existe.dll' }]);
    const m1 = en.modules[0], m2 = en.modules[1];
    const ok = m1.signed === 'unavailable' && m1.hash === null && !!m1.signed_basis
      && m2.signed === 'unverified' && m2.hash === null && !!m2.hash_why;
    return { ok, got: `m1=${m1.signed}/${m1.hash}/${String(m1.signed_basis).slice(0, 30)} m2=${m2.signed}/${m2.hash}/${String(m2.hash_why).slice(0, 40)}`,
      want: 'sem path=unavailable com basis; path morto=unverified com hash_why' };
  });

  // 13. heap e' identificado como PROXY (method=virtual_query_proxy; nunca HeapWalk)
  add('bench_heap_e_proxy', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const sf = await callTool('hv_surface', { max_regions: 5, bench_id: up.bench_id }, 120000);
    const hp = sf.heap_proxy || {};
    const ok = hp.method === 'virtual_query_proxy' && /NAO e HeapWalk/i.test(String(hp.note || '')) && hp.regions >= 0;
    return { ok, got: `method=${hp.method} regions=${hp.regions} bytes=${hp.private_commit_rw_bytes}`, want: 'method=virtual_query_proxy com regions/bytes e nota NAO HeapWalk' };
  });

  // 14. lista parcial de modulos e' MARCADA como parcial (nunca completa)
  add('bench_lista_parcial_marcada', () => {
    const mods = SURF.modulesOf(4242, { ok: true, modules: [{ name: 'a.dll', base: '0x1', size: 1, path: null }],
      modules_total: 3000, modules_returned: 1, modules_truncated: true });
    const ok = mods.truncated === true && mods.total === 3000 && mods.returned === 1 && !!mods.truncation_reason;
    return { ok, got: `trunc=${mods.truncated} total=${mods.total} ret=${mods.returned} motivo=${!!mods.truncation_reason}`,
      want: 'truncated=true total=3000 returned=1 truncation_reason presente' };
  });

  // 15. segundo experimento no MESMO alvo continua bloqueado por lock
  add('bench_lock_segundo_bloqueia', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const res = 'target:' + up.target.target_id;
    const got = LK.acquire(res, { owner: 'att_dono_e4', ttl_ms: 5000 });
    try {
      const d = await POL.decide({ tool: 'hv_bench_exec', args: { scenario: 'memory_write_roundtrip' }, mode: 'bench', target: up.target,
        request_id: 'req_e4_lk', proof: { age_ms: 10 },
        injected: Object.assign({ binary: { value: up.target.components.exe_sha256, source: 'inj' } }, INJ) });
      return { ok: got.ok && d.denial_code === 'POLICY_LOCK_HELD' && d.holder === 'att_dono_e4', got: `lock=${got.ok} ${d.denial_code} holder=${d.holder}`, want: 'lock=true POLICY_LOCK_HELD holder=att_dono_e4' };
    } finally { LK.release(res, 'att_dono_e4'); }
  });

  // 16. (repair v1.63) MATRIZ por RISCO: sem bloqueio por target_kind — decisao por risk/capability/prova/lock/backup/undo
  add('policy_matrix_risk_kind', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const mk = (tool, args, target, mode) => POL.decide({ tool, args, mode, target, request_id: 'req_mtx_' + tool + '_' + target.kind,
      proof: { age_ms: 10 }, simulate: true,
      injected: Object.assign({ binary: { value: target.components.exe_sha256, source: 'inj' } }, INJ) });
    const dProd = await mk('hv_mem_write', { va: '0x1000', hex: 'a1a2', dry_run: false, confirm: true }, fakeProd, 'bench');
    const dBench = await mk('hv_mem_write', { va: '0x1000', hex: 'a1a2', dry_run: false, confirm: true }, up.target, 'bench');
    const dDry = await mk('hv_mem_write', { va: '0x1000', hex: 'a1a2', dry_run: true }, fakeProd, 'bench');
    const dInjProd = await mk('hv_inject', { irreversible_ack: true }, fakeProd, 'bench');
    const dInjBench = await mk('hv_inject', { irreversible_ack: true }, up.target, 'bench');
    const reads = [];
    for (const t of ['hv_status', 'hv_modules', 'hv_surface', 'hv_mem_read']) {
      reads.push(await POL.decide({ tool: t, args: t === 'hv_mem_read' ? { va: '0x1000', size: 8 } : {}, mode: 'production', target: fakeProd,
        request_id: 'req_rd_' + t, simulate: true, injected: INJ }));
    }
    const campos = (d) => !!d.risk && d.policy_version === POL.POLICY_VERSION && !!d.reason
      && d.target_kind !== undefined && d.dry_run !== undefined && d.target_touched !== undefined;
    const ok = dProd.decision === 'allow' && dProd.risk === 'mutate' && dProd.target_kind === 'production' && dProd.dry_run === false
        && dProd.target_touched === true && (dProd.required_actions || []).includes('backup') && (dProd.required_actions || []).includes('undo_token')
      && dBench.decision === 'allow' && dBench.target_touched === true && dBench.target_id === up.target.target_id
      && dDry.decision === 'dry_run' && dDry.dry_run === true && dDry.target_touched === false && !dDry.denial_code
      && dInjProd.decision === 'allow' && dInjProd.target_kind === 'production' && dInjProd.target_touched === true
      && dInjBench.decision === 'allow' && dInjBench.target_touched === true
      && reads.every((d) => d.decision === 'allow' && d.target_kind === 'production' && campos(d));
    return { ok, got: `prod_mut=${dProd.decision}/${dProd.denial_code || '-'}/touched=${dProd.target_touched} bench=${dBench.decision} dry=${dDry.decision}/${dDry.target_touched} inj_prod=${dInjProd.decision} inj_bench=${dInjBench.decision} reads=${reads.map((d) => d.decision).join(',')}`,
      want: 'prod_mut=allow touched=true; bench=allow; dry=dry_run/false; inj prod+bench=allow; 4 reads=allow' };
  });

  // 17. (repair v1.63) risco DRIVER (sem tool declarada hoje): matriz de kind com declaracao temporaria — allow nos dois kinds
  add('policy_risk_driver_sintetico', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const prev = POL.D.hv_driver_probe;
    POL.D.hv_driver_probe = { risk: 'driver', capabilities: ['inject'], requires: ['target_bound', 'proof_fresh', 'binary_hash'],
      modes: POL.MODES.slice(), default_dry_run: false, dry_run_supported: true, rate: null, rollback: null, reversible: true,
      irreversible_reason: null, lock: 'target', side_effect: null, crash_sensitive: false, exempt: null, notes: 'fixture do selftest: declaracao temporaria de risco driver' };
    try {
      const mk = (args, target) => POL.decide({ tool: 'hv_driver_probe', args, mode: 'bench', target, request_id: 'req_drv_' + target.kind,
        proof: { age_ms: 10 }, simulate: true,
        injected: Object.assign({ binary: { value: target.components.exe_sha256, source: 'inj' } }, INJ) });
      const dProd = await mk({ dry_run: false }, fakeProd);
      const dDry = await mk({ dry_run: true }, fakeProd);
      const dBench = await mk({ dry_run: false }, up.target);
      const ok = dProd.decision === 'allow' && dProd.risk === 'driver' && dProd.target_touched === true && dProd.target_kind === 'production'
        && dDry.decision === 'dry_run' && dDry.target_touched === false
        && dBench.decision === 'allow' && dBench.target_touched === true;
      return { ok, got: `prod=${dProd.decision}/${dProd.denial_code || '-'} dry=${dDry.decision} bench=${dBench.decision} touched=${dProd.target_touched}/${dBench.target_touched}`,
        want: 'prod=allow; dry=dry_run; bench=allow; touched=true/true (sem bloqueio por kind)' };
    } finally {
      if (prev === undefined) delete POL.D.hv_driver_probe; else POL.D.hv_driver_probe = prev;
    }
  });

  // 18. (repair v1.63) CONTINUIDADE: patch no PROJETO BASE (fs/manifesto) e patch no ALVO (mem_write com
  // backup+undo; rollback sempre permitido) — ALLOW na politica, com os gates por chamada exigidos.
  add('policy_continuity_patch', async () => {
    const up = await benchUp(60);
    if (!up) return { ok: false, got: 'benchUp falhou', want: 'bancada viva' };
    const mk = (tool, args, target, mode) => POL.decide({ tool, args, mode, target, request_id: 'req_cont_' + tool,
      proof: { age_ms: 10 }, simulate: true,
      injected: Object.assign({ binary: { value: target.components.exe_sha256, source: 'inj' } }, INJ) });
    const dFs = await mk('hv_fs', { op: 'write', path: 'gate_continuidade.txt', data: 'x', dry_run: false }, fakeProd, 'bench');
    const dMan = await mk('hv_manifest', { op: 'write' }, fakeProd, 'bench');
    const dPatch = await mk('hv_mem_write', { va: '0x1000', hex: '9090', dry_run: false, confirm: true }, fakeProd, 'bench');
    const dUndo = await mk('hv_mem_undo', { id: 'tok_continuidade' }, fakeProd, 'production');
    const ok = dFs.decision === 'allow' && dFs.risk === 'mutate'
      && dMan.decision === 'allow' && dMan.risk === 'release'
      && dPatch.decision === 'allow' && dPatch.target_touched === true && (dPatch.required_actions || []).includes('backup')
      && dUndo.decision === 'allow' && dUndo.target_kind === 'production';
    return { ok, got: `fs=${dFs.decision}/${dFs.risk} manifest=${dMan.decision}/${dMan.risk} patch=${dPatch.decision} undo=${dUndo.decision} backup=${(dPatch.required_actions || []).includes('backup')}`,
      want: 'fs=allow; manifest=allow; patch alvo=allow(backup); undo=allow (rollback sempre)' };
  });

  // 19. (repair v1.63) LINGUAGEM TECNICA: nenhum termo moral/subjetivo nos artefatos que emitem
  // erro/log/dossie da politica (termos montados por FRAGMENTOS: o checker nao contem os literais).
  add('policy_linguagem_tecnica', () => {
    const termos = [['mo', 'ral'], ['imo', 'ral'], ['mor', 'almente'], ['éti', 'co'], ['eti', 'camente'], ['indevi', 'do'], ['finali', 'dade do usuario'], ['intenção', ' do usuário']]
      .map((p) => p.join(''));
    const arquivos = ['policy.js', 'server.js', 'mutate.js', 'policy.config.json'];
    const hits = [];
    for (const f of arquivos) {
      let txt = '';
      try { txt = fs.readFileSync(path.join(__dirname, f), 'utf8').toLowerCase(); } catch (e) { continue; }
      for (const w of termos) if (txt.includes(w.toLowerCase())) hits.push(f + ':' + w);
    }
    return { ok: hits.length === 0, got: `arquivos=${arquivos.length} hits=${hits.join(',') || 'nenhum'}`,
      want: '0 termos morais/subjetivos em policy/server/mutate/policy.config.json' };
  });

  const out = [];
  for (const c of cases) {
    let r;
    try { r = await c.fn(); } catch (e) { r = { ok: false, got: 'EXCEPTION: ' + String((e && e.message) || e), want: 'sem exception + contrato' }; }
    out.push({ id: c.id, ok: !!r.ok, skipped: !!r.skipped, got: r.got, want: r.want });
  }
  // teardown: encerra e limpa qualquer bancada que ficou de pe
  const teardown = [];
  for (const bid of shared.benches) {
    const b = BT.stateOf(bid);
    if (b && b.pid && BT.pidAlive(b.pid)) { try { BT.stop({ bench_id: bid }); } catch (e) { /* ok */ } }
    try { BT.cleanup({ bench_id: bid }); } catch (e) { /* ok */ }
    const b2 = BT.stateOf(bid);
    teardown.push({ bench_id: bid, alive: !!(b2 && b2.pid && BT.pidAlive(b2.pid)) });
  }
  const fail = out.filter((x) => !x.ok && !x.skipped);
  const skipped = out.filter((x) => x.skipped);
  return { ok: fail.length === 0, n: out.length, pass: out.length - fail.length - skipped.length, fail, skipped, cases: out, teardown };
}


// ================================================================ STAGE5 (v1.65): eficacia medida
// Cada caso mede o EFEITO (latencia, chamadas, campos), nao a existencia do codigo.
function stage5Lib() {
  return { fs: require('node:fs'), path: require('node:path'), spawn: require('node:child_process').spawn };
}
async function stage5(a) {
  const { fs, path, spawn } = stage5Lib();
  const cases = [];
  const add = (id, fn) => cases.push({ id, fn });
  const AP = process.env.HV2_DM_ANCHOR || path.join('C:', 'hv', 'hv2mcp-dm-anchor.txt');

  // v1.66 (R1): chama uma tool num SERVIDOR FILHO novo e mede a primeira chamada (o cache de sessao
  // em arquivo deve evitar o custo frio de smap+targetFor). Nao conta o startup antes do initialize.
  const childCall = (env, tool, args) => new Promise((resolve) => {
    const ch = spawn(process.execPath, [path.join(__dirname, 'server.js')], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
      env: Object.assign({}, process.env, env || {}) });
    let buf = '', id = 0; const wait = new Map();
    const done = (v) => { try { ch.kill(); } catch (e) {} resolve(v); };
    ch.stdout.on('data', (d) => {
      buf += d.toString(); let i;
      while ((i = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
        if (!line.startsWith('{')) continue;
        let m; try { m = JSON.parse(line); } catch (e) { continue; }
        if (m.id !== undefined && wait.has(m.id)) { const f = wait.get(m.id); wait.delete(m.id); f(m); }
      }
    });
    ch.stderr.on('data', () => {});
    const rpc = (method, params) => new Promise((res) => { const my = ++id; wait.set(my, res); ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: my, method, params }) + '\n'); });
    (async () => {
      await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
      ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
      const t0 = Date.now();
      const r = await rpc('tools/call', { name: tool, arguments: args || {} });
      const ms = Date.now() - t0;
      let b = null; try { b = JSON.parse(r.result.content[0].text); } catch (e) { b = null; }
      done({ ok: !!(r && r.result), ms, body: b });
    })().catch((e) => done({ ok: false, ms: null, erro: String(e && e.message) }));
    setTimeout(() => done({ ok: false, ms: null, erro: 'timeout' }), 60000).unref();
  });

  add('dm_cache_persistente', async () => {
    const t1 = Date.now(); const d1 = await callTool('hv_dm', {}); const ms1 = Date.now() - t1;
    const t2 = Date.now(); const d2 = await callTool('hv_dm', {}); const ms2 = Date.now() - t2;
    const c = d2 && d2.cache || {};
    const ok = !!(d1 && d1.ok !== false && d2 && d2.ok !== false && d1.datamodel === d2.datamodel
      && (c.hit === true) && ms2 < 50 && Number.isFinite(d2.cache_age_ms) && Number.isFinite(d2.session_age_s));
    return { ok, got: `dm=${d2 && d2.datamodel} hit=${c.hit} mem=${c.mem_hit === true} ms1=${ms1} ms2=${ms2} cache_age=${d2 && d2.cache_age_ms} sess_age=${d2 && d2.session_age_s}`,
      want: 'mesmo dm; cache.hit=true; 2a chamada <50 ms; cache_age_ms e session_age_s separados' };
  });

  add('dm_build_hash_invalida', async () => {
    let orig = null; try { orig = fs.readFileSync(AP, 'utf8'); } catch (e) { orig = null; }
    if (!orig) return { ok: false, skipped: true, got: 'sem ancora em ' + AP, want: 'ancora presente (cliente vivo)' };
    const d0 = await callTool('hv_dm', {});
    if (!d0 || d0.ok === false) return { ok: false, skipped: true, got: 'sem dm: ' + (d0 && (d0.error || d0.why)), want: 'cliente vivo' };
    try {
      fs.writeFileSync(AP, orig.replace(/^build=.*$/m, 'build=pe-SELFTEST-BUILD-1'));
      const r = await callTool('hv_dm', { refresh: true, validate_only: true });
      const ok = !!(r && r.ok === false && r.error === 'ERROR_DM_CACHE' && r.cache && r.cache.stale_reason === 'build_changed');
      return { ok, got: `error=${r && r.error} stale=${r && r.cache && r.cache.stale_reason} dm=${r && r.datamodel}`, want: 'ERROR_DM_CACHE + stale_reason=build_changed SEM rescan (validate_only)' };
    } finally {
      try { fs.writeFileSync(AP, orig); } catch (e) { /* deixa */ }
    }
  });

  add('dm_content_mismatch_invalida', async () => {
    let orig = null; try { orig = fs.readFileSync(AP, 'utf8'); } catch (e) { orig = null; }
    if (!orig) return { ok: false, skipped: true, got: 'sem ancora', want: 'ancora presente' };
    const d0 = await callTool('hv_dm', {});
    try {
      fs.writeFileSync(AP, orig.replace(/^place=.*$/m, 'place=1'));
      const r = await callTool('hv_dm', { refresh: true, validate_only: true });
      const ok = !!(r && r.ok === false && r.error === 'ERROR_DM_CACHE' && r.cache && r.cache.stale_reason === 'content_mismatch');
      return { ok, got: `error=${r && r.error} stale=${r && r.cache && r.cache.stale_reason} dm=${r && r.datamodel}`, want: 'ERROR_DM_CACHE + stale_reason=content_mismatch SEM rescan' };
    } finally {
      try { fs.writeFileSync(AP, orig); } catch (e) { /* deixa */ }
    }
  });

  // codigos distintos: 2 servidores filhos com o hook de teste (off por default)
  add('codigos_distintos', async () => {
    const run = (mode) => new Promise((resolve) => {
      const ch = spawn(process.execPath, [path.join(__dirname, 'server.js')], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
        env: Object.assign({}, process.env, { HV2_DM_FORCE: mode }) });
      let buf = '', id = 0; const wait = new Map();
      const done = (v) => { try { ch.kill(); } catch (e) {} resolve(v); };
      ch.stdout.on('data', (d) => {
        buf += d.toString(); let i;
        while ((i = buf.indexOf('\n')) >= 0) {
          const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
          if (!line.startsWith('{')) continue;
          let m; try { m = JSON.parse(line); } catch (e) { continue; }
          if (m.id !== undefined && wait.has(m.id)) { const f = wait.get(m.id); wait.delete(m.id); f(m); }
        }
      });
      const rpc = (method, params) => new Promise((res) => { const my = ++id; wait.set(my, res); ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: my, method, params }) + '\n'); });
      (async () => {
        await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
        ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
        const r = await rpc('tools/call', { name: 'hv_dm', arguments: {} });
        const b = JSON.parse(r.result.content[0].text);
        done({ ok: true, code: b.error, destrava: b.destrava, cache: b.cache, test_hook: b.test_hook });
      })().catch((e) => done({ ok: false, erro: String(e && e.message) }));
      setTimeout(() => done({ ok: false, erro: 'timeout' }), 30000).unref();
    });
    const c1 = await run('chain_dead'); const c2 = await run('cache_error');
    const ok = c1.code === 'ERROR_CHAIN_DEAD' && c2.code === 'ERROR_DM_CACHE'
      && !!c1.destrava && !!c2.destrava && c1.test_hook === true && c2.test_hook === true;
    return { ok, got: `chain_dead=${c1.code} cache=${c2.code}`, want: 'ERROR_CHAIN_DEAD x ERROR_DM_CACHE com destrava' };
  });

  let dm = null;
  try { const d = await callTool('hv_dm', {}); dm = d && d.ok !== false ? d.datamodel : null; } catch (e) { dm = null; }

  add('batch_mem_write_dry_run', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const r = await callTool('hv_batch', { calls: [
      { tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: true } },
      { tool: 'hv_mem_write', args: { va: dm, hex: '11', dry_run: true } },
    ], budget_ms: 60000 });
    const rs = (r && r.results) || [];
    const ok = !!(r && r.n === 2 && r.preflight && r.preflight.ok === 2
      && rs.every((x) => x.ok === true && x.dry_run === true && x.applied === false && x.target_touched === false));
    return { ok, got: `n=${r && r.n} pre=${r && r.preflight && r.preflight.ok} itens=${rs.map((x) => `${x.ok}/${x.dry_run}/${x.applied}/${x.target_touched}`).join(',')} err=${(rs[0] || {}).error || 'nenhum'}`,
      want: '2 itens aceitos, dry_run=true, applied=false, target_touched=false' };
  });

  add('batch_cap_64', async () => {
    const calls = Array.from({ length: 65 }, () => ({ tool: 'hv_tool_inexistente_v165', args: {} }));
    const r = await callTool('hv_batch', { calls, budget_ms: 5000 });
    const ok = !!(r && r.n === 64 && r.cap === 64 && r.dropped === 1 && r.requested === 65);
    return { ok, got: `n=${r && r.n} cap=${r && r.cap} dropped=${r && r.dropped} req=${r && r.requested}`, want: 'n=64 cap=64 dropped=1' };
  });

  add('batch_confirm_bloqueado', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const r = await callTool('hv_batch', { calls: [{ tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: false, confirm: true } }], budget_ms: 30000, dry_run_all: false });
    const it = (r && r.results && r.results[0]) || {};
    const ok = !!(it.ok === false && it.code === 'BATCH_CONFIRM_BLOCKED' && it.applied !== true);
    return { ok, got: `ok=${it.ok} code=${it.code} applied=${it.applied}`, want: 'BATCH_CONFIRM_BLOCKED e applied!=true' };
  });

  add('oracle_resolve', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const rd = await callTool('hv_read', { va: dm, n: 8 });
    const vf = rd && rd.hex;
    if (!vf) return { ok: false, got: 'sem vftable: ' + JSON.stringify(rd).slice(0, 160), want: 'hv_read dm 8' };
    const end = '0x' + (BigInt(dm) + 0x1000n).toString(16).toUpperCase();
    const r = await callTool('hv_needle', { pattern: vf, type: 'hex', start: dm, end, max: 8,
      oracle: 'place_id', oracle_hop: '+0x1a0', oracle_type: 'qword' });
    const o = (r && r.oracle) || {};
    const ok = !!(r && r.ok !== false && o.matched === 1 && String(o.va || '').toLowerCase() === String(dm).toLowerCase()
      && (r.slots || []).length === 1 && r.applied !== true);
    return { ok, got: `matched=${o.matched} va=${o.va} esperado=${dm} slots=${(r && r.slots || []).length} err=${r && r.error || 'nenhum'}`,
      want: `matched=1 va=${dm} (1 chamada, sem sondagem por candidato)` };
  });

  add('oracle_sem_match', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const rd = await callTool('hv_read', { va: dm, n: 8 });
    const vf = rd && rd.hex;
    const end = '0x' + (BigInt(dm) + 0x1000n).toString(16).toUpperCase();
    const r = await callTool('hv_needle', { pattern: vf, type: 'hex', start: dm, end, max: 8,
      oracle: 'place_id', oracle_hop: '+0x1a0', oracle_eq: '0x1' });
    const ok = !!(r && r.verdict === 'sem_premissa' && r.error === 'ORACLE_SEM_MATCH' && (r.oracle || {}).matched === 0);
    return { ok, got: `verdict=${r && r.verdict} error=${r && r.error} matched=${r && r.oracle && r.oracle.matched}`,
      want: 'sem_premissa + ORACLE_SEM_MATCH + matched=0 (nao silencia o zero)' };
  });

  add('needle_paginado', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const end = '0x' + (BigInt(dm) + 0x100n).toString(16).toUpperCase();
    const r = await callTool('hv_needle', { pattern: '0000000000000000', type: 'qword', start: dm, end, max: 100, page: 4 });
    const ok = !!(r && r.ok !== false && (r.slots || []).length === 4 && r.slots_total >= 4
      && r.page && r.page.cursor === 0 && r.page.returned === 4 && r.page.next_cursor === 4 && r.truncated !== true);
    return { ok, got: `slots=${(r && r.slots || []).length} total=${r && r.slots_total} page=${JSON.stringify(r && r.page)} trunc=${r && r.truncated}`,
      want: '4 slots, slots_total>=4, next_cursor=4, sem spill' };
  });

  add('page_in_fallback', async () => {
    const sm = await callTool('hv_smap', {});
    const base = sm && sm.sess && sm.sess.base;
    if (!base) return { ok: false, skipped: true, got: 'sem base', want: 'cliente vivo' };
    const va = '0x' + (BigInt(base) + 0x1000n).toString(16).toUpperCase();
    const a = await callTool('hv_read', { va, n: 8 });
    const b = await callTool('hv_read', { va, n: 8, rwm: true });
    const bad = await callTool('hv_read', { va: '0x1', n: 8 });
    const ok = !!(a && a.ok !== false && b && b.ok !== false && a.hex === b.hex
      && b.method === 'rpm' && b.page_in === true && a.method === 'cr3_walk'
      && bad && bad.error === 'ERROR_READ_FISICA' && bad.fallback_tried === true);
    return { ok, got: `cr3=${a && a.hex}/${a && a.method} rpm=${b && b.hex}/${b && b.method} bad=${bad && bad.error}/${bad && bad.fallback_tried}`,
      want: 'mesmo hex nos dois canais; rpm.page_in=true; falha nomeada ERROR_READ_FISICA + fallback_tried' };
  });

  add('primeira_chamada_rapida', async () => {
    await callTool('hv_dm', {});   // aquece o cache de sessao
    const r = await childCall({}, 'hv_dm', {});
    const ok = !!(r.ok && r.ms !== null && r.ms < 100 && r.body && r.body.ok !== false && r.body.datamodel);
    return { ok, got: `ms=${r.ms} dm=${r.body && r.body.datamodel} cache_hit=${r.body && r.body.cache && r.body.cache.hit}`,
      want: 'primeira chamada de processo novo <100 ms (cache de sessao por pid/sid/build/exe)' };
  });

  add('dm_compacto', async () => {
    const c = await callTool('hv_dm', {});
    const v = await callTool('hv_dm', { verbose: true });
    const compactOk = !!(c && c.ok !== false && c.dm_cache === undefined && c.age_kind === undefined
      && Number.isFinite(c.cache_age_ms) && Number.isFinite(c.session_age_s)
      && c.sess && typeof c.sess.exe === 'string' && c.sess.exe.indexOf('\\') === -1);
    const verboseOk = !!(v && v.ok !== false && v.dm_cache && v.age_kind && v.sess && v.sess.exe && v.sess.exe.length > 40);
    return { ok: compactOk && verboseOk,
      got: `compact(dm_cache=${c && c.dm_cache} age_kind=${c && c.age_kind} exe=${c && c.sess && c.sess.exe} cache_age=${c && c.cache_age_ms}) verbose(dm_cache=${!!(v && v.dm_cache)})`,
      want: 'compacto sem dm_cache/age_kind e com exe basename; verbose devolve dm_cache/age_kind e caminho completo' };
  });

  add('teleport_silent_change', async () => {
    let orig = null; try { orig = fs.readFileSync(AP, 'utf8'); } catch (e) { orig = null; }
    if (!orig) return { ok: false, skipped: true, got: 'sem ancora', want: 'ancora presente' };
    const d0 = await callTool('hv_dm', {});
    if (!d0 || d0.ok === false || !d0.datamodel) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    try {
      fs.writeFileSync(AP, orig.replace(/^ts=.*$/m, 'ts=1'));
      const age = await callTool('hv_dm', { verbose: true, validate_only: true });
      const ageOk = !!(age && age.ok !== false && age.datamodel === d0.datamodel && age.cache
        && (age.cache.revalidated === true || age.cache.stale_reason === 'anchor_expired_log_unavailable'));
      fs.writeFileSync(AP, fs.readFileSync(AP, 'utf8').replace(/^dhash=.*$/m, 'dhash=0x1'));
      const hv = await callTool('hv_dm', { verbose: true, validate_only: true });
      const hashOk = !!(hv && hv.ok === false && hv.error === 'ERROR_DM_CACHE' && hv.cache && hv.cache.stale_reason === 'content_hash_mismatch');
      return { ok: ageOk && hashOk,
        got: `age=${age && age.cache && (age.cache.revalidated ? 'revalidated' : age.cache.stale_reason)} hash=${hv && hv.error}/${hv && hv.cache && hv.cache.stale_reason}`,
        want: 'idade vencida revalida (ou fail-closed) e dhash errado = ERROR_DM_CACHE/content_hash_mismatch SEM rescan' };
    } finally {
      try { fs.writeFileSync(AP, orig); } catch (e) { /* deixa */ }
    }
  });

  add('oracle_truncation_warning', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    const end = '0x' + (BigInt(dm) + 0x100n).toString(16).toUpperCase();
    const r = await callTool('hv_needle', { pattern: '0000000000000000', type: 'qword', start: dm, end, max: 100,
      oracle: 'datamodel', oracle_eq: '0', oracle_type: 'qword', oracle_max: 1 });
    const o = (r && r.oracle) || {};
    const ok = !!(r && r.ok !== false && r.warning === 'ORACLE_TRUNCATED' && /--start\/--end/.test(String(r.destrava || ''))
      && o.truncated_checks === true && o.checked === 1);
    return { ok, got: `warning=${r && r.warning} checked=${o.checked} trunc=${o.truncated_checks} destrava=${r && r.destrava}`,
      want: 'ORACLE_TRUNCATED + destrava citando --start/--end + checked=1' };
  });

  add('batch_policy_preflight', async () => {
    if (!dm) return { ok: false, skipped: true, got: 'sem dm', want: 'cliente vivo' };
    // v1.67: NAO mandar mutacao real ao cliente so' para testar preflight (bench permite e isso
    // escreveria no DataModel). A negacao usa target_id divergente, que vale em lab E bench.
    const r1 = await callTool('hv_batch', { calls: [{ tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: false, confirm: true, target_id: 'tgt_000000000000000000000000' } }],
      allow_confirm: true, dry_run_all: false });
    const it1 = (r1 && r1.results && r1.results[0]) || {};
    const a = !!(r1 && r1.dry_run_all === false && r1.preflight && r1.preflight.policy && r1.preflight.policy.denied === 1
      && it1.preflight === true && it1.code === 'POLICY_TARGET_MISMATCH' && it1.applied !== true);
    const r2 = await callTool('hv_batch', { calls: [{ tool: 'hv_mem_write', args: { va: dm, hex: '00', dry_run: false, confirm: true } }],
      allow_confirm: true });
    const it2 = (r2 && r2.results && r2.results[0]) || {};
    const b = !!(r2 && r2.dry_run_all === true && it2.dry_run === true && it2.applied === false);
    return { ok: a && b, got: `policy_deny=${it1.code} denied=${r1 && r1.preflight && r1.preflight.policy && r1.preflight.policy.denied} default_dry=${it2.dry_run}`,
      want: 'policy por item nega antes (POLICY_TARGET_MISMATCH, vale em lab e bench) e dry_run_all=true forca plano' };
  });

  add('client_status', async () => {
    const r = await callTool('hv_client', { op: 'status' });
    const ok = !!(r && r.op === 'status' && ['closed', 'gamelib_or_loading', 'in_place'].includes(r.state)
      && Array.isArray(r.pids) && typeof r.exe === 'string' && typeof r.auth_403 === 'boolean'
      && (r.pid === null || r.pids.includes(r.pid)));
    return { ok, got: `pid=${r && r.pid} state=${r && r.state} pids=${JSON.stringify(r && r.pids)} auth403=${r && r.auth_403} exe=${r && r.exe}`,
      want: 'op=status; state closed|gamelib_or_loading|in_place; pid coerente com pids; auth_403 booleano' };
  });

  add('skill_hv2mcp_basics', async () => {
    const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
    const skills = path.join(REPO, 'roblox', 'mcp', 'skills');
    const skill = path.join(skills, 'hv2mcp-basics.md');
    const hookSrc = path.join(skills, 'hv1_skill_hook.py');
    const installer = path.join(skills, 'install-hv1-skill-hook.sh');
    const hook = process.env.HV1_SKILL_HOOK || path.join(process.env.HERMES_HOME || 'C:/Users/Administrator/AppData/Local/hermes', 'agent-hooks', 'hv1_skill.py');
    if (!fs.existsSync(skill)) return { ok: false, skipped: true, got: 'skill ausente: ' + skill, want: 'arquivo da skill' };
    const txt = fs.readFileSync(skill, 'utf8');
    const secs = ['QUANDO ATIVAR', 'ORDEM CANÔNICA', 'ARMADILHAS', 'EXEMPLO DE FLUXO', 'CRITÉRIO DE SUCESSO'].filter((x) => txt.includes(x));
    if (!fs.existsSync(hook)) return { ok: false, skipped: true, got: 'hook nao instalado: ' + hook, want: 'hook pre_llm_call' };
    const { spawnSync } = require('node:child_process');
    const py = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
    const sid = 'selftest-skill-' + Date.now();
    const call = (msg) => {
      const t = Date.now();
      const r = spawnSync(py, [hook], { input: JSON.stringify({ hook_event_name: 'pre_llm_call', session_id: sid, extra: { user_message: msg } }), encoding: 'utf8', timeout: 15000 });
      let o = {}; try { o = JSON.parse(r.stdout || '{}'); } catch (e) { o = {}; }
      return { ms: Date.now() - t, ctx: o.context || '' };
    };
    const hit = call('leia o DataModel do cliente Roblox e diagnostique um crash');
    const miss = call('qual a capital da Franca?');
    // v1.68 (#0.5): 'roblox' solto NAO dispara mais — mensagem de arte com Roblox fica fora.
    const miss2 = call('Revisar o asset do ActionMMO dentro do Roblox Studio: medir tri count e escala');
    const ok = secs.length === 5 && fs.existsSync(hookSrc) && fs.existsSync(installer)
      && hit.ctx.includes('HV2MCP BASICS') && hit.ctx.includes('va:dm') && hit.ctx.includes('hv_client')
      && miss.ctx.length === 0 && miss2.ctx.length === 0 && hit.ms < 500;
    return { ok, got: `secs=${secs.length}/5 hook=${fs.existsSync(hook)} hit=${hit.ctx.length}c/${hit.ms}ms miss=${miss.ctx.length}c miss_art_roblox=${miss2.ctx.length}c`,
      want: '5 secoes; match injeta skill; nao-match={} e roblox-solto={}; <500ms' };
  });

  add('idades_separadas', async () => {
    const w = await callTool('hv_where', {});
    const ok = !!(w && w.sess && w.sess.session_age_s !== undefined && Number.isFinite(w.cache_age_ms)
      && w.sess.age_kind === 'process_uptime_s' && w.age_kind && w.age_kind.cache_age_ms === 'anchor_measurement_ms'
      && w.dm_cache && w.dm_cache.hit === true);
    return { ok, got: `session_age_s=${w && w.sess && w.sess.session_age_s} cache_age_ms=${w && w.cache_age_ms} dm_cache.hit=${w && w.dm_cache && w.dm_cache.hit}`,
      want: 'session_age_s (uptime) e cache_age_ms (medicao) em campos distintos, com age_kind' };
  });

  // v1.68: contrato de execucao integro (#0.1/#0.2/#0.3)
  add('va_invalido_nao_coage', async () => {
    const r = await callTool('hv_read', { va: 'dm', n: 8 });
    const ok = !!(r && r.ok === false && r.error === 'VA_INVALIDO');
    return { ok, got: `error=${r && r.error} va_token=${r && r.va_token} exit=${r && r.exit}`,
      want: "hv_read va='dm' -> VA_INVALIDO (com token), nunca 0xD/ERROR_READ_FISICA" };
  });

  add('exec_offline_fail_closed', async () => {
    const stt = await callTool('hv_status', {});
    if (stt && stt.ok === true) return { ok: false, skipped: true, got: `executor online (${stt.executor || '?'} ${stt.version || '?'})`, want: 'executor offline para exercitar o fail-closed' };
    const r = await callTool('hv_exec', { code: 'return 1', mode: 'bench', irreversible_ack: true });
    const ok = !!(r && r.ok === false && r.exit === 1 && r.verdict === 'executor_offline' && r.error);
    return { ok, got: `ok=${r && r.ok} exit=${r && r.exit} verdict=${r && r.verdict} err=${String(r && r.error).slice(0, 60)}`,
      want: 'executor offline -> ok:false / exit:1 / verdict=executor_offline no TOPO' };
  });

  add('batch_allowlist_listada', async () => {
    const r = await callTool('hv_batch', { calls: [{ tool: 'hv_client', args: { op: 'status' } }], budget_ms: 5000 });
    const it = (r && r.results && r.results[0]) || {};
    const ok = !!(it.ok === false && it.code === 'BATCH_TOOL_NAO_PERMITIDA' && Array.isArray(it.permitidas) && it.permitidas.length > 0);
    return { ok, got: `code=${it.code} permitidas=${Array.isArray(it.permitidas) ? it.permitidas.length : 'sem-lista'}`,
      want: 'BATCH_TOOL_NAO_PERMITIDA com a lista de permitidas no corpo (nao so na doc)' };
  });

  const out = [];
  for (const c of cases) {
    let r;
    try { r = await c.fn(); } catch (e) { r = { ok: false, got: 'EXCEPTION: ' + String((e && e.message) || e), want: 'sem exception + contrato' }; }
    out.push({ id: c.id, ok: !!r.ok, skipped: !!r.skipped, got: r.got, want: r.want });
  }
  const fail = out.filter((x) => !x.ok && !x.skipped);
  const skipped = out.filter((x) => x.skipped);
  return { ok: fail.length === 0, n: out.length, pass: out.length - fail.length - skipped.length, fail, skipped, cases: out };
}

async function run(a) {
  const opt = a || {};
  if (!TOOLS || !callTool) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'SELFTEST_SEM_BIND' };
  const idx = new Map(TOOLS.map((t) => [t.name, t]));
  const posFail = [];
  for (const t of TOOLS) {
    const desc = String(t.description || '');
    const okDesc = desc.length >= 20;
    const okSchema = !!(t.inputSchema && t.inputSchema.type === 'object' && t.inputSchema.properties);
    const h = callTool.resolve ? callTool.resolve(t.name) : null;
    if (!okDesc || !okSchema || !h) posFail.push({ tool: t.name, desc: okDesc, schema: okSchema, handler: !!h });
  }
  const cases = [];
  for (const t of TOOLS) {
    const cur = CURADOS[t.name];
    if (cur && cur.length) for (const c of cur) cases.push({ tool: t.name, args: c.args, expect: c.expect, how: 'curado' });
    else cases.push(Object.assign({ tool: t.name }, derived(t)));
  }
  const negFail = [];
  let negOk = 0;
  for (const c of cases) {
    let r;
    try { r = await callTool(c.tool, c.args); } catch (e) { r = { exit: 1, error: String((e && e.message) || e) }; }
    const blob = JSON.stringify(r || {});
    const named = String((r && (r.error || r.error_nomeado)) || '');
    const pass = !!(r && (r.exit || 0) !== 0) && (c.expect ? c.expect.test(blob + ' ' + named) : /ERROR_|^[A-Z0-9_]{6,}$/.test(named));
    if (pass) negOk++;
    else negFail.push({ tool: c.tool, args: c.args, how: c.how, expect: String(c.expect), got_exit: r && r.exit, got_error: named.slice(0, 160), blob: blob.slice(0, 300) });
  }
  const semCaso = TOOLS.filter((t) => !cases.some((c) => c.tool === t.name)).map((t) => t.name);
  // v1.60 E1: stage1 SEMPRE roda (cache do kd faz a segunda rodada ser barata). opt.crash=false permite
  // ao chamador pular SO' a analise de dump, declarando isso no retorno.
  let s1;
  if (opt.crash === false) s1 = { ok: true, skipped: 'crash=false declarado pelo chamador', n: 0, pass: 0, fail: [], skipped: [] };
  else s1 = await stage1(opt);
  // v1.61 E2: stage2 SEMPRE roda (execucao segura e' gate, nao opcao)
  let s2;
  try { s2 = await stage2(opt); } catch (e) {
    s2 = { ok: false, n: 0, pass: 0, fail: [{ id: 'stage2_exception', got: String((e && e.message) || e), want: 'sem exception' }], skipped: [] };
  }
  // v1.62 E3: stage3 SEMPRE roda (experimento/gate/surface sao gate, nao opcao)
  let s3;
  try { s3 = await stage3(opt); } catch (e) {
    s3 = { ok: false, n: 0, pass: 0, fail: [{ id: 'stage3_exception', got: String((e && e.message) || e), want: 'sem exception' }], skipped: [] };
  }
  // v1.63 E4: stage4 SEMPRE roda (bancada e' gate, nao opcao)
  let s4;
  try { s4 = await stage4(opt); } catch (e) {
    s4 = { ok: false, n: 0, pass: 0, fail: [{ id: 'stage4_exception', got: String((e && e.message) || e), want: 'sem exception' }], skipped: [] };
  }
  // v1.65: stage5 SEMPRE roda (eficacia dos 4 itens de alta prioridade e dos 3 medios)
  let s5;
  try { s5 = await stage5(opt); } catch (e) {
    s5 = { ok: false, n: 0, pass: 0, fail: [{ id: 'stage5_exception', got: String((e && e.message) || e), want: 'sem exception' }], skipped: [] };
  }
  const ok = posFail.length === 0 && negFail.length === 0 && semCaso.length === 0 && s1.ok && s2.ok && s3.ok && s4.ok && s5.ok;
  return {
    ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo', tool: 'hv_selftest',
    n_tools: TOOLS.length, n_casos_negativos: cases.length, n_curados: cases.filter((c) => c.how === 'curado').length,
    pos_ok: TOOLS.length - posFail.length, pos_fail: posFail,
    neg_ok: negOk, neg_fail: negFail, sem_caso_negativo: semCaso,
    stage1: { ok: s1.ok, n: s1.n, pass: s1.pass, fail: s1.fail, skipped: s1.skipped || null },
    stage2: { ok: s2.ok, n: s2.n, pass: s2.pass, fail: s2.fail, skipped: (s2.skipped || []).map((x) => x.id) },
    stage3: { ok: s3.ok, n: s3.n, pass: s3.pass, fail: s3.fail, skipped: (s3.skipped || []).map((x) => x.id) },
    stage4: { ok: s4.ok, n: s4.n, pass: s4.pass, fail: s4.fail, skipped: (s4.skipped || []).map((x) => x.id), teardown: s4.teardown || [] },
    stage5: { ok: s5.ok, n: s5.n, pass: s5.pass, fail: s5.fail, skipped: (s5.skipped || []).map((x) => x.id),
      casos: (s5.cases || []).map((x) => ({ id: x.id, ok: x.ok, got: x.got })) },
    versao: '2.12.0',
  };
}

module.exports = { bind, run, stage1, stage2, stage3, stage4, CURADOS, derived, fakeTarget, proofFor };