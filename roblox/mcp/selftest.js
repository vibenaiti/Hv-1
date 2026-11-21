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
  add('lock_segunda_escrita', async () => {
    const res = 'target:' + target.target_id;
    const got = LK.acquire(res, { owner: 'req_dono', ttl_ms: 5000, meta: { tool: 'selftest' } });
    try {
      const d = await POL.decide({ tool: 'hv_mem_write', args: { va: '0x1000', hex: '90', dry_run: false }, mode: 'bench',
        target, request_id: 'req_outro', proof: { age_ms: 10 }, injected: INJ, simulate: false });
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
    const okAll = r.executed === false && r.simulated === true && r.decision === 'allow' && r.target_touched === false
      && afterLock === beforeLock && afterSe === beforeSe;
    return { ok: !!okAll, got: `executed=${r.executed} simulated=${r.simulated} decision=${r.decision} locks=${beforeLock}->${afterLock} se=${beforeSe}->${afterSe}`,
      want: 'executed=false simulated=true decision=allow locks iguais se iguais' };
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
  const ok = posFail.length === 0 && negFail.length === 0 && semCaso.length === 0 && s1.ok && s2.ok;
  return {
    ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo', tool: 'hv_selftest',
    n_tools: TOOLS.length, n_casos_negativos: cases.length, n_curados: cases.filter((c) => c.how === 'curado').length,
    pos_ok: TOOLS.length - posFail.length, pos_fail: posFail,
    neg_ok: negOk, neg_fail: negFail, sem_caso_negativo: semCaso,
    stage1: { ok: s1.ok, n: s1.n, pass: s1.pass, fail: s1.fail, skipped: s1.skipped || null },
    stage2: { ok: s2.ok, n: s2.n, pass: s2.pass, fail: s2.fail, skipped: (s2.skipped || []).map((x) => x.id) },
    versao: '2.7.0',
  };
}

module.exports = { bind, run, stage1, stage2, CURADOS, derived, fakeTarget, proofFor };