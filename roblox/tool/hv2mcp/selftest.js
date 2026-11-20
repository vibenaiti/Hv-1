// selftest.js — v1.55 D8: POSITIVO e NEGATIVO por tool, dentro do canonico.
//
// Positivo: a tool esta' declarada, com descricao >= 20 chars, schema JSON valido e HANDLER ROTEAVEL
//           (resolveHandler devolve funcao) — medido por execucao, nao por leitura de codigo.
// Negativo: uma chamada REAL por tool que TEM de ser recusada com erro NOMEADO (exit != 0). Para toda tool
//           existe no minimo o caso derivado do schema (arg nao declarado / obrigatorio ausente), entao uma
//           tool nova nasce com negativo; os casos CURADOS abaixo cobrem as tools que DECIDEM.
// Regra do dono: numero medido ou nao entra -> o resultado e' {n_tools, neg_ok, neg_fail[]} e o gate
// verify-mcp.sh reprova o canonico se neg_fail.length > 0 ou se alguma tool ficar sem expectativa nomeada.
'use strict';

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
};

// caso derivado do schema: garante UM negativo por tool (tool nova incluida).
function derived(tool) {
  const req = (tool.inputSchema && tool.inputSchema.required) || [];
  if (req.length) return { args: {}, expect: /ARG_OBRIGATORIO/, how: 'derivado: obrigatorio ausente (' + req.join(',') + ')' };
  return { args: { __nao_declarado_v155: 1 }, expect: /ARG_NAO_DECLARADO/, how: 'derivado: arg nao declarado' };
}

async function run(a) {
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
  const ok = posFail.length === 0 && negFail.length === 0 && semCaso.length === 0;
  return {
    ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo', tool: 'hv_selftest',
    n_tools: TOOLS.length, n_casos_negativos: cases.length, n_curados: cases.filter((c) => c.how === 'curado').length,
    pos_ok: TOOLS.length - posFail.length, pos_fail: posFail,
    neg_ok: negOk, neg_fail: negFail, sem_caso_negativo: semCaso,
  };
}

module.exports = { bind, run, CURADOS, derived };