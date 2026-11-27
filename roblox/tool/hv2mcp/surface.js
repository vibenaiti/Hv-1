// surface.js — v1.62 E3 + v1.63 E4: SUPERFICIE DO ALVO (read-only): mitigacoes, regioes, modulos, heap.
//
// Regra que isto fecha (E3): o operador precisava cruzar Get-ProcessMitigation + protmap + modules na
// mao, e o protmap e' AGREGADO. A medicao crua fica no probe vqex.py (ctypes VirtualQueryEx) e o modulo
// so' normaliza; nada aqui escreve no alvo (nenhum WriteProcessMemory).
//
// E4 (honestidade de observacao):
//   - MODULOS: fonte CANONICA unica (EnumProcessModulesEx) com total x retornado x truncamento; hash do
//     arquivo quando viavel; `signed` distingue unverified | verified | invalid | unavailable — nunca
//     `signed:null` sem explicacao; lista parcial NUNCA apresentada como completa.
//   - HEAP: e' PROXY (private+commit+rw) e agora se chama heap_proxy com method=virtual_query_proxy;
//     nao e' HeapWalk e nao se chama HeapWalk.
'use strict';
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const SEC = require('./security.js');
const FR = require('./freshness.js');
const MODS = require('./modules.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
const MEM = path.join(HV_ROOT, 'hv_mem.exe');
const PROBE = path.join(REPO, 'roblox/tool/probes/vqex.py');

function lastJson(raw) {
  const lines = String(raw || '').split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
  if (!lines.length) return null;
  try { return JSON.parse(lines[lines.length - 1]); } catch (e) { return null; }
}

// regioes: probe ctypes (VirtualQueryEx). timeout curto: enumeracao medida em ~126 ms para 4.742 regioes.
function regionsOf(pid, opts) {
  const o = opts || {};
  const t0 = Date.now();
  const args = [PROBE, String(pid), '--max-regions', String(Number.isFinite(o.max_regions) ? o.max_regions : 400)];
  if (o.filter) args.push('--filter', String(o.filter));
  const r = spawnSync(HVPY, args, { encoding: 'utf8', windowsHide: true, timeout: 20000, maxBuffer: 1 << 27, cwd: REPO });
  const j = lastJson(String(r.stdout || ''));
  const ms = Date.now() - t0;
  if (!j || !j.ok) {
    return { ok: false, basis: 'unavailable', error: (j && j.error) || String(r.stderr || r.error || 'probe sem JSON').slice(0, 200), ms };
  }
  return Object.assign({ basis: 'measured', ms }, j);
}

// enrichModules: hash quando viavel (orcamento declarado) + status de assinatura honesto
function enrichModules(list) {
  const t0 = Date.now();
  let hashed_n = 0, hash_ms = 0, budget_hit = false;
  const out = [];
  for (const m of list || []) {
    let hash = null, hash_basis = 'unverified', hash_why = null;
    const p = m.path || null;
    if (!p) { hash_basis = 'unavailable'; hash_why = 'sem caminho do modulo'; }
    else if (hash_ms > MODS.HASH_BUDGET_MS) { budget_hit = true; hash_basis = 'unverified'; hash_why = 'orcamento de hash estourou (' + MODS.HASH_BUDGET_MS + ' ms)'; }
    else {
      const h = MODS.hashFile(p);
      hash_ms += h.ms || 0;
      if (h.value) { hash = h.value; hash_basis = 'measured'; hashed_n++; }
      else { hash_basis = h.basis; hash_why = h.why || null; }
    }
    out.push({ name: m.name, base: m.base, size: m.size, path: p,
      hash, hash_basis, hash_why,
      signed: p ? 'unverified' : 'unavailable',
      signed_basis: p ? 'authenticode nao verificado por modulo (custo; o exe principal tem verificacao dedicada)' : 'sem caminho do modulo' });
  }
  return { modules: out, hashing: { hashed_n, hash_ms, budget_ms: MODS.HASH_BUDGET_MS, budget_hit }, ms: Date.now() - t0 };
}

// modulos canonicos: usa a lista do MESMO probe (reg) quando disponivel; senao pede so' a lista
function modulesOf(pid, reg) {
  if (!pid) return { ok: false, basis: 'unavailable', error: 'sem pid', modules: [], total: null, returned: 0, truncated: null, truncation_reason: null };
  let raw = null, total = null, truncated = null, truncation_reason = null, source = null;
  if (reg && reg.ok && Array.isArray(reg.modules) && reg.modules.length) {
    raw = reg.modules;
    total = reg.modules_total === undefined ? raw.length : reg.modules_total;
    truncated = !!reg.modules_truncated;
    source = 'EnumProcessModulesEx (probe vqex.py, mesma chamada das regioes)';
  } else {
    const l = MODS.list(pid, { hash: false });
    if (!l.ok) return { ok: false, basis: 'unavailable', error: l.error, modules: [], total: null, returned: 0, truncated: null, truncation_reason: null };
    raw = l.modules;
    total = l.total;
    truncated = l.truncated;
    source = l.source;
  }
  truncation_reason = truncated ? 'EnumProcessModulesEx retornou mais modulos que o teto de 2048 do buffer' : null;
  const en = enrichModules(raw);
  return { ok: true, basis: 'measured', source, modules: en.modules, returned: en.modules.length,
    total: total === null || total === undefined ? en.modules.length : total, truncated, truncation_reason,
    hashing: en.hashing, hash_ms: en.ms };
}

// assinatura do EXE principal: verified | invalid | unavailable (nunca null sem explicacao)
function exeSignature(exe) {
  if (!exe) return { basis: 'unavailable', signed_state: 'unavailable', why: 'sem caminho de exe' };
  try {
    const r = spawnSync('powershell', ['-NoProfile', '-NonInteractive', '-Command',
      'try { $s = Get-AuthenticodeSignature -FilePath "' + String(exe).replace(/"/g, '`"') + '"; ' +
      'Write-Output ("STATUS=" + $s.Status) } catch { Write-Output "STATUS=Unavailable" }'],
      { encoding: 'utf8', windowsHide: true, timeout: 20000 });
    const m = /STATUS=(\w+)/.exec(String(r.stdout || ''));
    if (!m) return { basis: 'unavailable', signed_state: 'unavailable', why: 'Get-AuthenticodeSignature sem status' };
    const status = m[1];
    const state = status === 'Valid' ? 'verified' : (status === 'Unavailable' ? 'unavailable' : 'invalid');
    return { basis: 'measured', status, signed: status === 'Valid', signed_state: state, file: path.basename(String(exe)),
      note: state === 'verified' ? 'assinatura verificada pelo Windows' : 'status=' + status };
  } catch (e) { return { basis: 'unavailable', signed_state: 'unavailable', why: String((e && e.message) || e).slice(0, 140) }; }
}

// mitigacoes efetivas do processo alvo (fonte unica: security.collectMitigations)
async function surface(o) {
  const opt = o || {};
  const t0 = Date.now();
  const target = opt.target || null;
  const pid = target && target.components ? target.components.pid : (opt.pid || null);
  if (!pid) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_TARGET_NOT_BOUND', target_present: false,
      tool: 'hv_surface', read_only: true, target_touched: false,
      destrava: 'abrir o cliente e medir com hv_target/hv_smap' };
  }
  const [mit, reg] = await Promise.all([
    SEC.collectMitigations(pid),
    Promise.resolve(regionsOf(pid, { max_regions: opt.max_regions, filter: opt.filter })),
  ]);
  const mods = modulesOf(pid, reg);
  const sig = exeSignature(target && target.exe_path ? target.exe_path : null);
  const s = (mit.ok && mit.summary) || null;
  const mitigations = {
    cfg: s ? s.cfg : null,
    acg: s ? s.block_dynamic_code : null,
    cig: s ? s.microsoft_signed_only : null,
    strict_handle: s ? s.strict_handle : null,
    dep: s ? s.dep : null,
    aslr_high_entropy: s ? s.aslr_high_entropy : null,
    prefer_system32: s ? s.prefer_system32 : null,
    win32k_system_calls_off: s ? s.win32k_system_calls_off : null,
    basis: s ? 'measured' : 'unavailable',
    source: 'Get-ProcessMitigation -Id ' + pid + (s ? '' : ' (falhou: ' + String(mit.error || '?').slice(0, 100) + ')'),
    definitions: { cfg: 'CFG.Enable', acg: 'DynamicCode.BlockDynamicCode', cig: 'BinarySignature.MicrosoftSignedOnly' },
  };
  const hp = reg.ok && reg.heap ? reg.heap : null;
  const out = {
    ok: true, exit: 0, verdict: 'ok', tool: 'hv_surface', read_only: true, target_touched: false,
    target_id: target ? target.target_id : null, target_kind: (target && target.kind) || null, pid,
    mitigations,
    regions_basis: reg.basis,
    regions_total: reg.ok ? reg.regions_total : null,
    regions_commit_bytes: reg.ok ? reg.regions_commit_bytes : null,
    regions: reg.ok ? reg.regions : [],
    regions_truncated: reg.ok ? !!reg.truncated : null,
    regions_filter: reg.ok ? reg.filter : (opt.filter || 'all'),
    counts: reg.ok ? reg.counts : null,
    writable_executable: reg.ok ? reg.writable_executable : [],
    writable_executable_n: reg.ok ? (reg.writable_executable || []).length : null,
    modules: mods.ok ? mods.modules : [],
    modules_n: mods.ok ? mods.returned : null,
    modules_total: mods.ok ? mods.total : null,
    modules_truncated: mods.ok ? !!mods.truncated : null,
    modules_truncation_reason: mods.ok ? (mods.truncation_reason || null) : null,
    modules_hashing: mods.ok ? mods.hashing : null,
    modules_basis: mods.basis,
    modules_source: mods.source || null,
    signature: sig,
    // E4: heap e' PROXY explicito (private+commit+rw); HeapWalk exigiria suspender as threads do alvo.
    heap_proxy: hp ? { regions: hp.regions, private_commit_rw_bytes: hp.committed_bytes, method: 'virtual_query_proxy',
      basis: 'measured', note: 'proxy: private+commit+rw — NAO e HeapWalk' }
      : { regions: null, private_commit_rw_bytes: null, method: 'virtual_query_proxy', basis: 'unavailable', error: reg.error || null },
    error: reg.ok ? undefined : 'SURFACE_REGIOES_INDISPONIVEIS',
    detail: reg.ok ? undefined : reg.error,
    wall_ms: Date.now() - t0,
    freshness: FR.cacheState({ value: pid, source: 'live', captured_at: Date.now(), ttl_ms: 3000 }),
  };
  return out;
}

module.exports = { surface, regionsOf, modulesOf, enrichModules, exeSignature, PROBE };
