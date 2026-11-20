// doctor.js — v1.55 D3: hv_doctor em UMA chamada, wall < 3 s, 4 estados com diagnostico distinto.
//
// Devolve {pode_medir, cliente{pid,base,build,place,job}, canal, offsets_ok, listener{port,life,health},
//          studio{mode,place}, tree_clean, proximo_passo, wall_ms}.
// Nada aqui "chuta": cada campo ou vem de medicao (hv2ctl/aob_live/processo/porta/git) ou vem null com o
// motivo nomeado em proximo_passo.
'use strict';
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const L = require('./ledger.js');
const S = require('./studio.js');

const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';

let CTL = null;
function bindCtl(fn) { CTL = fn; }
function ctl(args, t) { try { return CTL ? (CTL(args, t) || {}) : {}; } catch (e) { return { ok: false, error: String(e && e.message) }; } }

function procs() {
  const r = spawnSync('tasklist', ['/fo', 'csv', '/nh'], { encoding: 'utf8', windowsHide: true, timeout: 20000, maxBuffer: 1 << 24 });
  const out = String(r.stdout || '');
  const rows = [];
  for (const line of out.split(/\r?\n/)) {
    const m = /^"([^"]+)","([0-9]+)"/.exec(line.trim());
    if (m) rows.push({ image: m[1].toLowerCase(), pid: Number(m[2]) });
  }
  return rows;
}
function firstPid(rows, image) {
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

function offsetsState() {
  const all = L.readAll();
  const s = L.sess();
  const build = (s && s.build) || 'desconhecida';
  const offs = all.filter((r) => r.kind === 'offset');
  const vivos = offs.filter((r) => r.state === 'live' && r.build_hash === build).length;
  const refutadosBuild = offs.filter((r) => r.state === 'REFUTED' && (r.build_hash === build || r.build_hash === '*')).length;
  const rotas = all.filter((r) => r.kind === 'route' && r.state === 'REFUTED');
  return {
    ok: true, build, offsets_vivos: vivos, offsets_refutados_na_build: refutadosBuild,
    rotas_refutadas: rotas.length, ledger: L.FILE,
    n_refutacoes_por_rota_min_3: rotas.reduce((acc, r) => { acc[r.family] = (acc[r.family] || 0) + 1; return acc; }, {}),
  };
}

// v1.55 D3: a decisao e' funcao PURA dos numeros medidos (testavel com 4 combinacoes sem tocar o ambiente).
// 4 estados -> 4 diagnosticos distintos; cada um nomeia o que destrava.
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

async function doctor() {
  const t0 = L.nowMs();
  const rows = procs();
  const cpid = firstPid(rows, 'RobloxPlayerBeta.exe');
  const spid = firstPid(rows, 'RobloxStudioBeta.exe');
  const smap = cpid ? ctl(['smap']) : { ok: false, error: 'cliente fechado' };
  const status = cpid ? ctl(['status']) : { ok: false, error: 'cliente fechado' };
  const dm = cpid ? aobDm(cpid) : null;
  const lst = await S.listenerHealth();
  const g = gitState();
  const cachedStudio = S.studioCached();

  const sess = (smap && smap.sess) || {};
  const place = (dm && dm.ok && dm.place_id) || null;
  const dmAddr = (dm && dm.ok && dm.datamodel) || null;
  const pode_medir = !!(cpid && dm && dm.ok && place);
  const cliente = {
    pid: cpid, base: sess.base || null, build: sess.build || null,
    place, job: (dm && dm.ok && dm.workspace) || null,
    dm_chain_live: !!(smap && smap.dm_chain_live), dm_cheap: (smap && smap.dm_cheap) || null,
    datamodel_addr: dmAddr ? '0x' + Number(dmAddr).toString(16).toUpperCase() : null,
    fonte_place: dm && dm.ok ? 'aob_live.py (ancorada)' : 'sem leitura do DataModel',
  };
  const studio = {
    running: !!spid, pid: spid,
    mode: spid ? (cachedStudio ? cachedStudio.mode : 'desconhecido') : 'fechado',
    place: cachedStudio ? cachedStudio.place : null,
    fonte: cachedStudio ? `cache de hv_place_run (${new Date(cachedStudio.ts).toISOString()})` : 'sem medicao recente de StudioMCP',
  };
  const canal = {
    attached: !!(status && status.attached), pid: (status && status.roblox_pid) || null,
    version: (status && status.version) || null,
    erro: status && status.ok === false ? String(status.error || 'sem canal') : null,
  };

  const passo = diagnose({
    cpid, pode_medir, place, dmAddr, listener_ok: lst.ok, listener_port: lst.port,
    dirty: g.dirty, studio_running: studio.running, pid: cpid,
  });

  return {
    ok: true, exit: 0, verdict: 'ok', tool: 'hv_doctor',
    pode_medir, cliente, canal, offsets_ok: offsetsState(),
    listener: { port: lst.port, life: lst.life, health: lst.health, log: lst.log },
    studio, tree_clean: g.clean, git: g, proximo_passo: passo,
    wall_ms: L.nowMs() - t0,
  };
}

module.exports = { doctor, bindCtl, diagnose };