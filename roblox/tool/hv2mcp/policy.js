// policy.js — v1.61 E2: POLITICA DE EXECUCAO (taxonomia de risco + declaracao por tool + decide()).
//
// Regra que isto fecha: nenhuma tool mutante executava sob contrato — o LLM mandava args e a tool tocava o
// alvo. Aqui TODA tool tem declaracao fixa (risco, capabilities, modos, requires, dry-run, rate limit,
// rollback) e TODA chamada passa por decide() antes de executar. Falha de politica vira codigo NOMEADO,
// com reason, policy_version, mode_source e audit_ref — nunca excecao generica.
//
// Modo NUNCA e' inferido do comportamento: arg explicito > sessao (arquivo) > env HV2_MODE > config local
// versionada > default 'lab'. Cada decisao carrega mode_source para a auditoria provar de onde veio.
// v1.63 repair: a execucao real e' decidida por RISCO + capability + target binding + prova + hash +
// crash + suite + dry-run/approval + rate + lock — nunca por rotulo de target_kind. O registro da
// decisao carrega target_kind/dry_run/target_touched; nenhum deles bloqueia por si (auditoria).
'use strict';
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');
const TG = require('./target.js');
const SEC = require('./security.js');
const LK = require('./locks.js');
const AR = require('./active_runs.js');
const TEL = require('./telemetry.js');

const POLICY_VERSION = '1';
const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const AUDIT_FILE = process.env.HV2_POLICY_AUDIT || path.join(HV_ROOT, 'hv2mcp-policy.jsonl');
const RATE_FILE = process.env.HV2_RATE_STORE || path.join(HV_ROOT, 'hv2mcp-ratelimit.json');
const QUAR_FILE = process.env.HV2_QUARANTINE || path.join(HV_ROOT, 'hv2mcp-quarantine.jsonl');
const SESSION_FILE = process.env.HV2_SESSION_FILE || path.join(HV_ROOT, 'hv2mcp-session.json');
const CONFIG_FILE = path.join(__dirname, 'policy.config.json');

const RISK_LEVELS = ['read', 'observe', 'mutate', 'inject', 'driver', 'release'];
const MODES = ['lab', 'bench', 'production'];

// credenciais de modo: o que cada modo PODE conceder. Config/sessao so' REMOVEM (nunca adicionam).
const MODE_CAPS = {
  lab: ['memory_read', 'observe', 'ledger', 'build', 'manifest', 'listener', 'place_run', 'memory_write', 'fs', 'fs.write', 'network.fetch', 'policy_read', 'experiment', 'bench_target'],
  bench: ['memory_read', 'observe', 'ledger', 'build', 'manifest', 'listener', 'place_run', 'memory_write', 'fs', 'fs.write', 'network.fetch', 'policy_read', 'experiment', 'inject', 'exec', 'policy_admin', 'bench_target'],
  production: ['memory_read', 'observe', 'policy_read'],
};

// allowlist de rede (E3 #9): fetch so' para host listado; host interno/metadata SEMPRE negado
const NET_ALLOW_DEFAULT = ['github.com', 'raw.githubusercontent.com', 'gist.githubusercontent.com', 'gitlab.com',
  'cdn.jsdelivr.net', 'unpkg.com', 'pastebin.com'];
const NET_BLOCK_RE = /^(localhost|127\.|0\.0\.0\.0|10\.|192\.168\.|169\.254\.|172\.(1[6-9]|2\d|3[01])\.|\[?::1\]?|metadata|instance-data)/i;
function netAllowlist() {
  const cfg = localConfig();
  const list = (cfg && Array.isArray(cfg.net_allowlist) && cfg.net_allowlist.length) ? cfg.net_allowlist : NET_ALLOW_DEFAULT;
  return list.map((h) => String(h).toLowerCase());
}
function hostOf(url) {
  try { return new URL(String(url)).hostname.toLowerCase(); } catch (e) { return null; }
}
function hostAllowed(url) {
  const h = hostOf(url);
  if (!h) return { ok: false, code: 'POLICY_HOST_INVALIDO', host: null, url: String(url).slice(0, 200) };
  if (NET_BLOCK_RE.test(h)) return { ok: false, code: 'POLICY_HOST_FORA_DA_ALLOWLIST', host: h, motivo: 'host interno/metadata bloqueado por padrao' };
  const list = netAllowlist();
  const hit = list.some((a) => h === a || h.endsWith('.' + a));
  return hit ? { ok: true, host: h } : { ok: false, code: 'POLICY_HOST_FORA_DA_ALLOWLIST', host: h, allowlist: list };
}

// ---------------------------------------------------------------- configuracoes (sessao/config/env)
let CFG_CACHE = null;
function localConfig() {
  if (CFG_CACHE) return CFG_CACHE;
  try {
    const j = JSON.parse(fs.readFileSync(CONFIG_FILE, 'utf8'));
    CFG_CACHE = { exists: true, ...j };
  } catch (e) { CFG_CACHE = { exists: false, error: String((e && e.message) || e).slice(0, 120) }; }
  return CFG_CACHE;
}
let SESS_CACHE = { mtime: 0, value: null };
function sessionConfig() {
  try {
    const st = fs.statSync(SESSION_FILE);
    if (SESS_CACHE.mtime === st.mtimeMs) return SESS_CACHE.value;
    const j = JSON.parse(fs.readFileSync(SESSION_FILE, 'utf8'));
    SESS_CACHE = { mtime: st.mtimeMs, value: j };
    return j;
  } catch (e) { return null; }
}

function resolveMode(ctx) {
  const c = ctx || {};
  if (c.mode !== undefined && c.mode !== null && c.mode !== '') {
    if (!MODES.includes(String(c.mode))) return { mode: null, source: 'arg', invalid: String(c.mode) };
    return { mode: String(c.mode), source: 'arg' };
  }
  const sess = sessionConfig();
  if (sess && MODES.includes(sess.mode) && sess.ignore_mode !== true) return { mode: sess.mode, source: 'session:' + path.basename(SESSION_FILE) };
  const env = process.env.HV2_MODE;
  if (env && MODES.includes(env)) return { mode: env, source: 'env:HV2_MODE' };
  const cfg = localConfig();
  if (cfg && cfg.exists && MODES.includes(cfg.mode)) return { mode: cfg.mode, source: 'config:policy.config.json' };
  return { mode: 'lab', source: 'default' };
}

// capabilities efetivas = modo - revogacoes de config - revogacoes de sessao
function capabilitiesFor(mode) {
  const base = new Set(MODE_CAPS[mode] || []);
  const apply = (j) => {
    if (!j) return;
    for (const k of Object.keys(j.revoke || {})) if (j.revoke[k] === true) base.delete(k);
    for (const k of Object.keys(j.grant || {})) if (j.grant[k] === true && base.has(k)) base.add(k);
  };
  apply(localConfig());
  apply(sessionConfig());
  return base;
}

// ---------------------------------------------------------------- taxonomia por tool
// Cada entrada: risco, capabilities, requires, modos, dry-run padrao, rate, rollback, lock, efeito.
// req: target_bound | proof_fresh | binary_hash | backup | undo_token | artifact_proof | listener_ready | tree_clean
function def(o) {
  return {
    risk: o.risk,
    capabilities: o.capabilities || [],
    requires: o.requires || [],
    modes: o.modes || MODES.slice(),
    default_dry_run: !!o.default_dry_run,
    dry_run_supported: o.dry_run_supported !== false,
    rate: o.rate || null,
    rollback: o.rollback === undefined ? null : o.rollback,
    reversible: o.reversible === undefined ? true : !!o.reversible,
    irreversible_reason: o.irreversible_reason || null,
    lock: o.lock || null,
    side_effect: o.side_effect || null,
    crash_sensitive: !!o.crash_sensitive,
    exempt: o.exempt || null,
    notes: o.notes || null,
  };
}

const ALL = MODES.slice();
const D = {};

// ---- read (sem mutacao; rate generoso mas existente)
for (const t of ['hv_status', 'hv_smap', 'hv_dm', 'hv_probe', 'hv_read', 'hv_needle', 'hv_chain', 'hv_threads',
  'hv_protmap', 'hv_diff', 'hv_players', 'hv_radar', 'hv_scripts', 'hv_instance', 'hv_modules', 'hv_log', 'hv_logs',
  'hv_pstate', 'hv_mem_read', 'hv_events', 'hv_crash', 'hv_report', 'hv_target', 'hv_see', 'hv_look', 'hv_ps',
  'hv_telemetry']) {
  D[t] = def({ risk: 'read', capabilities: ['memory_read'], modes: ALL, rate: { per_minute: 600 }, notes: 'leitura de estado/memoria/logs' });
}

// ---- observe (roda instrumento, nao muda alvo: dumps, probes, doctor, selftest)
D.hv_doctor = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 120 }, notes: 'le snapshot de seguranca (processos/registro/drivers); nao toca o alvo' });
D.hv_crash_analyze = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 30 }, side_effect: null, notes: 'roda kd sobre dump; grava crash_analysis no ledger' });
D.hv_selftest = def({ risk: 'observe', capabilities: ['observe', 'ledger'], modes: ALL, rate: { per_minute: 12 }, notes: 'roda os casos; alguns gravam ledger (cada append pega o proprio lock)' });
D.hv_snap = def({ risk: 'observe', capabilities: ['memory_read'], modes: ALL, rate: { per_minute: 60 }, notes: 'grava artefato + .proof.json' });
D.hv_grab = def({ risk: 'observe', capabilities: ['memory_read'], modes: ALL, rate: { per_minute: 60 }, notes: 'alias de snapshot' });
D.hv_probes = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 60 }, notes: 'probes python promovidos' });
D.hv_compat_probe = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 20 }, notes: 'audita script externo no runner' });
D.hv_batch = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 120 }, notes: 'cada item passa pela propria politica' });
D.hv_client = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 30 }, reversible: true, rollback: 'hv_client op=start', notes: 'ciclo de vida do processo Roblox (status/start/stop/restart/wait_ready); nao toca memoria do alvo' });
D.hv_watch = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, rate: { per_minute: 30 }, notes: 'spawna watcher; nao muda alvo' });
D.hv_locks = def({ risk: 'read', capabilities: ['policy_read'], modes: ALL, rate: { per_minute: 120 }, exempt: 'operational_listener', notes: 'lista/renova/libera locks; release so do proprio owner' });
D.hv_where = def({ risk: 'read', capabilities: ['memory_read'], modes: ALL, rate: { per_minute: 240 }, notes: 'composto: sessao + DataModel + offsets em uma chamada' });
D.hv_listener = def({ risk: 'observe', capabilities: ['listener'], modes: ALL, rate: { per_minute: 60 }, exempt: 'operational_listener', notes: 'health=observe; start/stop viram mutate por riskOf()' });

// ---- ledger (mutate de metadado, nunca do alvo)
D.hv_offsets = def({ risk: 'read', capabilities: ['ledger'], modes: ALL, rate: { per_minute: 60 }, lock: 'ledger', rollback: null, reversible: true,
  exempt: 'ledger_metadata', notes: 'op=list/check le; record/refute grava ledger (riskOf muda para mutate) — metadado, nao alvo' });
D.hv_route_ledger = def({ risk: 'read', capabilities: ['ledger'], modes: ALL, rate: { per_minute: 60 }, lock: 'ledger',
  exempt: 'ledger_metadata', notes: 'op=refute grava REFUTED (riskOf muda para mutate) — metadado, nao alvo' });

// ---- mutate: memoria do alvo (o foco da etapa)
D.hv_mem_write = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['lab', 'bench'],
  requires: ['target_bound', 'proof_fresh', 'binary_hash', 'backup', 'undo_token'],
  default_dry_run: true, dry_run_supported: true, rate: { per_target_per_minute: 10 }, rollback: 'hv_mem_undo',
  lock: 'target', side_effect: 'memory.write', crash_sensitive: true, notes: 'backup+undo obrigatorios; dry-run valida tudo sem tocar' });
D.hv_mem_undo = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ALL, requires: [], default_dry_run: false,
  rate: { per_minute: 30 }, rollback: null, lock: 'undo', side_effect: 'memory.undo', exempt: 'rollback',
  notes: 'REVERSAO: nunca bloqueada por modo/prova — rollback tem de estar sempre disponivel' });
D.hv_write = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['bench'], requires: ['target_bound', 'proof_fresh'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 10 }, rollback: null,
  reversible: false, irreversible_reason: 'escrita crua via hv2ctl nao faz backup nem undo', lock: 'target',
  side_effect: 'memory.raw_write', crash_sensitive: true, notes: 'irreversivel: exige irreversible_ack' });
D.hv_poke = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['bench'], requires: ['target_bound', 'proof_fresh'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 10 }, rollback: null,
  reversible: false, irreversible_reason: 'alias de escrita crua, sem backup', lock: 'target',
  side_effect: 'memory.raw_write', crash_sensitive: true, notes: 'irreversivel: exige irreversible_ack' });
D.hv_restore = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['lab', 'bench'], requires: ['target_bound', 'proof_fresh', 'artifact_proof'],
  default_dry_run: true, dry_run_supported: true, rate: { per_target_per_minute: 10 }, rollback: 'hv_snap antes de restaurar',
  lock: 'target', side_effect: 'parts.restore', crash_sensitive: true, notes: "snapshot e' o estado anterior; restaura CFrame" });
D.hv_tick = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['lab', 'bench'], requires: ['target_bound'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 20 }, rollback: 'o jogo reescreve o CFrame no frame seguinte',
  reversible: true, lock: 'target', side_effect: 'target.tick', crash_sensitive: true });
D.hv_ui = def({ risk: 'mutate', capabilities: ['memory_write'], modes: ['lab', 'bench'], requires: ['target_bound'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 30 }, rollback: 'repetir o comando invertendo o valor',
  reversible: true, lock: 'target', side_effect: 'ui.state' });
D.hv_valid = def({ risk: 'read', capabilities: ['memory_write'], modes: ['lab', 'bench'], requires: ['target_bound'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 20 }, rollback: null, lock: 'target',
  notes: 'plant=true escreve controle positivo/negativo no alvo (riskOf muda para mutate)' });
D.hv_ts = def({ risk: 'read', capabilities: ['memory_write'], modes: ['lab', 'bench'], requires: ['target_bound'],
  default_dry_run: false, dry_run_supported: false, rate: { per_target_per_minute: 20 }, rollback: null, lock: 'target',
  notes: 'plant por padrao: escreve controle no alvo (riskOf muda para mutate)' });

// ---- place (Studio): muta o LUGAR, nao a memoria do cliente
D.hv_place_run = def({ risk: 'mutate', capabilities: ['place_run'], modes: ['lab', 'bench'], requires: ['listener_ready'],
  default_dry_run: true, dry_run_supported: true, rate: { per_listener_per_minute: 5 }, rollback: 'hv_place_clean',
  lock: 'listener', side_effect: 'place.script', crash_sensitive: false,
  notes: 'autora Script e roda o play; --clean remove o que criou' });
D.hv_ui_delta = def({ risk: 'mutate', capabilities: ['place_run'], modes: ['lab', 'bench'], requires: ['listener_ready'],
  default_dry_run: true, dry_run_supported: true, rate: { per_listener_per_minute: 5 }, rollback: 'hv_place_clean',
  lock: 'listener', side_effect: 'place.ui_delta' });
D.hv_place_clean = def({ risk: 'observe', capabilities: ['place_run'], modes: ALL, default_dry_run: false,
  rate: { per_listener_per_minute: 10 }, lock: 'listener', exempt: 'cleanup', side_effect: 'place.clean',
  notes: 'apply=false lista (observe); apply=true remove (mutate por riskOf)' });
D.hv_listener_restart = def({ risk: 'mutate', capabilities: ['listener'], modes: ALL, default_dry_run: false,
  dry_run_supported: false, rate: { per_minute: 6 }, lock: 'listener', exempt: 'operational_listener',
  side_effect: 'listener.restart', notes: 'operacao no NOSSO processo de listener, nao no alvo' });

// ---- inject: codigo no cliente
for (const t of ['hv_inject', 'hv_exec', 'hv_exec_file', 'hv_exec_url', 'hv_run', 'hv_test_run']) {
  D[t] = def({ risk: 'inject', capabilities: ['inject'], modes: ['bench'],
    requires: ['target_bound', 'proof_fresh', 'binary_hash'], default_dry_run: false, dry_run_supported: false,
    rate: { per_target_per_minute: 3 }, rollback: null, reversible: false,
    irreversible_reason: 'codigo arbitrario executou no alvo; nao ha' + ' snapshot do heap nem undo possivel',
    lock: 'target', side_effect: 'target.exec', crash_sensitive: true, notes: 'exige bench + irreversible_ack' });
}

// ---- release: build, deploy, manifesto, canon, verify com build
D.hv_build = def({ risk: 'release', capabilities: ['build'], modes: ['lab', 'bench'], default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 6 }, lock: 'build', side_effect: 'build.artifact' });
D.hv_canon = def({ risk: 'release', capabilities: ['build'], modes: ['lab', 'bench'], default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 4 }, lock: 'build', side_effect: 'suite.start' });
D.hv_verify = def({ risk: 'observe', capabilities: ['build'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 6 }, lock: 'build', notes: 'no_build=false roda build (riskOf muda para release)' });
D.hv_release = def({ risk: 'release', capabilities: ['manifest'], modes: ['lab', 'bench'],
  default_dry_run: false, dry_run_supported: false, rate: { per_minute: 6 }, lock: 'build', side_effect: 'release.note',
  notes: 'arvore limpa/HEAD publicado sao checados pela propria tool (RELEASE_TREE_SUJA)' });
D.hv_manifest = def({ risk: 'read', capabilities: ['manifest'], modes: ['lab', 'bench'], default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 30 }, lock: 'manifest', side_effect: 'manifest.deploy', notes: 'op=write/deploy muda para release (riskOf)' });
D.hv_fs = def({ risk: 'read', capabilities: ['fs', 'fs.write'], modes: ALL, default_dry_run: false, dry_run_supported: true,
  rate: { per_minute: 120 }, lock: 'fs', side_effect: 'fs.write',
  notes: 'op=write/delete mudam para mutate (riskOf); write tem dry-run NATIVO (plano) e allowlist; delete e irreversivel' });
D.hv_library = def({ risk: 'read', capabilities: ['fs', 'network.fetch'], modes: ALL, default_dry_run: false, dry_run_supported: true,
  rate: { per_minute: 60 }, lock: 'fs', side_effect: 'fs.library', requires: [],
  notes: 'op=fetch/autoload/remove mudam para mutate (riskOf); fetch exige host na allowlist e tem dry-run de plano' });

// ---- policy admin
D.hv_policy = def({ risk: 'read', capabilities: ['policy_read'], modes: ALL, default_dry_run: false, dry_run_supported: true,
  rate: { per_minute: 120 }, notes: 'op=quarantine_release muda para mutate (riskOf); em lab devolve plano, em bench executa' });

// ---- E3: experimento, bench gate e superficie
D.hv_experiment = def({ risk: 'read', capabilities: ['experiment'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 60 }, lock: null, notes: 'orquestrador: create/plan/status/abort sao metadado; op=run dispara a politica REAL da primitiva (que decide modo/risco/lock)' });
D.hv_bench_gate = def({ risk: 'observe', capabilities: ['observe'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 60 }, lock: null, notes: 'captura read-only + gate pre/post; nao toca o alvo' });
D.hv_surface = def({ risk: 'read', capabilities: ['memory_read'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 120 }, lock: null, notes: 'VirtualQueryEx + modulos + mitigacoes; read-only (nenhuma escrita no alvo)' });

// ---- E4: bancada (alvo DESCARTAVEL; nenhuma escrita no cliente)
D.hv_bench_target = def({ risk: 'mutate', capabilities: ['bench_target'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 30 }, lock: null, side_effect: null,
  notes: 'ciclo de vida do alvo de bancada (create/start/inspect/stop/cleanup/list); opera NOSSO processo descartavel — nunca o cliente' });
D.hv_bench_scenario = def({ risk: 'read', capabilities: ['observe'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 60 }, notes: 'descreve/valida cenarios deterministicos (metadado; nao toca o alvo)' });
D.hv_bench_run = def({ risk: 'read', capabilities: ['bench_target'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 20 }, lock: null,
  notes: 'ORQUESTRADOR (padrao hv_experiment): a decisao REAL roda dentro como hv_bench_exec (mutate) com lock do alvo de bancada; cenarios executam SO em kind=bench' });
D.hv_bench_exec = def({ risk: 'mutate', capabilities: ['bench_target'], modes: ['bench'],
  requires: ['target_bound', 'proof_fresh', 'binary_hash'], default_dry_run: false, dry_run_supported: false,
  rate: { per_target_per_minute: 10 }, rollback: 'cenario declara (undo por token quando reversivel)', reversible: true,
  lock: 'target', side_effect: 'bench.run', crash_sensitive: true,
  notes: 'EXECUCAO de cenario na bancada (interna; disparada por hv_bench_run) — nunca no cliente; decisao real desta tool e a que adquire o lock' });
D.hv_bench_report = def({ risk: 'read', capabilities: ['observe'], modes: ALL, default_dry_run: false, dry_run_supported: false,
  rate: { per_minute: 60 }, notes: 'relatorio baseado em evidencia da corrida de bancada (nunca passed sem undo verificado)' });

// riskOf(): risco EFETIVO por args (o mesmo tool pode ser read ou mutate)
function riskOf(tool, args) {
  const a = args || {};
  const d = D[tool];
  if (!d) return null;
  switch (tool) {
    case 'hv_valid': return a.plant === true ? 'mutate' : 'read';
    case 'hv_ts': return a.plant === false ? 'read' : 'mutate';
    case 'hv_offsets': return (a.op === 'record' || a.op === 'refute') ? 'mutate' : 'read';
    case 'hv_route_ledger': return a.op === 'refute' ? 'mutate' : 'read';
    case 'hv_place_clean': return a.apply === true ? 'mutate' : 'observe';
    case 'hv_listener': return (a.op === 'start' || a.op === 'stop' || a.op === 'restart') ? 'mutate' : 'observe';
    case 'hv_manifest': return (a.op === 'write' || a.op === 'deploy') ? 'release' : 'read';
    case 'hv_verify': return a.no_build === false ? 'release' : 'observe';
    case 'hv_fs': return (a.op === 'write' || a.op === 'delete') ? 'mutate' : 'read';
    case 'hv_library': return (a.op === 'fetch' || a.op === 'autoload' || a.op === 'remove') ? 'mutate' : 'read';
    case 'hv_policy': return a.op === 'quarantine_release' ? 'mutate' : 'read';
    default: return d.risk;
  }
}

// ---------------------------------------------------------------- quarentena 1-strike
function readLines(file) {
  try { return fs.readFileSync(file, 'utf8').split(/\r?\n/).filter(Boolean).map((l) => { try { return JSON.parse(l); } catch (e) { return null; } }).filter(Boolean); }
  catch (e) { return []; }
}
function appendJsonl(file, rec) {
  try { fs.mkdirSync(path.dirname(file), { recursive: true }); fs.appendFileSync(file, JSON.stringify(rec) + '\n'); return true; }
  catch (e) { return false; }
}

const QUAR_TTL_MS = 24 * 3600 * 1000;      // quarentena vale 24 h
const ASSOC_WINDOW_MS = 60 * 60 * 1000;    // tentativa ate' 60 min antes do crash = associacao temporal

function quarantineState() {
  const recs = readLines(QUAR_FILE);
  const by = new Map();
  for (const r of recs) {
    if (!r.attempt_id) continue;
    by.set(r.attempt_id, r);
  }
  const out = [];
  for (const [id, r] of by) {
    const active = r.kind === 'quarantine' && (Date.now() - Date.parse(r.ts)) <= QUAR_TTL_MS;
    out.push(Object.assign({}, r, { active }));
  }
  return out.sort((a, b) => (a.ts < b.ts ? 1 : -1));
}

// activeQuarantine(tool, target_id) -> registro ativo que casa a primitiva/alvo
function activeQuarantine(tool, targetId) {
  return quarantineState().find((q) => q.active
    && (!q.tool || q.tool === tool)
    && (!q.target_id || !targetId || q.target_id === targetId)) || null;
}

// associate(crash) — ASSOCIACAO DETERMINISTICA (E3 #5), nesta ordem:
//   1. attempt ativo no instante do crash;  2. experimento ativo;  3. lock target:<id> ativo;
//   4. request_id correlacionado;           5. temporal (fallback, CONFIANCA BAIXA).
// Contexto ativo -> association "context"/confidence "high". Temporal -> "temporal"/"low".
// Mais de um candidato no mesmo nivel -> ambiguous:true e NENHUMA quarentena (nada de escolher no chute).
function quarantineRecord(fields) {
  const rec = Object.assign({
    kind: 'quarantine', attempt_id: null, experiment_id: null, tool: null, target_id: null, route_id: null,
    crash_id: null, bugcheck: null, mechanism: null, association: null, confidence: null, delta_ms: null,
    evidence: null, candidates: null, requires_review: false, ts: new Date().toISOString(),
    reason: 'bugcheck associado a tentativa/experimento', note: 'associacao NAO e atribuicao de causa; liberar exige justificativa',
  }, fields || {});
  appendJsonl(QUAR_FILE, rec);
  return rec;
}

function associate(opts) {
  const o = opts || {};
  const crashTs = Number(o.crash_ts) || Date.now();
  const targetId = o.target_id || null;
  const crash = { crash_id: o.crash_id || null, bugcheck: o.bugcheck || null, evidence: o.evidence || null };
  let EX = null;
  try { EX = require('./experiment.js'); } catch (e) { EX = null; }
  const folded = EX ? EX.fold() : { atts: new Map(), exps: new Map() };
  const atts = [...folded.atts.values()];
  const exps = [...folded.exps.values()];
  // match EXATO do alvo: com targetId conhecido, tentativa de outro alvo (ou sem alvo) NAO entra
  const matchesTarget = (tid) => !targetId || tid === targetId;

  const ambiguous = (mechanism, cands) => {
    const rec = { kind: 'crash_association', ambiguous: true, mechanism, crash_id: crash.crash_id, bugcheck: crash.bugcheck,
      target_id: targetId, candidates: cands, ts: new Date().toISOString(),
      note: 'mais de um candidato no mesmo nivel: quarentena NAO aplicada (sem escolha arbitraria)' };
    appendJsonl(QUAR_FILE, rec);
    return { ok: true, associated: false, ambiguous: true, mechanism, quarantine: null,
      reason: 'ambiguo: ' + cands.length + ' candidatos por ' + mechanism + ' — quarentena nao aplicada', candidates: cands };
  };
  const byContext = (mechanism, f) => {
    const rec = quarantineRecord(Object.assign({ mechanism, association: 'context', confidence: 'high' }, crash, f));
    return { ok: true, associated: true, ambiguous: false, mechanism, association: 'context', confidence: 'high',
      quarantine: rec, reason: 'contexto ativo (' + mechanism + ')' };
  };

  // 1. attempt ativo no instante do crash
  const liveAtts = atts.filter((a) => a.status === 'running' && Number(a.started_ts) <= crashTs && matchesTarget(a.target_id));
  if (liveAtts.length > 1) return ambiguous('attempt', liveAtts.map((a) => ({ attempt_id: a.attempt_id, experiment_id: a.experiment_id, tool: a.tool, started_at: a.started_at })));
  if (liveAtts.length === 1) {
    const a = liveAtts[0];
    return byContext('attempt', { attempt_id: a.attempt_id, experiment_id: a.experiment_id, tool: a.tool,
      target_id: a.target_id, delta_ms: crashTs - Number(a.started_ts) });
  }
  // 2. experimento ativo
  const liveExps = exps.filter((e) => e.status === 'running' && matchesTarget(e.target_id));
  if (liveExps.length > 1) return ambiguous('experiment', liveExps.map((e) => ({ experiment_id: e.experiment_id, name: e.name, risk: e.risk })));
  if (liveExps.length === 1) {
    const e = liveExps[0];
    return byContext('experiment', { experiment_id: e.experiment_id, tool: e.primitive || null, target_id: e.target_id });
  }
  // 3. lock target:<id> ativo
  if (targetId) {
    const lock = LK.list().locks.find((l) => l.resource === 'target:' + targetId && l.state !== 'stale');
    if (lock) return byContext('lock', { target_id: targetId, lock_owner: lock.owner, lock_resource: lock.resource,
      attempt_id: /^att_/.test(String(lock.owner)) ? lock.owner : null });
  }
  // 4. request_id correlacionado
  if (o.request_id) {
    const a = atts.find((x) => x.request_id === o.request_id || x.attempt_id === o.request_id);
    if (a) return byContext('request_id', { attempt_id: a.attempt_id, experiment_id: a.experiment_id, tool: a.tool, request_id: o.request_id });
  }
  // 5. temporal (fallback): marca LOW e exige revisao; ambiguidade nao gera quarentena
  const L = require('./ledger.js');
  const cands = L.readAll().filter((r) => (r.kind === 'side_effect' || r.kind === 'attempt')
    && Number(r.ts) <= crashTs && Number(r.ts) >= crashTs - ASSOC_WINDOW_MS && matchesTarget(r.target_id));
  if (!cands.length) {
    return { ok: true, associated: false, ambiguous: false, mechanism: 'none', quarantine: null,
      reason: 'nenhuma tentativa registrada na janela de ' + Math.round(ASSOC_WINDOW_MS / 60000) + ' min antes do crash',
      crash_ts: new Date(crashTs).toISOString() };
  }
  const distinct = [...new Set(cands.map((r) => r.attempt_id || ('ts:' + r.ts)))];
  if (distinct.length > 1) {
    return ambiguous('temporal', cands.slice(-6).map((r) => ({ attempt_id: r.attempt_id || null, tool: r.tool || null, ts: r.ts })));
  }
  const last = cands.reduce((a, b) => (Number(a.ts) >= Number(b.ts) ? a : b));
  if (activeQuarantine(last.tool, last.target_id)) {
    return { ok: true, associated: false, ambiguous: false, mechanism: 'temporal', reason: 'ja existe quarentena ativa para ' + last.tool, attempt_id: last.attempt_id };
  }
  const rec = quarantineRecord(Object.assign({ mechanism: 'temporal', association: 'temporal', confidence: 'low', requires_review: true,
    attempt_id: last.attempt_id || null, tool: last.tool || null, target_id: last.target_id || null,
    route_id: last.route_id || null, delta_ms: crashTs - Number(last.ts) }, crash));
  return { ok: true, associated: true, ambiguous: false, mechanism: 'temporal', association: 'temporal', confidence: 'low',
    requires_review: true, quarantine: rec, reason: 'fallback temporal: tentativa ate ' + Math.round(ASSOC_WINDOW_MS / 60000) + ' min antes do crash' };
}

function releaseQuarantine(attemptId, justification, by) {
  if (!attemptId) return { ok: false, code: 'ATTEMPT_ID_OBRIGATORIO' };
  if (!justification || String(justification).trim().length < 10) {
    return { ok: false, code: 'JUSTIFICATIVA_OBRIGATORIA', hint: 'minimo 10 caracteres explicando a investigacao' };
  }
  const cur = quarantineState().find((q) => q.attempt_id === attemptId && q.active);
  if (!cur) return { ok: false, code: 'QUARENTENA_NAO_ATIVA', attempt_id: attemptId };
  const rec = { kind: 'release', attempt_id: attemptId, tool: cur.tool, target_id: cur.target_id,
    justification: String(justification).slice(0, 400), by: by || 'operador', ts: new Date().toISOString() };
  appendJsonl(QUAR_FILE, rec);
  return { ok: true, released: attemptId, justification: rec.justification };
}

// ---------------------------------------------------------------- rate limit
const MEM_RATE = new Map();   // risk read/observe: janela em memoria (sem I/O por leitura)
function rateKey(tool, risk, targetId, args) {
  if (risk === 'mutate' || risk === 'inject') return 'target:' + (targetId || 'sem-alvo');
  if (tool === 'hv_place_run' || tool === 'hv_ui_delta') return 'listener';
  return null;
}
function limitOf(decl, risk) {
  if (decl.rate) return decl.rate;
  if (risk === 'read') return { per_minute: 600 };
  if (risk === 'observe') return { per_minute: 120 };
  if (risk === 'release') return { per_minute: 6 };
  return { per_minute: 20 };
}
function windowMsOf(limit) { return Number(limit.window_ms) || 60000; }
function maxOf(limit) {
  return Number(limit.per_target_per_minute || limit.per_listener_per_minute || limit.per_minute || 20);
}

// checkRate(tool, risk, targetId, decl, opts) -> null | {error_code, retry_after_ms, limit, window_ms, used}
// Mutante/inject usa ARQUIVO + lock curto (cross-process). Leitura usa memoria (barato).
function checkRate(tool, risk, targetId, decl, opts) {
  const o = opts || {};
  const limit = limitOf(decl, risk);
  const win = windowMsOf(limit);
  const max = maxOf(limit);
  const now = Date.now();
  const key = (risk === 'mutate' || risk === 'inject' || risk === 'release') ? (rateKey(tool, risk, targetId) || 'global') : null;
  const denyRl = (info) => {
    TEL.emit('rate_limit', Object.assign({ tool, risk, target_id: targetId || null, limit: max, window_ms: win }, info));
    return Object.assign({ error_code: 'POLICY_RATE_LIMITED', limit: max, window_ms: win }, info);
  };
  if (key === null) {
    const k = tool;
    const arr = (MEM_RATE.get(k) || []).filter((t) => now - t < win);
    if (arr.length >= max) return denyRl({ retry_after_ms: Math.max(1, win - (now - arr[0])), used: arr.length });
    arr.push(now); MEM_RATE.set(k, arr);
    return null;
  }
  // store compartilhado (arquivo) sob lock curto
  const got = LK.acquire('ratelimit', { owner: o.owner || ('rl-' + process.pid), ttl_ms: 5000, wait_ms: 1500 });
  if (!got.ok) return denyRl({ retry_after_ms: Math.max(1, got.remaining_ms || 200), used: null, motivo: 'ratelimit lock ocupado' });
  try {
    let store = {};
    try { store = JSON.parse(fs.readFileSync(RATE_FILE, 'utf8')); } catch (e) { store = {}; }
    const k = tool + '|' + key;
    const arr = (store[k] || []).filter((t) => now - t < win);
    if (arr.length >= max) return denyRl({ retry_after_ms: Math.max(1, win - (now - arr[0])), used: arr.length });
    arr.push(now);
    store[k] = arr;
    // limpeza: nao deixa o arquivo crescer sem limite
    for (const kk of Object.keys(store)) {
      store[kk] = (store[kk] || []).filter((t) => now - t < Math.max(win, 3600000));
      if (!store[kk].length) delete store[kk];
    }
    fs.mkdirSync(path.dirname(RATE_FILE), { recursive: true });
    fs.writeFileSync(RATE_FILE, JSON.stringify(store));
    return null;
  } finally {
    LK.release('ratelimit', o.owner || ('rl-' + process.pid));
  }
}

// ---------------------------------------------------------------- bugcheck recente (cache 30 s)
let BC_CACHE = { at: 0, value: null };
async function recentBugcheck(opts) {
  const o = opts || {};
  if (o.injected) return o.injected;
  if (BC_CACHE.value && Date.now() - BC_CACHE.at < 30000) return BC_CACHE.value;
  try {
    const b = await SEC.collectBugchecks(Date.now(), SEC.RECENT_BUGCHECK_MS);
    BC_CACHE = { at: Date.now(), value: { ok: b.ok, n_recent: b.n_recent, latest_age_ms: b.latest_age_ms, latest: b.latest, error: b.error || null } };
  } catch (e) {
    BC_CACHE = { at: Date.now(), value: { ok: false, error: String((e && e.message) || e).slice(0, 120) } };
  }
  return BC_CACHE.value;
}

// ---------------------------------------------------------------- decisao
function declOf(tool) {
  const d = D[tool];
  if (!d) return null;
  const risk = d.risk;
  return Object.assign({ tool }, d, { risk });
}

function describeAll() {
  return Object.keys(D).sort().map((t) => {
    const d = D[t];
    return {
      tool: t, risk: d.risk, capabilities: d.capabilities, requires: d.requires, modes: d.modes,
      default_dry_run: d.default_dry_run, dry_run_supported: d.dry_run_supported,
      rate_limit: d.rate, rollback: d.rollback, reversible: d.reversible, irreversible_reason: d.irreversible_reason,
      lock: d.lock, side_effect: d.side_effect, crash_sensitive: d.crash_sensitive, exempt: d.exempt, notes: d.notes,
    };
  });
}

function deny(base, code, extra) {
  return Object.assign({}, base, { decision: base.decision || 'deny', denial_code: code }, extra || {});
}

// ---------------------------------------------------------------- decision token (E3 #10)
// Reduz o gap entre explain e execucao: o explain emite um token CURTO (30 s) que carrega o hash do
// contexto (tool, target_id, modo, args normalizados, risk, policy_version). A execucao revalida; se o
// contexto mudou, POLICY_DECISION_STALE. O token NAO substitui a decisao final nem dispensa prova/lock/
// backup/confirm — ele só prova que o plano explicado é o plano executado.
const TOKEN_TTL_MS = 30 * 1000;
const TOKEN_DROP = new Set(['decision_token', 'mode', 'run_mode', 'target_id', 'target_touched', 'confirm', 'irreversible_ack']);
function canonArgs(args) {
  const a = args || {};
  const out = {};
  for (const k of Object.keys(a).sort()) {
    if (TOKEN_DROP.has(k)) continue;
    const v = a[k];
    if (v === undefined) continue;
    if (typeof v === 'string' && v.length > 256) out[k] = 'sha256:' + crypto.createHash('sha256').update(v).digest('hex');
    else if (v && typeof v === 'object') out[k] = JSON.parse(JSON.stringify(v));
    else out[k] = v;
  }
  return out;
}
function contextHash(o) {
  const x = o || {};
  return crypto.createHash('sha256').update([POLICY_VERSION, x.tool || '', x.target_id || '-', x.mode || '-', x.risk || '-',
    JSON.stringify(canonArgs(x.args))].join('|')).digest('hex');
}
function issueDecisionToken(o) {
  const x = o || {};
  const iat = Date.now();
  const ttl = Number.isFinite(x.ttl_ms) ? Number(x.ttl_ms) : TOKEN_TTL_MS;   // ttl_ms so' para teste/ops
  const exp = iat + ttl;
  const payload = { t: x.tool, g: x.target_id || null, m: x.mode || null, r: x.risk || null,
    h: contextHash(x), iat, exp, nonce: crypto.randomBytes(4).toString('hex') };
  const body = Buffer.from(JSON.stringify(payload)).toString('base64url');
  const sig = crypto.createHmac('sha256', TG.proofKey().key).update(body).digest('base64url');
  return { decision_token: body + '.' + sig, context_hash: payload.h, ttl_ms: TOKEN_TTL_MS,
    issued_at: new Date(iat).toISOString(), expires_at: new Date(exp).toISOString() };
}
function verifyDecisionToken(token, o) {
  const x = o || {};
  const t = String(token || '');
  const parts = t.split('.');
  if (parts.length !== 2) return { ok: false, code: 'POLICY_DECISION_TOKEN_INVALIDO', detail: 'formato invalido' };
  let payload = null;
  try { payload = JSON.parse(Buffer.from(parts[0], 'base64url').toString('utf8')); }
  catch (e) { return { ok: false, code: 'POLICY_DECISION_TOKEN_INVALIDO', detail: 'payload ilegivel' }; }
  const want = crypto.createHmac('sha256', TG.proofKey().key).update(parts[0]).digest('base64url');
  const got = parts[1];
  const sigOk = want.length === got.length && crypto.timingSafeEqual(Buffer.from(want), Buffer.from(got));
  if (!sigOk) return { ok: false, code: 'POLICY_DECISION_TOKEN_INVALIDO', detail: 'assinatura nao confere' };
  if (!Number.isFinite(payload.exp) || Date.now() > payload.exp) {
    return { ok: false, code: 'POLICY_DECISION_STALE', detail: 'token expirado', token: { iat: payload.iat, exp: payload.exp } };
  }
  const h = contextHash(x);
  if (h !== payload.h || payload.t !== x.tool || (payload.g || null) !== (x.target_id || null) || (payload.m || null) !== (x.mode || null)) {
    return { ok: false, code: 'POLICY_DECISION_STALE', detail: 'contexto mudou desde o explain (tool/target/modo/args)',
      token_hash: payload.h, context_hash: h, token_tool: payload.t, token_target: payload.g, token_mode: payload.m };
  }
  return { ok: true, iat: payload.iat, exp: payload.exp, h: payload.h };
}

// Plano (dry-run): usada para NAO negar um plano por precondicao de execucao — o plano
// REPORTA o bloqueio (plan_blockers); so' a execucao real e' negada.
function dryRunIntent(decl, risk, args, mode) {
  const mutating = (risk === 'mutate' || risk === 'inject' || risk === 'driver');
  if (!mutating || decl.exempt) return false;
  const ex = args.dry_run;
  if (decl.dry_run_supported) {
    if (ex === true) return true;
    if (ex === false) return false;
    return !!decl.default_dry_run || mode === 'lab';
  }
  return ex === true;
}

// decide(ctx) — ctx: {tool, args, mode, target, proof, request_id, simulate, injected:{bugcheck,binary,proof_age_ms,executor}}
// Retorna a decisao COMPLETA (nunca lanca por politica).
async function decide(ctx) {
  const c = ctx || {};
  const tool = String(c.tool || '');
  const args = c.args || {};
  const d = D[tool];
  const audit_ref = 'evt_' + crypto.createHash('sha1').update(tool + '|' + (c.request_id || '') + '|' + Date.now() + '|' + Math.random()).digest('hex').slice(0, 12);
  const rm = resolveMode(c);
  const target = c.target || null;
  const base = {
    policy_version: POLICY_VERSION, tool, risk: d ? (riskOf(tool, args) || d.risk) : null,
    mode: rm.mode, mode_source: rm.source, target_id: (target && target.target_id) || null,
    target_kind: target ? String(target.kind || 'production') : null,
    required_actions: [], denial_code: null, audit_ref, request_id: c.request_id || null,
    capabilities: d ? d.capabilities : [], requires: d ? d.requires : [],
    dry_run: null, target_touched: false, lock: null, attempt_id: null, simulate: !!c.simulate,
  };
  if (!d) return deny(base, 'POLICY_TOOL_DESCONHECIDA', { reason: 'tool sem declaracao de politica', exit: 5 });
  const risk = base.risk;
  const caps = capabilitiesFor(rm.mode);

  // 1. modo declarado?
  if (!rm.mode) return deny(base, 'POLICY_MODE_INVALIDO', { reason: 'modo "' + rm.invalid + '" nao existe (lab|bench|production)', aceitos: MODES });
  // 2. modo permitido para a tool? (rollback tem passe livre: reverter nunca pode ser bloqueado por modo)
  if (!d.modes.includes(rm.mode) && d.exempt !== 'rollback') {
    return deny(base, 'POLICY_MODE_FORBIDDEN', { reason: 'risk=' + risk + ' nao roda no modo ' + rm.mode, modes: d.modes, exemption: d.exempt });
  }
  // 3. capability
  const missing = d.capabilities.filter((x) => !caps.has(x));
  if (missing.length && d.exempt !== 'rollback') {
    return deny(base, 'POLICY_CAPABILITY_MISSING', { reason: 'capability nao concedida neste modo/sessao', missing,
      granted: [...caps].sort(), revoke_hint: 'policy.config.json {revoke:{...}} ou sessao {revoke:{...}}' });
  }
  // 3b. allowlist de HOST (fetch/exec_url): nenhum download de host fora da lista, nem de host interno
  const wantsHost = d.requires.includes('host_allowlist') || (tool === 'hv_library' && args.op === 'fetch') || tool === 'hv_exec_url';
  if (wantsHost) {
    if (!args.url) return deny(base, 'POLICY_HOST_INVALIDO', { reason: 'fetch sem url' });
    const h = hostAllowed(args.url);
    base.host = { host: h.host, allowed: !!h.ok, allowlist: h.allowlist || null };
    if (!h.ok) return deny(base, h.code, { reason: 'host nao permitido', host: h.host, allowlist: h.allowlist || null, url: String(args.url).slice(0, 200) });
  }
  // 3c. decision token (E3 #10): vincula o explain a ESTA execucao. Nao substitui decisao/lock/prova/backup.
  if (args.decision_token) {
    const v = verifyDecisionToken(args.decision_token, { tool, target_id: target && target.target_id, mode: rm.mode, risk, args });
    if (!v.ok) return deny(base, v.code, { reason: v.detail, token: v.token || null, token_hash: v.token_hash || null,
      context_hash: v.context_hash || null, destrava: 'refazer hv_policy op=explain e usar o token novo (TTL 30 s)' });
    base.decision_token = { verified: true, issued_at: v.iat, expires_at: v.exp, context_hash: v.h };
  }
  // 4. rollback/reversao declarados quando ha mutacao
  if ((risk === 'mutate' || risk === 'inject') && d.reversible === false && !d.irreversible_reason) {
    return deny(base, 'POLICY_IRREVERSIBLE_UNDECLARED', { reason: 'tool irreversivel sem irreversible_reason declarado (defeito de contrato)' });
  }
  // 5. target bound
  if (d.requires.includes('target_bound')) {
    if (!target || !target.target_id) return deny(base, 'POLICY_TARGET_NOT_BOUND', { reason: (target && target.why) || 'nenhum alvo com identidade completa' });
    if (args.target_id && args.target_id !== target.target_id) {
      return deny(base, 'POLICY_TARGET_MISMATCH', { reason: 'target_id do argumento != alvo resolvido', requested: args.target_id, current: target.target_id });
    }
  }
  // 5b. listener pronto (place_run/ui_delta dependem do listener; sem ele o POST morre e events=0)
  if (d.requires.includes('listener_ready')) {
    let ready = null, why = null, S = null;
    if (c.injected && c.injected.listener_ready !== undefined) ready = !!c.injected.listener_ready;
    else {
      try {
        S = require('./studio.js');
        const h = await S.listenerHealth();
        ready = !!h.ok; why = h.ok ? null : (h.health && h.health.error) || 'listener morto';
      } catch (e) { ready = null; why = String((e && e.message) || e); }
    }
    const planOnly = dryRunIntent(d, risk, args, rm.mode);
    if (ready === false) {
      if (planOnly) {
        // plano: reporta o bloqueio em vez de negar (nada seria executado de qualquer forma)
        base.plan_blockers = (base.plan_blockers || []).concat(['POLICY_LISTENER_MORTO']);
        base.listener = { ready: false, detail: why, destrava: 'hv_listener op=start' };
      } else {
        // execucao real: a negacao carrega o MESMO diagnostico do tool (dead_for_ms/restart), senao o
        // operador perde a informacao so' porque a politica barrou antes.
        let lst = { state: 'dead', detail: why };
        try {
          const li = S && S.listenerInfo ? S.listenerInfo() : null;
          if (li) {
            const dead = li.life && !li.life.alive
              ? Math.max(0, Date.now() - Math.max(li.log && li.log.mtime ? Date.parse(li.log.mtime) : 0, li.life.started_ts || 0))
              : null;
            lst = { state: 'dead', port: li.port, dead_for_ms: dead, restart_allowed: true, restart_command: 'hv_listener --restart' };
          }
        } catch (e2) { /* mantem o diagnostico minimo */ }
        return deny(base, 'POLICY_LISTENER_MORTO', { reason: 'listener necessario e nao esta respondendo', detail: why,
          listener: lst, destrava: 'hv_listener op=start ou hv_listener_restart' });
      }
    } else if (ready === null && !planOnly) {
      return deny(base, 'POLICY_LISTENER_NAO_MEDIDO', { reason: 'nao foi possivel medir o listener', detail: why });
    }
  }
  // 6. prova fresca
  if (d.requires.includes('proof_fresh')) {
    const age = Number.isFinite(c.injected && c.injected.proof_age_ms) ? c.injected.proof_age_ms
      : (c.proof && Number.isFinite(Number(c.proof.age_ms)) ? Number(c.proof.age_ms) : null);
    const maxAge = Number.isFinite(c.proof_max_age_ms) ? c.proof_max_age_ms : 5000;
    if (age === null) return deny(base, 'POLICY_PROOF_STALE', { reason: 'sem prova medida para este alvo', age_ms: null, max_age_ms: maxAge });
    if (age > maxAge) return deny(base, 'POLICY_PROOF_STALE', { reason: 'prova mais velha que o aceito para mutacao', age_ms: age, max_age_ms: maxAge });
  }
  // 7. hash do binario (rehash recente, nao cache de leitura)
  if (d.requires.includes('binary_hash')) {
    let fresh = null;
    if (c.injected && c.injected.binary) fresh = c.injected.binary;
    else if (target && target.exe_path) {
      try { fresh = TG.exeSha256Fresh(target.exe_path, { max_age_ms: 60000 }); } catch (e) { fresh = { value: null, why: String((e && e.message) || e) }; }
    }
    const want = target && target.components ? target.components.exe_sha256 : null;
    if (!fresh || !fresh.value) return deny(base, 'POLICY_BINARY_HASH_MISMATCH', { reason: 'nao foi possivel recalcular o sha256 do binario', got: fresh && fresh.value, want });
    base.binary = { sha256: fresh.value, source: fresh.source, age_ms: fresh.age_ms, rehashed: !!fresh.rehashed };
    TEL.emit('binary_hash', { tool, mode: rm.mode, ok: !want || fresh.value === want, got: fresh.value, want,
      source: fresh.source, rehashed: !!fresh.rehashed, audit_ref });
    if (want && fresh.value !== want) return deny(base, 'POLICY_BINARY_HASH_MISMATCH', { reason: 'binario do alvo mudou desde a prova', got: fresh.value, want, hash_source: fresh.source });
  }
  // 8. crash recente / quarentena (so' para tool crash-sensitive)
  if (d.crash_sensitive) {
    const bc = await recentBugcheck({ injected: c.injected && c.injected.bugcheck });
    if (!bc.ok && bc.error) {
      return deny(base, 'POLICY_CRASH_EVIDENCE_UNREADABLE', { reason: 'log de bugcheck ilegivel: sem evidencia nao ha permissao', error: bc.error });
    }
    if (Number.isFinite(bc.latest_age_ms) && bc.latest_age_ms <= SEC.BLOCK_BUGCHECK_MS) {
      TEL.emit('crash_quarantine', { action: 'deny', tool, reason: 'bugcheck_recente', age_ms: bc.latest_age_ms, code: bc.latest ? bc.latest.code : null, audit_ref });
      return deny(base, 'POLICY_CRASH_RECENT', { reason: 'bugcheck ha' + ' ' + Math.round(bc.latest_age_ms / 1000) + ' s (limite ' + Math.round(SEC.BLOCK_BUGCHECK_MS / 1000) + ' s)', age_ms: bc.latest_age_ms, bugcheck: bc.latest ? bc.latest.code : null });
    }
    const q = activeQuarantine(tool, base.target_id);
    if (q) {
      TEL.emit('crash_quarantine', { action: 'deny', tool, reason: 'quarentena_ativa', attempt_id: q.attempt_id, bugcheck: q.bugcheck, audit_ref });
      return deny(base, 'POLICY_CRASH_RECENT', { reason: 'primitiva em QUARENTENA por crash associado', quarantined: true, attempt_id: q.attempt_id, quarantine_ts: q.ts, bugcheck: q.bugcheck, release_hint: 'hv_policy op=quarantine_release {attempt_id, justification}' });
    }
  }
  // 9. suite/build em voo: lock 'build' (duro) + registro de active_runs + compiladores no tasklist.
  // Deteccao incerta NAO vira permissao: inject/driver negam (POLICY_SUITE_DETECTION_UNCERTAIN); mutate leva warning.
  if (risk === 'mutate' || risk === 'inject' || risk === 'release' || risk === 'driver') {
    const buildLock = LK.read(LK.fileOf('build'));
    if (buildLock && Number(buildLock.expires_ts) > Date.now() && LK.pidAlive(buildLock.pid)) {
      return deny(base, 'POLICY_SUITE_IN_FLIGHT', { reason: 'lock build ativo: build/suite em voo', holder: buildLock.owner,
        resource: 'build', remaining_ms: Math.max(0, Number(buildLock.expires_ts) - Date.now()) });
    }
    let det = c.injected && c.injected.suites;
    if (!det) {
      try { det = AR.detect({ rows: c.tasklist_rows || [] }); }
      catch (e) { det = { detection: 'partial', n_active: null, active: [], compilers: [], error: String((e && e.message) || e).slice(0, 120) }; }
    }
    const nRuns = Number(det && det.n_active);
    const compilers = (det && det.compilers) || [];
    if ((Number.isFinite(nRuns) && nRuns > 0) || compilers.length > 0) {
      const first = (det.active || [])[0] || null;
      return deny(base, 'POLICY_SUITE_IN_FLIGHT', {
        reason: nRuns > 0 ? 'execucao ativa registrada (build/test/experiment)' : 'processo compilador ativo no tasklist (build manual)',
        run_id: first ? first.run_id : null, pid: first ? first.pid : (compilers[0] ? compilers[0].pid : null),
        command: first ? first.command : (compilers.map((c2) => c2.image).join(',') || null),
        remaining_ms: first ? first.remaining_ms : null, runs: det.active || [], compilers, detection: det.detection });
    }
    const uncertain = !det || det.detection === 'partial' || !Number.isFinite(nRuns);
    if (uncertain) {
      if (risk === 'inject' || risk === 'driver') {
        return deny(base, 'POLICY_SUITE_DETECTION_UNCERTAIN', { reason: 'nao foi possivel medir build/suite em voo com confianca',
          detection: det ? det.detection : 'unavailable', sources: det && det.sources ? det.sources : null });
      }
      base.warnings = (base.warnings || []).concat(['suite_detection_partial']);
    }
  }
  // 10. dry-run SO' para mutacao de verdade (mutate/inject/driver). read/observe/release nao tem dry-run.
  const mutating = (risk === 'mutate' || risk === 'inject' || risk === 'driver');
  const explicitDry = args.dry_run;
  let effDry = null;
  if (!mutating) {
    effDry = false;
  } else if (d.exempt) {
    effDry = false;
  } else if (d.dry_run_supported) {
    if (explicitDry === true) effDry = true;
    else if (explicitDry === false) {
      if (!d.modes.includes(rm.mode) || rm.mode === 'lab') return deny(base, 'POLICY_DRY_RUN_REQUIRED', { reason: 'modo ' + rm.mode + ' exige dry_run=true para mutacao', mode: rm.mode });
      effDry = false;
    } else effDry = d.default_dry_run || rm.mode === 'lab';
  } else {
    if (explicitDry === true) {
      // tool sem dry-run nativo, mas o chamador pediu PLANO: devolve o plano estatico (nada executa)
      effDry = true;
    } else {
      effDry = false;
      if (rm.mode === 'lab') return deny(base, 'POLICY_DRY_RUN_REQUIRED', { reason: 'tool sem suporte a dry-run e o modo lab exige dry-run', dry_run_supported: false });
    }
  }
  // 11. aprovacao de irreversibilidade (isento operacional/rollback nao pede ack)
  if (!d.exempt && (risk === 'inject' || (risk === 'mutate' && d.reversible === false))) {
    if (args.irreversible_ack !== true) {
      return Object.assign({}, base, { decision: 'require_approval', denial_code: 'POLICY_APPROVAL_REQUIRED',
        reason: 'acao irreversivel sem irreversible_ack=true', required_actions: ['irreversible_ack'], irreversible_reason: d.irreversible_reason });
    }
  }
  // 12. backup/undo exigidos (o executor confirma na hora; aqui e' contrato)
  if (d.requires.includes('backup')) base.required_actions.push('backup');
  if (d.requires.includes('undo_token')) base.required_actions.push('undo_token');
  if (d.requires.includes('artifact_proof')) base.required_actions.push('artifact_proof');

  // 13. plano (dry-run) NAO pega lock nem consome rate de execucao
  if (effDry) {
    base.decision = 'dry_run';
    base.dry_run = true;
    base.reason = 'modo ' + rm.mode + ' + default_dry_run=' + d.default_dry_run + ': valida tudo sem tocar o alvo';
    base.required_actions = base.required_actions.concat(['backup (no execute)', 'undo_token (no execute)']);
    base.lock_planned = d.lock ? lockResourceFor(tool, risk, base.target_id, args) : null;
    return base;
  }
  base.dry_run = false;

  // 13b. (v1.63 repair) A execucao REAL ja' passou por risk + capability + target binding + prova + hash +
  // crash + suite + dry-run/approval + rate (e ainda passa por lock). NAO existe bloqueio por rotulo
  // de target_kind: o valor e' registrado na decisao (target_kind/dry_run/target_touched) para auditoria,
  // e nenhum deles decide sozinho.

  // 14. rate limit (simulacao NAO consome cota de execucao)
  if (c.simulate) {
    base.rate_simulated = true;
  } else {
    const rl = checkRate(tool, risk, base.target_id, d, { owner: c.request_id || ('rl-' + process.pid) });
    if (rl) {
      return Object.assign({}, base, { decision: 'deny', denial_code: 'POLICY_RATE_LIMITED', reason: 'limite por tool/alvo/janela', ...rl });
    }
  }

  // 15. lock — o DONO e' o attempt_id (a tentativa aparece no lock); request_id fica como correlacao
  const resource = d.lock ? lockResourceFor(tool, risk, base.target_id, args) : null;
  base.attempt_id = 'att_' + crypto.createHash('sha1').update(tool + '|' + (base.target_id || '-') + '|' + (c.request_id || '') + '|' + Date.now()).digest('hex').slice(0, 12);
  if (resource) {
    if (c.simulate) {
      base.lock = { resource, acquired: false, simulated: true };
      base.required_actions.push('lock:' + resource);
    } else {
      const owner = c.request_id || base.attempt_id;
      const got = LK.acquire(resource, { owner, meta: { tool, risk, mode: rm.mode, attempt_id: base.attempt_id }, ttl_ms: c.lock_ttl_ms });
      if (!got.ok) {
        return deny(base, 'POLICY_LOCK_HELD', { reason: 'recurso ocupado por outra execucao', resource,
          holder: got.owner, holder_pid: got.pid, since: got.since, remaining_ms: got.remaining_ms, ttl_ms: got.ttl_ms });
      }
      base.lock = { resource, acquired: true, owner, ttl_ms: got.ttl_ms, expires_at: got.expires_at };
      TEL.emit('lock_acquire', { resource, owner, tool, risk, mode: rm.mode, ttl_ms: got.ttl_ms, expires_at: got.expires_at, audit_ref, attempt_id: base.attempt_id });
    }
  }

  base.decision = 'allow';
  base.reason = 'POLICY_ALLOW_' + risk.toUpperCase() + '_' + rm.mode.toUpperCase();
  // execucao real toca o PROCESSO-alvo quando a capability mutante e' ligada ao alvo (rollback incluso).
  base.target_touched = (risk === 'mutate' || risk === 'inject' || risk === 'driver')
    && (d.requires.includes('target_bound') || d.exempt === 'rollback');
  return base;
}

// recurso de lock por tool (target:<id>, build, listener, manifest, ledger, fs, undo:<token>)
function lockResourceFor(tool, risk, targetId, args) {
  const a = args || {};
  if (tool === 'hv_mem_undo') return 'undo:' + (a.id || 'sem-token');
  if (tool === 'hv_place_run' || tool === 'hv_ui_delta' || tool === 'hv_place_clean' || tool === 'hv_listener'
    || tool === 'hv_listener_restart') return 'listener';
  if (tool === 'hv_build' || tool === 'hv_canon' || tool === 'hv_release' || tool === 'hv_verify') return 'build';
  if (tool === 'hv_manifest') return 'manifest';
  if (tool === 'hv_fs' || tool === 'hv_library') return 'fs';
  if (tool === 'hv_offsets' || tool === 'hv_route_ledger' || tool === 'hv_selftest') return 'ledger';
  if (tool === 'hv_bench_target' || tool === 'hv_bench_run' || tool === 'hv_bench_report' || tool === 'hv_bench_scenario') return null;
  if (risk === 'mutate' || risk === 'inject' || risk === 'driver') return 'target:' + (targetId || 'sem-alvo');
  return null;
}

// ---------------------------------------------------------------- auditoria da decisao
// Sempre grava (allow, deny, dry_run, require_approval). audit_ref volta na resposta para correlacao.
function audit(decision, extra) {
  const rec = Object.assign({
    ts: new Date().toISOString(), kind: 'policy_decision', audit_ref: decision.audit_ref,
    tool: decision.tool, risk: decision.risk, mode: decision.mode, mode_source: decision.mode_source,
    decision: decision.decision, denial_code: decision.denial_code || null, reason: decision.reason || null,
    target_id: decision.target_id || null, target_kind: decision.target_kind || null,
    dry_run: decision.dry_run === true, target_touched: decision.target_touched === true,
    policy_version: decision.policy_version,
    required_actions: decision.required_actions || [], lock: decision.lock ? { resource: decision.lock.resource, acquired: !!decision.lock.acquired } : null,
    request_id: decision.request_id || undefined,
  }, extra || {});
  appendJsonl(AUDIT_FILE, rec);
  TEL.emit('policy_decision', rec);
  return rec;
}

module.exports = {
  POLICY_VERSION, RISK_LEVELS, MODES, MODE_CAPS, AUDIT_FILE, QUAR_FILE, RATE_FILE, CONFIG_FILE, SESSION_FILE,
  QUAR_TTL_MS, ASSOC_WINDOW_MS, TOKEN_TTL_MS, D, declOf, describeAll, riskOf, resolveMode, capabilitiesFor, decide,
  lockResourceFor, audit, quarantineState, activeQuarantine, associate, releaseQuarantine, quarantineRecord,
  checkRate, recentBugcheck, limitOf, maxOf,
  issueDecisionToken, verifyDecisionToken, contextHash, canonArgs, hostAllowed, netAllowlist, hostOf,
  _internals: { MEM_RATE, CFG_CACHE: () => CFG_CACHE, resetCfg: () => { CFG_CACHE = null; SESS_CACHE = { mtime: 0, value: null }; } },
};