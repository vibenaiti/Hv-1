// ledger.js — v1.55 D1/D2: MEMORIA DE PROVA do HV-2.
//
// Duas coisas moram aqui, e as duas RECUSAM por nome quando a premissa falta:
//  1) OFFSETS: registro append-only (JSONL) com estado live|REFUTED. REFUTED exige prova{n>=1,how,evidence}
//     e build_hash; gravar REFUTED sem prova -> LEDGER_SEM_PROVA (exit 5). Tool que consome offset com
//     estado REFUTED na build viva -> ERROR_OFFSET_REFUTADO (exit 3) com a prova anexada, NUNCA 0.
//  2) ROTAS: contador por familia. Depois de N=3 refutacoes da MESMA familia -> ERROR_NAO_HA_9A_CLASSE
//     antes de tocar o alvo (target_touched=false). As 8 classes ja' refutadas por medicao entram como
//     semente com build_hash='*' (fecho congelado: nao ha' 9a classe).
//
// D2: toda prova e' {pid, base, build, ts, age_ms}. Consumidor declara quanto aceita (max_age_ms, default
// 2000 ms) -> ERROR_PROVA_STALE. pid morto -> ERROR_PID_MORTO (nunca "0 candidatos").
'use strict';
const fs = require('node:fs');
const path = require('node:path');

const ROOT = process.env.HV_ROOT || 'C:\\hv';
const FILE = process.env.HV2_LEDGER || path.join(ROOT, 'hv-ledger.jsonl');
const ANY_BUILD = '*';
const N_ROTA = 3;
const DEFAULT_MAX_AGE = 2000;

// sessao viva: injetada pelo server (unico que fala com o hv2ctl); null em teste isolado.
let SESS = null;            // () => ({pid, base, build}) | null
function bindSession(fn) { SESS = fn; }
function sess() {
  try { return SESS ? (SESS() || null) : null; } catch (e) { return null; }
}
function nowMs() { return Date.now(); }

// ---------------------------------------------------------------- persistencia
function readAll() {
  try {
    return fs.readFileSync(FILE, 'utf8').split(/\r?\n/).filter((l) => l.trim()).map((l) => {
      try { return JSON.parse(l); } catch (e) { return null; }
    }).filter(Boolean);
  } catch (e) { return []; }
}
function append(rec) {
  fs.mkdirSync(path.dirname(FILE), { recursive: true });
  fs.appendFileSync(FILE, JSON.stringify(rec) + '\n');
  return rec;
}
function lastWhere(pred) {
  const all = readAll();
  for (let i = all.length - 1; i >= 0; i--) if (pred(all[i])) return all[i];
  return null;
}

function proofOk(p) {
  if (!p || typeof p !== 'object') return 'prova ausente';
  const n = Number(p.n);
  if (!Number.isFinite(n) || n < 1) return 'prova.n tem de ser >= 1 (numero medido)';
  if (!p.how || String(p.how).trim().length < 4) return 'prova.how ausente (o metodo que mediu)';
  if (!p.evidence || String(p.evidence).trim().length < 4) return 'prova.evidence ausente (o numero/saida que matou)';
  return null;
}

// ---------------------------------------------------------------- offsets
function recordOffset(a) {
  const s = sess();
  const build = String(a.build_hash || (s && s.build) || 'desconhecida');
  const rec = {
    kind: 'offset', name: String(a.name), state: 'live',
    va: a.va ? String(a.va) : null,
    build_hash: build, base: (s && s.base) || null, pid: (s && s.pid) || null,
    ts: nowMs(), source: a.source || 'record',
  };
  return append(rec);
}

function refuteOffset(a) {
  const bad = proofOk(a.proof);
  if (bad) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'LEDGER_SEM_PROVA', motivo: bad, gravado: false };
  }
  const s = sess();
  const rec = {
    kind: 'offset', name: String(a.name), state: 'REFUTED',
    build_hash: String(a.build_hash || (s && s.build) || ANY_BUILD),
    base: (s && s.base) || null, pid: (s && s.pid) || null,
    prova: { n: Number(a.proof.n), how: String(a.proof.how), evidence: String(a.proof.evidence), ts: nowMs() },
    ts: nowMs(),
  };
  append(rec);
  return Object.assign({}, rec, { ok: true, exit: 0, verdict: 'ok' });
}

function stateOf(name, build) {
  const recs = readAll().filter((r) => r.kind === 'offset' && r.name === name);
  for (let i = recs.length - 1; i >= 0; i--) {
    const r = recs[i];
    if (r.state === 'REFUTED' && (r.build_hash === build || r.build_hash === ANY_BUILD)) return r;
    if (r.state === 'live') return r;
  }
  return null;
}

// um token de argumento e' um offset? nome registrado OU VA refutado nesta build.
function refutedHit(token, build) {
  if (!token) return null;
  const t = String(token);
  const rec = stateOf(t, build);
  if (rec && rec.state === 'REFUTED') return rec;
  for (const r of readAll()) {
    if (r.kind === 'offset' && r.state === 'REFUTED' && r.va && r.va.toLowerCase() === t.toLowerCase()
        && (r.build_hash === build || r.build_hash === ANY_BUILD)) return r;
  }
  return null;
}

// ---------------------------------------------------------------- rotas
// As 8 classes ja' refutadas por medicao pertencem a UMA familia: "chegar na VM do cliente por memoria".
// Com 8 refutacoes registradas, a 9a tentativa cai em ERROR_NAO_HA_9A_CLASSE antes de tocar o alvo.
const FAMILIA_VM = 'vm_mem_cliente_direta';
const SEMENTES = [
  ['R1_tstring_layout_medido', 'len@0x14/texto@0x18/hash@0x10 com 5.287 textos e controle positivo TSTRING:Signal aceito -> 0 TStrings validados', 'release-notes-v1.51.md D1'],
  ['R2_tstring_anchor_texto', 'ancoras game/workspace/typeof/__index/Players/DataModel -> 0 validados em 5.287 hits', 'release-notes-v1.51.md D1'],
  ['R3_dump_text_completo', 'dump .text: 19.330 paginas ok, 18.406 ilegiveis (71,9 MB, 49% da imagem) apesar do RVA 0x2551BB0 conferir', 'release-notes-v1.52.md D1'],
  ['R4_loader_aceita_blob', '61 GB PAGE_NOACCESS; 4o salto do bc cai em NOACCESS', 'release-notes-v1.49.md D4 #5'],
  ['R5_bc_quarto_salto', 'janela do sc deu 0 chave; salto 4 sem pagina legivel', 'release-notes-v1.49.md D4 #5'],
  ['R6_cadeia_fixa_datamodel', 'hv2ctl dm devolve datamodel=0x0 (cadeia fixa morta) com cliente em jogo', 'medido: hv2ctl dm -> 0x0 com place 70436455086277 legivel por aob_live'],
  ['R7_dump_sha_parcial', 'dump sha 8c6a375d cobre 51,2% da imagem: sem rota ate a VM do cliente', 'release-notes-v1.52.md D1'],
  ['R8_protetor_pagina_escrita', 'escrita em pagina protegida recusada pelo protetor; pre-requisitos 5/6 bloqueados', 'release-notes-v1.49.md D4 #6'],
];

function seedIfEmpty() {
  if (fs.existsSync(FILE) && fs.statSync(FILE).size > 0) return { seeded: 0, file: FILE };
  let n = 0;
  for (const [classe, evidence, src] of SEMENTES) {
    append({
      kind: 'route', family: FAMILIA_VM, classe, state: 'REFUTED', build_hash: ANY_BUILD,
      prova: { n: 1, how: 'medicao publicada nas notas de release', evidence: evidence + ' [' + src + ']', ts: nowMs() },
      ts: nowMs(), source: 'seed',
    });
    n++;
  }
  return { seeded: n, file: FILE };
}

function refuteRoute(a) {
  const bad = proofOk(a.proof);
  if (bad) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'LEDGER_SEM_PROVA', motivo: bad, gravado: false };
  const s = sess();
  const rec = append({
    kind: 'route', family: String(a.family), state: 'REFUTED',
    build_hash: String(a.build_hash || (s && s.build) || ANY_BUILD),
    prova: { n: Number(a.proof.n), how: String(a.proof.how), evidence: String(a.proof.evidence), ts: nowMs() },
    ts: nowMs(),
  });
  return Object.assign({ ok: true, exit: 0, verdict: 'ok' }, rec);
}

function routeRefutations(family, build) {
  return readAll().filter((r) => r.kind === 'route' && r.family === family && r.state === 'REFUTED'
    && (r.build_hash === build || r.build_hash === ANY_BUILD));
}

// tentativa de rota: 4a tentativa de familia com 3 refutacoes aborta ANTES de tocar o alvo.
function attemptRoute(family, build) {
  const hit = routeRefutations(family, build);
  if (hit.length >= N_ROTA) {
    return {
      ok: false, exit: 3, verdict: 'rota_refutada', error: 'ERROR_NAO_HA_9A_CLASSE',
      family, n_refutacoes: hit.length, max_tentativas: N_ROTA,
      target_touched: false,
      prova: hit.map((r) => ({ n: r.prova && r.prova.n, how: r.prova && r.prova.how, evidence: r.prova && r.prova.evidence })),
    };
  }
  return { ok: true, exit: 0, verdict: 'ok', family, n_refutacoes: hit.length, target_touched: false, permitido: true };
}

// ---------------------------------------------------------------- provas (D2)
function pidAlive(pid) {
  const p = Number(pid);
  if (!Number.isFinite(p) || p <= 0) return false;
  try { process.kill(p, 0); return true; } catch (e) { return !!e && e.code === 'EPERM'; }
}

// prova de uma leitura feita AGORA (age_ms pequeno por construcao) ou de um artefato (ts dele).
function proofOf(sessObj, ts) {
  const s = sessObj || sess() || {};
  const t = Number.isFinite(ts) ? ts : nowMs();
  return {
    pid: s.pid || null, base: s.base || null, build: s.build || null,
    ts: t, age_ms: Math.max(0, nowMs() - t),
    exe_mtime: s.exe ? exeMtime(s.exe) : null,
  };
}
function exeMtime(p) {
  try { return fs.statSync(p).mtime.toISOString(); } catch (e) { return null; }
}

// 'stale' se a prova nao serve; devolve erro NOMEADO ou null.
function staleCheck(proof, maxAgeMs) {
  const max = Number.isFinite(maxAgeMs) ? maxAgeMs : DEFAULT_MAX_AGE;
  if (!proof || !Number.isFinite(Number(proof.ts))) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ERROR_PROVA_SEM_TS', motivo: 'artefato sem prova{ts,pid,base,build}' };
  }
  if (proof.pid && !pidAlive(proof.pid)) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_PID_MORTO', pid: proof.pid, age_ms: nowMs() - Number(proof.ts) };
  }
  const age = nowMs() - Number(proof.ts);
  if (age > max) {
    return {
      ok: false, exit: 3, verdict: 'prova_stale', error: 'ERROR_PROVA_STALE',
      age_ms: age, max_age_ms: max, pid: proof.pid, base: proof.base, build: proof.build, ts: proof.ts,
    };
  }
  return null;
}

// guard central: chamado por TODO tool que consome offset/rota antes de tocar o alvo.
const OFFSET_ARG = ['va', 'start', 'offset', 'name'];
const LEDGER_TOOLS = new Set(['hv_offsets', 'hv_route_ledger']);
function preGuard(name, a) {
  if (LEDGER_TOOLS.has(name)) return null;   // o ledger grava/consulta os proprios nomes
  const s = sess();
  const build = (s && s.build) || 'desconhecida';
  for (const k of OFFSET_ARG) {
    if (a && a[k] !== undefined && a[k] !== null && typeof a[k] === 'string') {
      const rec = refutedHit(a[k], build);
      if (rec) {
        return {
          ok: false, exit: 3, verdict: 'offset_refutado', error: 'ERROR_OFFSET_REFUTADO',
          tool: name, offset: rec.name, arg: k, build, target_touched: false,
          prova: rec.prova, refutado_em: rec.ts,
          como_limpar: 'op=record com medicao nova nesta build (offset refutado nao volta por repeticao)',
        };
      }
    }
  }
  if (a && a.route_family) {
    const r = attemptRoute(String(a.route_family), build);
    if (r.ok === false) return Object.assign({ tool: name }, r);
  }
  return null;
}

module.exports = {
  FAMILIA_VM, FILE, DEFAULT_MAX_AGE, N_ROTA, bindSession, sess, nowMs, readAll,
  recordOffset, refuteOffset, stateOf, refutedHit, preGuard,
  seedIfEmpty, refuteRoute, routeRefutations, attemptRoute,
  proofOf, staleCheck, pidAlive, proofOk,
};