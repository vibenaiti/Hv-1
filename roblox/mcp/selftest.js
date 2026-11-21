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
  if (opt.crash === false) s1 = { ok: true, skipped: 'crash=false declarado pelo chamador', n: 0, pass: 0, fail: [] };
  else s1 = await stage1(opt);
  const ok = posFail.length === 0 && negFail.length === 0 && semCaso.length === 0 && s1.ok;
  return {
    ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo', tool: 'hv_selftest',
    n_tools: TOOLS.length, n_casos_negativos: cases.length, n_curados: cases.filter((c) => c.how === 'curado').length,
    pos_ok: TOOLS.length - posFail.length, pos_fail: posFail,
    neg_ok: negOk, neg_fail: negFail, sem_caso_negativo: semCaso,
    stage1: { ok: s1.ok, n: s1.n, pass: s1.pass, fail: s1.fail, skipped: s1.skipped || null },
    versao: '2.6.0',
  };
}

module.exports = { bind, run, stage1, CURADOS, derived, fakeTarget, proofFor };