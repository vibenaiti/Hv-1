// surface.js — v1.62 E3: SUPERFICIE DO ALVO (read-only): mitigacoes, regioes, modulos, heap.
//
// Regra que isto fecha: o operador precisava cruzar Get-ProcessMitigation + protmap + modules na mao, e o
// protmap e' AGREGADO (nao da base/size por regiao). Aqui a medicao crua fica no probe vqex.py (ctypes
// VirtualQueryEx) e o modulo so' normaliza; nada aqui escreve no alvo (nenhum WriteProcessMemory).
//
// Honestidade: mitigacao nao medida sai `null` com `basis:"unavailable"`; modulo sem assinatura verificada
// sai `signed:null`. Nunca inventa CFG/ACG/CIG nem "assinado".
'use strict';
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const SEC = require('./security.js');
const FR = require('./freshness.js');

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

function modulesOf(pid) {
  if (!pid) return { ok: false, basis: 'unavailable', error: 'sem pid' };
  try {
    const out = spawnSync(MEM, ['modules', String(pid)], { encoding: 'utf8', windowsHide: true, timeout: 30000, maxBuffer: 1 << 24 });
    const j = lastJson(String(out.stdout || ''));
    if (!j || !j.ok) return { ok: false, basis: 'unavailable', error: (j && j.error) || 'hv_mem modules sem JSON' };
    return { ok: true, basis: 'measured', modules: (j.modules || []).map((m) => ({ name: m.name, base: m.base, size: m.size, signed: null, signed_basis: 'unavailable' })) };
  } catch (e) { return { ok: false, basis: 'unavailable', error: String((e && e.message) || e).slice(0, 160) }; }
}

// assinatura do EXE principal (1 chamada). Modulos individuais ficam signed:null (nao inventa).
function exeSignature(exe) {
  if (!exe) return { basis: 'unavailable', why: 'sem caminho de exe' };
  try {
    const r = spawnSync('powershell', ['-NoProfile', '-NonInteractive', '-Command',
      'try { $s = Get-AuthenticodeSignature -FilePath "' + String(exe).replace(/"/g, '`"') + '"; ' +
      'Write-Output ("STATUS=" + $s.Status) } catch { Write-Output "STATUS=Unavailable" }'],
      { encoding: 'utf8', windowsHide: true, timeout: 20000 });
    const m = /STATUS=(\w+)/.exec(String(r.stdout || ''));
    if (!m) return { basis: 'unavailable', why: 'Get-AuthenticodeSignature sem status' };
    const status = m[1];
    return { basis: 'measured', status, signed: status === 'Valid', file: path.basename(String(exe)),
      note: status === 'Valid' ? 'assinatura verificada pelo Windows' : 'status=' + status };
  } catch (e) { return { basis: 'unavailable', why: String((e && e.message) || e).slice(0, 140) }; }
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
  const mods = (reg.ok && Array.isArray(reg.modules) && reg.modules.length)
    ? { ok: true, basis: reg.modules_basis, modules: reg.modules.map((m) => ({ name: m.name, base: m.base, size: m.size, signed: null, signed_basis: 'unavailable' })) }
    : modulesOf(pid);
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
  const out = {
    ok: true, exit: 0, verdict: 'ok', tool: 'hv_surface', read_only: true, target_touched: false,
    target_id: target ? target.target_id : null, pid,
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
    modules_n: mods.ok ? mods.modules.length : null,
    modules_basis: mods.basis,
    signature: sig,
    heap: reg.ok ? reg.heap : { basis: 'unavailable', error: reg.error || null },
    error: reg.ok ? undefined : 'SURFACE_REGIOES_INDISPONIVEIS',
    detail: reg.ok ? undefined : reg.error,
    wall_ms: Date.now() - t0,
    freshness: FR.cacheState({ value: pid, source: 'live', captured_at: Date.now(), ttl_ms: 3000 }),
  };
  return out;
}

module.exports = { surface, regionsOf, modulesOf, exeSignature, PROBE };