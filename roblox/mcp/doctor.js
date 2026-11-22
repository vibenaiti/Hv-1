// doctor.js — v1.60 E1: hv_doctor em UMA chamada, wall < 3 s, com DIAGNOSTICO DE SEGURANCA REAL.
//
// Defeito medido que isto fecha: o doctor devolvia verdict:"ok" com DOIS bugchecks 0x50 no log do dia e
// o cliente fechado — "ok" era sinonimo de "nao perguntei". Agora:
//   - security.buildSecuritySnapshot() coleta HVCI/VBS, KDNET, mitigacoes do alvo, boot id, uptime,
//     drivers carregados (Running), bugchecks 1001, minidumps, suites em voo, listener, cliente, locks;
//   - cada campo traz {source, captured_at, age_ms, freshness, ttl_ms, evidence_ref};
//   - o veredito (ok|degraded|blocked|unknown) e' funcao PURA dos fatos medidos (security.verdictOf);
//   - cache velho aparece como cache (studio.mode das 06:28 lido as 14h = expired, nunca "estado atual").
//
// Nada aqui "chuta": campo sem medicao volta null com o motivo nomeado.
'use strict';
const { spawnSync } = require('node:child_process');
const path = require('node:path');
const L = require('./ledger.js');
const S = require('./studio.js');
const FR = require('./freshness.js');
const SEC = require('./security.js');
const TG = require('./target.js');
const TEL = require('./telemetry.js');   // v1.60 E1: decisao de saude + staleness de cache sao eventos

const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
const STUDIO_TTL_MS = 15 * 60 * 1000;   // modo do Studio: 15 min; acima disso e' cache, nao estado

let CTL = null;
function bindCtl(fn) { CTL = fn; }
function ctl(args, t) { try { return CTL ? (CTL(args, t) || {}) : {}; } catch (e) { return { ok: false, error: String(e && e.message) }; } }

function procs() {
  try {
    const r = spawnSync('tasklist', ['/fo', 'csv', '/nh'], { encoding: 'utf8', windowsHide: true, timeout: 20000, maxBuffer: 1 << 24 });
    const out = String(r.stdout || '');
    const rows = [];
    for (const line of out.split(/\r?\n/)) {
      const m = /^"([^"]+)","([0-9]+)"/.exec(line.trim());
      if (m) rows.push({ image: m[1].toLowerCase(), pid: Number(m[2]) });
    }
    return rows;
  } catch (e) { return null; }   // null = NAO MEDIDO (diferente de "nenhum processo")
}
function firstPid(rows, image) {
  if (!rows) return null;
  const h = rows.find((r) => r.image === image.toLowerCase());
  return h ? h.pid : null;
}

function aobDm(pid) {
  if (!pid) return null;
  const r = spawnSync(HVPY, [path.join(REPO, 'roblox/tool/probes/aob_live.py'), String(pid), 'dm'], {
    encoding: 'utf8', windowsHide: true, timeout: 12000, cwd: REPO,
  });
  const lines = String(r.stdout || '').split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
  if (!lines.length) return null;
  try { return JSON.parse(lines[lines.length - 1]); } catch (e) { return null; }
}

function gitState() {
  const st = spawnSync('git', ['status', '--porcelain'], { encoding: 'utf8', windowsHide: true, cwd: REPO, timeout: 30000 });
  const hd = spawnSync('git', ['rev-parse', 'HEAD'], { encoding: 'utf8', windowsHide: true, cwd: REPO, timeout: 30000 });
  const or = spawnSync('git', ['rev-parse', 'origin/main'], { encoding: 'utf8', windowsHide: true, cwd: REPO, timeout: 30000 });
  const dirty = String(st.stdout || '').split(/\r?\n/).filter((l) => l.trim()).length;
  const head = String(hd.stdout || '').trim();
  const origin = String(or.stdout || '').trim();
  return { dirty, clean: dirty === 0, head, origin_main: origin, head_publicado: head === origin };
}

function offsetsState(sessObj) {
  const all = L.readAll();
  const s = sessObj || L.sess() || {};
  const offs = all.filter((r) => r.kind === 'offset');
  const bs = FR.buildState({
    build: s.build || null, has_session: !!s.pid, n_records: offs.length,
    captured_at: s.pid ? L.nowMs() : null, ttl_ms: s.pid ? 3000 : null,
    evidence_ref: 'hv2ctl smap + ' + L.FILE,
  });
  const build = bs.build;
  const vivos = build ? offs.filter((r) => r.state === 'live' && r.build_hash === build).length : 0;
  const refutadosBuild = build ? offs.filter((r) => r.state === 'REFUTED' && (r.build_hash === build || r.build_hash === '*')).length : 0;
  const rotas = all.filter((r) => r.kind === 'route' && r.state === 'REFUTED');
  return {
    ok: true,
    build: build || null,
    build_state: bs.build_state,
    build_why: bs.why || null,
    build_freshness: bs.freshness,
    offsets_vivos: vivos, offsets_refutados_na_build: refutadosBuild,
    rotas_refutadas: rotas.length, ledger: L.FILE,
    n_refutacoes_por_rota_min_3: rotas.reduce((acc, r) => { acc[r.family] = (acc[r.family] || 0) + 1; return acc; }, {}),
  };
}

// v1.55 D3: a decisao e' funcao PURA dos numeros medidos (testavel com fixtures, sem tocar o ambiente).
// Mantida para compatibilidade: mcpgate exercita os 5 estados com fixtures.
function diagnose(x) {
  const {
    cpid, pode_medir, place, dmAddr, listener_ok, listener_port, dirty, studio_running,
  } = x;
  if (!cpid) {
    return studio_running
      ? 'cliente FECHADO e Studio aberto: abrir o cliente (Fishstrap) para medir memoria; para medir o LUGAR use hv_place_run'
      : 'cliente e Studio FECHADOS: abrir Fishstrap (cliente) e/ou Studio em Edit';
  }
  if (!pode_medir) {
    return `cliente pid=${cpid} SEM DataModel legivel (place=${place || 0}, dm=${dmAddr || 0}): esta no menu/loading — entrar em um jogo`;
  }
  if (!listener_ok) {
    return `cliente em jogo (place=${place}) e DataModel legivel, mas o LISTENER morreu: hv_listener op=start antes de qualquer place_run`;
  }
  if (dirty > 0) {
    return `tudo legivel (place=${place}, listener=${listener_port} ok) mas a arvore tem ${dirty} arquivo(s): commitar antes de publicar numero`;
  }
  return `pronto: cliente pid=${cpid} em place=${place}, listener=${listener_port} ok, tree limpa — hv_where / hv_ui_delta`;
}

// passo UNICO que cita o veredito e a primeira acao bloqueada (ordem: inject > memory_write > place_run)
const ACT_ORDER = ['inject', 'memory_write', 'place_run', 'memory_read'];
function nextStep(verdict, actions, warnings, cpid) {
  const bad = ACT_ORDER.map((k) => ({ k, a: actions[k] })).find((x) => x.a && x.a.state !== 'ok');
  const w = (warnings || []).map((x) => x.message).slice(0, 3).join(' | ');
  if (verdict === 'unknown') return 'veredito UNKNOWN: ' + (w || 'evidencia insuficiente') + ' — nao trate como seguro; refaca a medicao com o cliente aberto';
  if (bad && bad.a.state === 'blocked') return `${bad.k} BLOQUEADO: ${bad.a.reasons.join(', ')}${w ? ' [' + w + ']' : ''}`;
  if (verdict === 'degraded') return `degraded: ${bad ? bad.k + '=' + bad.a.state + ' (' + bad.a.reasons.join(', ') + ')' : w}${!cpid ? ' — abrir o cliente (Fishstrap)' : ''}`;
  return 'ok: alvo pronto — hv_where / hv_ui_delta / hv_crash_analyze';
}

async function doctor(a) {
  const opt = a || {};
  const t0 = L.nowMs();
  const rows = procs();
  const client_measured = rows !== null;
  const cpid = firstPid(rows, 'RobloxPlayerBeta.exe');
  const spid = firstPid(rows, 'RobloxStudioBeta.exe');
  const smap = cpid ? ctl(['smap']) : { ok: false, error: 'cliente fechado' };
  const status = cpid ? ctl(['status']) : { ok: false, error: 'cliente fechado' };
  const dm = cpid ? aobDm(cpid) : null;
  const sess = (smap && smap.sess) || {};
  const place = (dm && dm.ok && dm.place_id) || null;
  const dmAddr = (dm && dm.ok && dm.datamodel) || null;
  const pode_medir = !!(cpid && dm && dm.ok && place);
  const cachedStudio = S.studioCached();
  const stFresh = FR.cacheState({
    value: cachedStudio ? cachedStudio.mode : null, source: 'cache',
    captured_at: cachedStudio ? cachedStudio.ts : null, ttl_ms: STUDIO_TTL_MS, now: t0,
    evidence_ref: 'file:studio-state.json',
  });
  const target = TG.targetFor({ pid: cpid, base: sess.base, build: sess.build, exe: sess.exe, sid: sess.sid },
    { pid_alive: cpid ? true : false });

  // listener medido ANTES do snapshot: o estado dele entra nos locks e no veredito
  const lst = await S.listenerHealth();
  const security = await SEC.buildSecuritySnapshot({
    ctl, tasklist_rows: rows || [], client_pid: cpid, client_ready: pode_medir,
    client_place: place, listener: lst, bugcheck_window_ms: SEC.RECENT_BUGCHECK_MS,
    client_evidence: cpid ? 'tasklist pid=' + cpid + (pode_medir ? ' + aob_live dm' : ' (dm ilegivel)') : 'tasklist',
  });
  const listener = security.listener;   // ja' no formato de ciclo de vida (state/dead_for_ms/restart)
  const g = gitState();
  // E4: CIM medido (custo + cache TTL) com impacto EXPLICITO — se cair, inject/driver negam e o doctor
  // diz exatamente qual evidencia falta (nunca degrada em silencio para ok)
  let cimField = null;
  try { cimField = require('./active_runs.js').cimProbe(); } catch (e) { cimField = { ok: false, ms: null, error: String((e && e.message) || e).slice(0, 140), cached: false, ttl_ms: null }; }

  const cliente = {
    pid: cpid, base: sess.base || null, build: sess.build || null,
    place, job: (dm && dm.ok && dm.workspace) || null,
    dm_chain_live: !!(smap && smap.dm_chain_live), dm_cheap: (smap && smap.dm_cheap) || null,
    datamodel_addr: dmAddr ? '0x' + Number(dmAddr).toString(16).toUpperCase() : null,
    fonte_place: dm && dm.ok ? 'aob_live.py (ancorada)' : 'sem leitura do DataModel',
    ready: pode_medir, measured: client_measured,
    target_id: target.target_id || null,
  };
  const studio = {
    running: !!spid, pid: spid,
    mode: cachedStudio ? cachedStudio.mode : 'desconhecido',          // compat: valor cru do cache
    mode_is_current: stFresh.freshness === 'fresh',                    // E1: cache velho NAO e' estado atual
    mode_freshness: stFresh.freshness, mode_state: stFresh.state,
    place: cachedStudio ? cachedStudio.place : null,
    fonte: cachedStudio ? `cache de hv_place_run (${new Date(cachedStudio.ts).toISOString()})` : 'sem medicao recente de StudioMCP',
    captured_at: stFresh.captured_at, age_ms: stFresh.age_ms, ttl_ms: stFresh.ttl_ms,
    invalid_reason: stFresh.invalid_reason || null,
    atual: stFresh.freshness === 'fresh' ? { mode: cachedStudio.mode, place: cachedStudio.place || null } : null,
  };
  const canal = {
    attached: !!(status && status.attached), pid: (status && status.roblox_pid) || null,
    version: (status && status.version) || null,
    erro: status && status.ok === false ? String(status.error || 'sem canal') : null,
  };

  const caches = [{ name: 'studio.mode', freshness: stFresh.freshness, staleness: stFresh.staleness, state: stFresh.state,
    age_ms: stFresh.age_ms, ttl_ms: stFresh.ttl_ms }];
  const v = SEC.verdictOf({
    measured: { client: client_measured, bugchecks: security.bugchecks.ok, security: security.sources.bcd_ok && security.sources.registry_ok },
    client: { present: !!cpid, ready: pode_medir, place },
    listener: { state: listener.state, up: listener.up, alive: listener.alive, dead_for_ms: listener.dead_for_ms },
    bugcheck: { n_recent: security.bugchecks.n_recent, latest_age_ms: security.bugchecks.latest_age_ms, latest: security.bugchecks.latest },
    suites: { active: security.active_suites.active },
    studio: { running: !!spid, mode_state: cachedStudio ? cachedStudio.mode : null, mode_freshness: stFresh.freshness },
    caches, tree_dirty: g.dirty,
    security: { kdnet_enabled: security.kdnet.enabled, hvci: security.hvci.enabled },
  });

  // E1: a DECISAO de saude e o FRESCOR de cada cache viram evento estruturado (append-only, sem conteudo).
  // Nao e' log de depuracao: e' a trilha de auditoria de por que o doctor disse ok/degraded/blocked.
  for (const c of caches) {
    if (c.freshness && c.freshness !== 'fresh') {
      TEL.emit('cache_staleness', { cache: c.name, freshness: c.freshness, staleness: c.staleness, state: c.state === undefined ? null : c.state,
        age_ms: c.age_ms, ttl_ms: c.ttl_ms });
    }
  }
  if (cimField && cimField.ok === false) {
    v.warnings = (v.warnings || []).concat([{ code: 'CIM_INDISPONIVEL',
      message: 'CIM nao respondeu (' + String(cimField.error || '?').slice(0, 90) + '): deteccao de suite em voo fica PARTIAL; inject/driver negam',
      missing_evidence: 'Get-CimInstance (filhos de runs ativos) — evidencia indisponivel' }]);
    if (v.actions && v.actions.inject && v.actions.inject.state === 'ok') {
      v.actions.inject = { state: 'degraded', reasons: ['CIM_INDISPONIVEL'],
        missing_evidence: 'CIM indisponivel: nao ha como medir suite em voo com confianca (inject/driver exigem deteccao full)' };
    }
  }
  TEL.emit('policy_decision', { tool: 'hv_doctor', decision: v.verdict, reasons: v.reasons,
    warnings: (v.warnings || []).map((x) => x.code),
    cim: cimField ? { ok: cimField.ok, ms: cimField.ms, cached: !!cimField.cached } : null,
    actions: Object.keys(v.actions).reduce((acc, k) => { acc[k] = v.actions[k].state; return acc; }, {}) });

  return {
    ok: true, exit: 0, verdict: v.verdict, verdict_reasons: v.reasons, tool: 'hv_doctor',
    target_id: target.target_id || null, target_present: !!target.target_present,
    target: { present: !!target.target_present, identity_complete: !!target.identity_complete, why: target.why || null,
      missing: target.missing || [], evidence: target.evidence || null },
    pode_medir, cliente, canal, offsets_ok: offsetsState(sess),
    listener: Object.assign({ port: lst.port, life: lst.life, health: lst.health, log: lst.log }, listener),
    studio, security, actions: v.actions, warnings: v.warnings, facts: v.facts,
    tree_clean: g.clean, git: g, proximo_passo: nextStep(v.verdict, v.actions, v.warnings, cpid),
    cim: cimField ? { ok: cimField.ok, ms: cimField.ms, cached: !!cimField.cached, ttl_ms: cimField.ttl_ms,
      error: cimField.error || null, n_processes: cimField.n_processes || null,
      impact: cimField.ok ? null : 'inject/driver ficam negados (deteccao de suite em voo partial); mutate leva warning' } : null,
    wall_ms: L.nowMs() - t0,
  };
}

module.exports = { doctor, bindCtl, diagnose, nextStep, STUDIO_TTL_MS };