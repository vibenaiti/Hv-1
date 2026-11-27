// studio.js — v1.55 D3/D4/D5/D6: o canal Studio/lugar como TOOL, com erro NOMEADO quando a premissa falta.
//
// Regra da casa: nada aqui devolve "0" quando o instrumento esta' morto. Cada premissa que falta sai como
// erro nomeado (STUDIO_NAO_EDIT, ERROR_LISTENER_MORTO, LISTENER_JA_RODANDO, RELEASE_TREE_SUJA, ...) + o que
// destrava. Tudo o que mede fala por UMA linha JSON (o padrao do place_run.py).
'use strict';
const { spawn, spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const L = require('./ledger.js');
const TEL = require('./telemetry.js');   // v1.60 E1: ciclo de vida do listener vai para a telemetria

const ROOT = process.env.HV_ROOT || 'C:\\hv';
const OUTDIR = process.env.HV2OUT || path.join(ROOT, 'hv2out');
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
const BASH = process.env.HVBASH || 'C:\\Program Files\\Git\\bin\\bash.exe';
const STATEDIR = path.join(ROOT, 'hv2mcp');
const LISTENER_JSON = path.join(STATEDIR, 'listener.json');
const STUDIO_JSON = path.join(STATEDIR, 'studio-state.json');
const PORT = Number(process.env.HV2_LISTENER_PORT || 8765);
const EVENTS = path.join(ROOT, 'e1_events.log');

function ensureDir() { fs.mkdirSync(STATEDIR, { recursive: true }); fs.mkdirSync(OUTDIR, { recursive: true }); }
function pyLastJson(raw) {
  const lines = String(raw || '').split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
  if (!lines.length) return null;
  try { return JSON.parse(lines[lines.length - 1]); } catch (e) { return null; }
}
function runPy(script, args, timeoutMs) {
  const r = spawnSync(HVPY, [path.join(REPO, script), ...args], {
    encoding: 'utf8', windowsHide: true, timeout: timeoutMs || 300000, maxBuffer: 1 << 26, cwd: REPO,
  });
  const out = String(r.stdout || '') + String(r.stderr || '');
  return { exit: typeof r.status === 'number' ? r.status : 124, json: pyLastJson(out), raw: out, ms: 0 };
}

// ---------------------------------------------------------------- listener
function tcpUp(port, host) {
  const net = require('node:net');
  return new Promise((resolve) => {
    const s = net.connect({ port, host: host || '127.0.0.1' });
    const done = (v) => { try { s.destroy(); } catch (e) {} resolve(v); };
    s.setTimeout(700);
    s.on('connect', () => done(true));
    s.on('timeout', () => done(false));
    s.on('error', () => done(false));
  });
}
function httpHealth(port) {
  return new Promise((resolve) => {
    const http = require('node:http');
    const req = http.get({ host: '127.0.0.1', port, path: '/health', timeout: 1200 }, (res) => {
      let b = '';
      res.on('data', (c) => { b += c; });
      res.on('end', () => resolve({ up: true, status: res.statusCode, body: b.slice(0, 40) }));
    });
    req.on('timeout', () => { req.destroy(); resolve({ up: false, status: 0, error: 'timeout' }); });
    req.on('error', (e) => resolve({ up: false, status: 0, error: String(e.code || e.message) }));
  });
}
function listenerInfo() {
  let rec = null;
  let record_ts = null;
  try {
    rec = JSON.parse(fs.readFileSync(LISTENER_JSON, 'utf8'));
    record_ts = fs.statSync(LISTENER_JSON).mtimeMs;
  } catch (e) { rec = null; }
  let log_mtime = null, log_age_ms = null;
  try {
    const st = fs.statSync(EVENTS);
    log_mtime = st.mtime.toISOString();
    log_age_ms = L.nowMs() - st.mtimeMs;
  } catch (e) { /* sem log: nunca subiu */ }
  const alive = !!(rec && L.pidAlive(rec.pid));
  return {
    port: (rec && rec.port) || PORT,
    life: rec ? { pid: rec.pid, started: rec.started, started_ts: rec.started_ts, life_s: rec.life_s, alive,
      left_s: rec.life_s && rec.started_ts ? Math.max(0, Math.round(rec.life_s - (L.nowMs() - rec.started_ts) / 1000)) : null } : null,
    record_ts,
    stopped: rec ? !!rec.stopped : false,
    stopped_ts: rec ? rec.stopped_ts || null : null,
    last_pid: rec ? rec.last_pid || null : null,
    ttl_ms: rec && rec.life_s ? Number(rec.life_s) * 1000 : 1800000,
    log: { file: EVENTS, mtime: log_mtime, age_ms: log_age_ms },
    health: null, // preenchido async
  };
}
async function listenerHealth() {
  const info = listenerInfo();
  const up = await tcpUp(info.port);
  info.health = up ? Object.assign({ tcp: true }, await httpHealth(info.port)) : { tcp: false, up: false, error: 'porta fechada' };
  info.ok = info.health.tcp === true && info.health.status === 200;
  return info;
}
async function listenerStart(a) {
  ensureDir();
  const opt = a || {};
  if (opt.port !== undefined && opt.port !== null) {
    const p = Number(opt.port);
    if (!Number.isInteger(p) || p < 1 || p > 65535) {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'PORT_INVALIDO', port: opt.port,
        destrava: 'porta TCP 1..65535 (default ' + PORT + ')' };
    }
  }
  const port = Number(opt.port || PORT);
  const life = Number(opt.life_s || opt.life || 3600);
  const cur = await listenerHealth();
  if (cur.ok) {
    return Object.assign({ ok: true, ja_rodando: true, tool: 'hv_listener' }, cur,
      { verdict: 'ok', exit: 0, nota: 'listener ja estava vivo; start e idempotente' });
  }
  const t0 = L.nowMs();
  const child = spawn(HVPY, [path.join(REPO, 'roblox/tool/probes/e1_listener.py'), String(port), String(life)], {
    detached: true, stdio: 'ignore', windowsHide: true, cwd: REPO,
  });
  child.unref();
  fs.writeFileSync(LISTENER_JSON, JSON.stringify({ pid: child.pid, port, life_s: life, started: new Date(t0).toISOString(), started_ts: t0 }, null, 1));
  // health check em vez de espera cega. 15 s (150 x 100 ms): medido que o python pode levar >4 s para
// bindar a porta logo apos um stop (TIME_WAIT/reimport), e um "NAO_SUBIU" cedo deixava o listener morto
// com o processo vivo — o restart do doctor falhava sem motivo real.
  let h = null;
  for (let i = 0; i < 150; i++) {
    h = await listenerHealth();
    if (h.ok) break;
    await new Promise((r) => setTimeout(r, 100));
  }
  if (!h || !h.ok) {
    try { process.kill(child.pid); } catch (e) { /* ja' morreu */ }   // nao deixa orfao sem registro
    TEL.emit('listener_lifecycle', { action: 'start', state: 'dead', ok: false, error_code: 'LISTENER_NAO_SUBIU', port, pid: child.pid, duration_ms: L.nowMs() - t0 });
    return {
      ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'LISTENER_NAO_SUBIU',
      port, pid: child.pid, health: h && h.health, destrava: 'ver se o python do Blender existe em ' + HVPY + ' e se a porta ' + port + ' esta livre',
    };
  }
  TEL.emit('listener_lifecycle', { action: 'start', state: 'running', ok: true, port, pid: child.pid, life_s: life, duration_ms: L.nowMs() - t0 });
  return Object.assign({ ok: true, tool: 'hv_listener', exit: 0, verdict: 'ok', started_ms: L.nowMs() - t0, pid: child.pid }, h);
}
// tumulo: em vez de apagar listener.json (que apagava a EVIDENCIA de quando morreu), grava um
// registro com stopped=true/stopped_ts. Sem isso o doctor so' podia dizer "unknown" apos um stop.
function writeTombstone(info, pid, motivo) {
  const t0 = L.nowMs();
  const rec = { pid: null, last_pid: pid || (info.life && info.life.pid) || null, port: info.port,
    life_s: info.life ? info.life.life_s : 1800, started: info.life ? info.life.started : null,
    started_ts: info.life ? info.life.started_ts : null, stopped: true, stopped_ts: t0,
    stopped_iso: new Date(t0).toISOString(), motivo: motivo || 'op=stop' };
  try { fs.writeFileSync(LISTENER_JSON, JSON.stringify(rec, null, 1)); } catch (e) { /* sem registro */ }
  return rec;
}
async function listenerStop(motivo) {
  const info = listenerInfo();
  if (!info.life || !info.life.alive) {
    writeTombstone(info, null, motivo || 'ja_parado');
    TEL.emit('listener_lifecycle', { action: 'stop', state: 'dead', ok: true, ja_parado: true, port: info.port });
    return { ok: true, exit: 0, verdict: 'ok', ja_parado: true, port: info.port };
  }
  try { process.kill(info.life.pid); } catch (e) { /* ja' morto */ }
  let up = true;
  for (let i = 0; i < 20; i++) { up = await tcpUp(info.port); if (!up) break; await new Promise((r) => setTimeout(r, 100)); }
  writeTombstone(info, info.life.pid, motivo || 'op=stop');
  TEL.emit('listener_lifecycle', { action: 'stop', state: up ? 'running' : 'dead', ok: !up, port: info.port, pid: info.life.pid, motivo: motivo || 'op=stop' });
  if (up) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'LISTENER_NAO_PAROU', pid: info.life.pid, port: info.port };
  return { ok: true, exit: 0, verdict: 'ok', pid: info.life.pid, port: info.port, parado: true };
}
// E1: restart EXPLICITO (nunca automatico). O doctor sugere; quem chama decide.
async function listenerRestart(a) {
  const before = listenerInfo();
  const dead_for_ms = before.life && !before.life.alive
    ? Math.max(0, L.nowMs() - Math.max(before.log && before.log.mtime ? Date.parse(before.log.mtime) : 0, before.life.started_ts || 0))
    : null;
  const st = await listenerStop('restart');
  const started = await listenerStart(a || {});
  TEL.emit('listener_lifecycle', { action: 'restart', state: started.ok ? 'running' : 'dead', ok: !!started.ok,
    port: started.port || before.port, pid: started.pid || null, dead_for_ms, previous_pid: before.life ? before.life.pid : null });
  return Object.assign({}, started, {
    tool: 'hv_listener_restart', restarted: !!started.ok, previous: { pid: before.life ? before.life.pid : null, state: before.life && before.life.alive ? 'running' : 'dead', dead_for_ms },
    stop: { ok: st.ok, parado: !!st.parado || !!st.ja_parado, error: st.error || null },
  });
}
async function listenerCall(a) {
  const op = a.op || 'health';
  if (op === 'start') return listenerStart(a);
  if (op === 'stop') return listenerStop('op=stop');
  if (op === 'restart') return listenerRestart(a);
  const h = await listenerHealth();
  return Object.assign({ ok: h.ok, exit: h.ok ? 0 : 3, verdict: h.ok ? 'ok' : 'sem_premissa',
    error: h.ok ? undefined : 'ERROR_LISTENER_MORTO', destrava: h.ok ? undefined : 'hv_listener op=start (ou hv_listener_restart)' }, h);
}

// ---------------------------------------------------------------- place_run / clean
function studioCache(mode, place) {
  ensureDir();
  fs.writeFileSync(STUDIO_JSON, JSON.stringify({ mode: mode || 'desconhecido', place: place || null, ts: L.nowMs(), iso: new Date().toISOString() }, null, 1));
}
function studioCached() {
  try { return JSON.parse(fs.readFileSync(STUDIO_JSON, 'utf8')); } catch (e) { return null; }
}

async function placeRun(a) {
  if (!a.script) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'SCRIPT_OBRIGATORIO' };
  const src = path.resolve(REPO, a.script);
  if (!fs.existsSync(src)) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'SCRIPT_NAO_ENCONTRADO', path: src };
  // premissa: sem listener o POST do lugar morre e o place_run devolveria events=0 (bug de leitura da v1.53).
  const lh = await listenerHealth();
  if (a.require_listener !== false && !lh.ok) {
    const li = listenerInfo();
    const deadFor = li.life && !li.life.alive
      ? Math.max(0, L.nowMs() - Math.max(li.log && li.log.mtime ? Date.parse(li.log.mtime) : 0, li.life.started_ts || 0))
      : null;
    TEL.emit('policy_decision', { tool: 'hv_place_run', decision: 'denied', error_code: 'ERROR_LISTENER_MORTO',
      listener_state: 'dead', listener_dead_for_ms: deadFor, port: lh.port });
    return {
      ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_LISTENER_MORTO',
      listener: { port: lh.port, health: lh.health, state: 'dead', dead_for_ms: deadFor, restart_allowed: true, restart_command: 'hv_listener --restart' },
      destrava: 'hv_listener op=start (ou hv_listener_restart; ou --require-listener=false para medir so o canal do Studio)',
      target_touched: false,
    };
  }
  const args = [src, '--wait', String(a.wait_s || a.wait || 20)];
  if (a.mode === 'client') args.push('--client');
  if (a.also_server) args.push('--also-server', path.resolve(REPO, a.also_server));
  if (a.console_grep) args.push('--console-grep', String(a.console_grep));
  if (a.clean !== false) args.push('--clean');
  if (a.name) args.push('--name', String(a.name));
  const t0 = L.nowMs();
  const r = runPy('roblox/tool/place_run.py', args, a.timeout_ms || 420000);
  const j = r.json || {};
  const out = Object.assign({}, j, { tool: 'hv_place_run', wall_ms: L.nowMs() - t0, listener: { port: lh.port, ok: lh.ok } });
  if (!r.json) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'PLACE_RUN_SEM_JSON', raw: String(r.raw).slice(0, 800), wall_ms: out.wall_ms };
  }
  // cache do estado do Studio: o place_run so' roda com Studio em Edit (provado no inicio dele)
  studioCache('Edit', j.payload && j.payload.place ? j.payload.place : null);
  // prova fresca do artefato: pid do listener + ts do evento (D2)
  out.proof = L.proofOf(null, t0);
  out.prova_evento = { ts: t0, age_ms: L.nowMs() - t0, listener_pid: lh.life && lh.life.pid };
  if (j.error) out.error_nomeado = j.error;
  return out;
}

async function placeClean(a) {
  const prefixes = Array.isArray(a.prefixes) && a.prefixes.length ? a.prefixes : ['HVPlace_', 'HVClient_', 'HVRelay_'];
  const r = runPy('roblox/tool/place_clean.py', ['--prefixes', prefixes.join(','), '--out', OUTDIR], a.timeout_ms || 180000);
  if (!r.json) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'PLACE_CLEAN_SEM_JSON', raw: String(r.raw).slice(0, 800) };
  if (r.json.error === 'STUDIO_NAO_EDIT') studioCache('nao_edit', null);
  return Object.assign({ tool: 'hv_place_clean' }, r.json);
}

// ---------------------------------------------------------------- hv_ui_delta (D5)
const HARNESS = (projectSrc, label) => `-- hv_ui_delta (v1.55): settle + snapshot + DELTA por classe + new_guis + ret_type.
-- gerado pelo hv2mcp; label=${label}. Roda na VM DO CLIENTE por replicacao (LocalScript) e reporta por RemoteEvent.
local RS = game:GetService("ReplicatedStorage")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local lp = Players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")

local settle_ms = 0
if pg then
	local prev, stable = #pg:GetDescendants(), 0
	while settle_ms < 20000 and stable < 2 do
		task.wait(0.5)
		settle_ms = settle_ms + 500
		local cur = #pg:GetDescendants()
		if cur == prev then stable = stable + 1 else stable = 0 end
		prev = cur
	end
end

local before = {}
if pg then for _, d in ipairs(pg:GetDescendants()) do before[d] = true end end
local n_before = pg and #pg:GetDescendants() or 0
local t0 = os.clock()

local ok, ret = pcall(function()
${projectSrc}
end)

local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end
local added, classes, new_guis, gone = 0, {}, {}, 0
local after = {}
local n_after = 0
if pg then
	for _, d in ipairs(pg:GetDescendants()) do
		n_after = n_after + 1
		after[d] = true
		if not before[d] then
			added = added + 1
			classes[d.ClassName] = (classes[d.ClassName] or 0) + 1
			if d:IsA("ScreenGui") then new_guis[#new_guis + 1] = d.Name .. "|enabled=" .. tostring(d.Enabled) end
		end
	end
	for d in pairs(before) do if not after[d] then gone = gone + 1 end end
end
local cls = {}
for k, v in pairs(classes) do cls[#cls + 1] = k .. "=" .. tostring(v) end
table.sort(cls)

local report = {
	label = "${label}", ok = ok, ret_type = type(ret),
	error = (ok and "" or tostring(ret or ""):sub(1, 300)),
	ms = dt, settle_ms = settle_ms,
	before = n_before, after = n_after, added = added, gone = gone,
	classes = table.concat(cls, ","), new_guis = table.concat(new_guis, ","), place = game.PlaceId,
}

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({ nonce = "${label}-" .. tostring(math.random(100000, 999999)), is_client = RunService:IsClient(), report = report })
	print("UIDELTA[${label}] enviado ok=" .. tostring(ok) .. " added=" .. tostring(added)
		.. " before=" .. tostring(n_before) .. " after=" .. tostring(n_after) .. " settle=" .. tostring(settle_ms)
		.. " ms=" .. tostring(dt) .. " ret=" .. type(ret))
else
	print("UIDELTA[${label}] relay=false ok=" .. tostring(ok) .. " added=" .. tostring(added) .. " ret=" .. type(ret))
end
`;

async function uiDelta(a) {
  if (!a.project) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'PROJECT_OBRIGATORIO' };
  const pj = path.resolve(REPO, a.project);
  if (!fs.existsSync(pj)) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'PROJECT_NAO_ENCONTRADO', path: pj };
  ensureDir();
  const label = a.control ? 'control' : 'project';
  const body = a.control ? '\ttask.wait(0.1)  -- CONTROLE: nada do projeto' : fs.readFileSync(pj, 'utf8');
  const lua = HARNESS(body, label);
  const luaPath = path.join(OUTDIR, `hv_ui_delta_${label}_${Date.now()}.lua`);
  fs.writeFileSync(luaPath, lua);
  const res = await placeRun(Object.assign({}, a, {
    script: luaPath, mode: 'client', also_server: a.also_server || 'roblox/tool/baits/owner_server.lua',
    clean: true, console_grep: a.console_grep || 'UIDELTA|Script Error',
  }));
  const rep = res && res.payload && res.payload.report ? res.payload.report : null;
  if (!rep && !res.ok) {
    return Object.assign({ tool: 'hv_ui_delta', label, lua: luaPath, delta: null, is_client: res && res.is_client, user_id: res && res.user_id }, res,
      { error: (res && (res.error || res.error_nomeado)) || 'DELTA_NAO_REPORTADO' });
  }
  return {
    ok: true, exit: 0, verdict: 'ok', tool: 'hv_ui_delta', label,
    delta: { nodes: rep.added, gone: rep.gone, before: rep.before, after: rep.after, ms: rep.ms, ret_type: rep.ret_type, classes: rep.classes, new_guis: rep.new_guis },
    settle_ms: rep.settle_ms, is_client: res.is_client, user_id: res.user_id, same: res.same,
    same_regra: res.same_regra, len_src: res.len_src, len_readback: res.len_readback,
    lua: luaPath, wall_ms: res.wall_ms,
  };
}

// ---------------------------------------------------------------- hv_verify / hv_release (D6)
// D6: a nota vem do DISCO (sem NOTES= na mao). Regra 1: release-notes-v<version.json>.md.
// Regra 2 (version.json atrasado): a nota mais recente da linha v1.x (as v2.x/v3.x sao outra linha de produto
// e escolher por "maior numero" pegava v3.5.55 para o HV — defeito medido antes de publicar).
function lastReleaseNotes() {
  let jsonVersion = null;
  try { jsonVersion = JSON.parse(fs.readFileSync(path.join(REPO, 'version.json'), 'utf8')).version; } catch (e) {}
  if (jsonVersion) {
    const f = `release-notes-v${jsonVersion}.md`;
    if (fs.existsSync(path.join(REPO, f))) return { file: f, ver: jsonVersion, regra: 'version.json' };
  }
  let best = null;
  for (const f of fs.readdirSync(REPO)) {
    const m = /^release-notes-v(1\.[0-9.]+)\.md$/.exec(f);
    if (!m) continue;
    const ver = m[1].split('.').map((x) => parseInt(x, 10));
    const key = ver.reduce((acc, x) => acc * 1000 + (Number.isFinite(x) ? x : 0), 0);
    if (!best || key > best.key) best = { file: f, ver: m[1], key, regra: 'ultima nota da linha v1.x' };
  }
  return best;
}
function sh(file, args, cwd, timeoutMs) {
  const r = spawnSync(file, args, { encoding: 'utf8', windowsHide: true, cwd, timeout: timeoutMs || 120000, maxBuffer: 1 << 26 });
  return { exit: typeof r.status === 'number' ? r.status : 124, out: String(r.stdout || ''), err: String(r.stderr || '') };
}
function verifyState() {
  const st = sh('git', ['status', '--porcelain'], REPO, 30000);
  const head = sh('git', ['rev-parse', 'HEAD'], REPO, 30000).out.trim();
  const origin = sh('git', ['rev-parse', 'origin/main'], REPO, 30000).out.trim();
  const dirty = st.out.split(/\r?\n/).filter((l) => l.trim());
  const notes = lastReleaseNotes();
  let jsonVersion = null;
  try { jsonVersion = JSON.parse(fs.readFileSync(path.join(REPO, 'version.json'), 'utf8')).version; } catch (e) {}
  const NOTES = notes ? path.join(REPO, notes.file) : null;
  return { dirty, head, origin, notes, jsonVersion, NOTES };
}

async function verify(a) {
  const s = verifyState();
  if (a.notes_only) {
    return {
      ok: !!s.NOTES, exit: s.NOTES ? 0 : 5, verdict: s.NOTES ? 'ok' : 'instrumento_invalido',
      tool: 'hv_verify', notes_only: true,
      notes: s.notes ? s.notes.file : null, notes_ver: s.notes ? s.notes.ver : null,
      regra: s.notes ? s.notes.regra : null,
      fonte: 'derivada do release-notes do disco (NOTES= nao e passado a mao)',
      version_json: s.jsonVersion, versao_bate_com_notas: !!(s.notes && s.jsonVersion === s.notes.ver),
      head: s.head, origin_main: s.origin, tree_dirty: s.dirty.length,
      error: s.NOTES ? undefined : 'NOTAS_AUSENTES',
    };
  }
  if (!s.NOTES) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'NOTAS_AUSENTES', destrava: 'criar release-notes-v<versao>.md' };
  const out = path.join(ROOT, 'hv2_verify_all.txt');
  const t0 = L.nowMs();
  const r = sh(BASH, ['roblox/tool/verify-all.sh', a.no_build === false ? '' : '--no-build'].filter(Boolean), REPO, a.timeout_ms || 600000);
  fs.writeFileSync(out, r.out + r.err);
  const m = /RESULTADO: (\d+) PASS \/ (\d+) FAIL \/ (\d+) SKIP/.exec(r.out);
  const parts = m ? { pass: +m[1], fail: +m[2], skip: +m[3] } : null;
  return {
    ok: r.exit === 0, exit: r.exit === 0 ? 0 : 4, verdict: r.exit === 0 ? 'ok' : 'falso_positivo',
    tool: 'hv_verify', notes: s.notes.file, notes_fonte: 'derivada do release-notes do disco, regra=' + (s.notes.regra || '?'),
    version_json: s.jsonVersion, resultado: parts, tree_dirty: s.dirty.length, head: s.head, origin_main: s.origin,
    log: out, wall_ms: L.nowMs() - t0,
  };
}

const BINARIOS = [
  ['mo-rbx-host.exe', 'C:/hv/mo-rbx-host.exe'],
  ['mo-rbx-ui.exe', 'C:/hv/mo-rbx-ui.exe'],
  ['mo-client.dll', 'C:/hv/mo-client.dll'],
  ['hv1_native.dll', 'C:/hv/hv1_native.dll'],
  ['bridge_target.exe', 'C:/hv/bridge_target.exe'],
];
function sha256(file) {
  const r = spawnSync('sha256sum', [file], { encoding: 'utf8', windowsHide: true, timeout: 60000 });
  const line = String(r.stdout || '').trim().split(/\s+/)[0];
  return line || null;
}
function releaseSection() {
  const rows = [];
  for (const [name, p] of BINARIOS) {
    const h = fs.existsSync(p) ? sha256(p) : null;
    rows.push({ name, path: p, sha256: h, present: !!h });
  }
  return rows;
}
function release(a) {
  const s = verifyState();
  if (s.dirty.length) {
    return {
      ok: false, exit: 4, verdict: 'falso_positivo', error: 'RELEASE_TREE_SUJA',
      n_arquivos: s.dirty.length, arquivos: s.dirty.slice(0, 20),
      destrava: 'commit + push antes de publicar (a nota de release so vale para uma arvore limpa)',
    };
  }
  if (s.head !== s.origin) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'RELEASE_HEAD_NAO_PUBLICADO', head: s.head, origin_main: s.origin,
      destrava: 'git push antes de publicar' };
  }
  const rows = releaseSection();
  const faltando = rows.filter((r) => !r.present).map((r) => r.name);
  const ver = a.version || (s.notes && s.notes.ver) || s.jsonVersion || '?';
  const md = [
    '## Binarios (hashes medidos nesta entrega)',
    '',
    '| arquivo | sha256 |',
    '|---|---|',
    ...rows.map((r) => `| ${r.name} | ${r.sha256 || 'AUSENTE NO DISCO'} |`),
    '',
    `medido em ${new Date().toISOString()} · HEAD ${s.head.slice(0, 7)} · tree limpa · versao ${ver}`,
  ].join('\n');
  if (a.write) {
    const notesPath = a.notes ? path.resolve(REPO, a.notes) : path.join(REPO, `release-notes-v${ver}.md`);
    if (!fs.existsSync(notesPath)) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'NOTA_DA_VERSAO_AUSENTE', path: notesPath };
    const cur = fs.readFileSync(notesPath, 'utf8');
    const marker = '## Binarios (hashes medidos nesta entrega)';
    const idx = cur.indexOf(marker);
    const next = idx >= 0 ? cur.slice(0, idx) + md + '\n' : cur.replace(/\s*$/, '\n\n') + md + '\n';
    fs.writeFileSync(notesPath, next);
    return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_release', notes: path.basename(notesPath), binarios: rows, faltando, head: s.head };
  }
  return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_release', md, binarios: rows, faltando, head: s.head };
}

module.exports = {
  HARNESS,
  listenerCall, listenerHealth, listenerInfo, listenerRestart, placeRun, placeClean, uiDelta,
  verify, release, verifyState, listenerStart, listenerStop, studioCached,
};