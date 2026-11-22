// crash_analyze.js — v1.60 E1: ANALISE ESTRUTURADA DE CRASH (bugcheck + !analyze) para a tool hv_crash_analyze.
//
// Defeito medido que isto fecha: hv_crash so' LISTAVA arquivos. O operador tinha de rodar wevtutil e
// "kd -z <dump> -c '!analyze -v'" na mao para descobrir P2=0, P3 fora de modulo e PROCESS=System.
// Aqui a saida e' o contrato estruturado: bugcheck{code,name,parameters}, process, faulting_module,
// stack_summary, loaded_modules (modulos da pilha), evidence{dump_path,kd_output_path,event_log_refs}
// e classification{likely_cause,confidence,action} — SEM inventar causa raiz.
//
// Regras:
//  - kd ausente -> analysis_status:"unavailable" e os dados brutos preservados (nunca "sem problema");
//  - kd presente mas sem simbolos -> "partial" (o code e os parametros continuam validos);
//  - a analise entra no ledger como kind=crash_analysis e NAO refuta rota nenhuma automaticamente.
'use strict';
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const FR = require('./freshness.js');
const L = require('./ledger.js');
const TEL = require('./telemetry.js');
const SEC = require('./security.js');
const TG = require('./target.js');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const OUTDIR = process.env.HV2OUT || path.join(HV_ROOT, 'hv2out');
const CACHE_DIR = path.join(OUTDIR, 'crash-cache');
const LOCAL = process.env.LOCALAPPDATA || path.join(process.env.USERPROFILE || 'C:\\Users\\Administrator', 'AppData', 'Local');
const SYMBOL_PATH = process.env._NT_SYMBOL_PATH || ('srv*' + path.join(HV_ROOT, 'symbols') + '*https://msdl.microsoft.com/download/symbols');
const CACHE_TTL_MS = 30 * 24 * 3600 * 1000;

// tabela pequena e declarada: codigo desconhecido sai como "UNKNOWN_0x..." (nunca um nome inventado)
const BUGCHECK_NAMES = {
  0x0a: 'IRQL_NOT_LESS_OR_EQUAL', 0x1e: 'KMODE_EXCEPTION_NOT_HANDLED', 0x3b: 'SYSTEM_SERVICE_EXCEPTION',
  0x50: 'PAGE_FAULT_IN_NONPAGED_AREA', 0x7e: 'SYSTEM_THREAD_EXCEPTION_NOT_HANDLED', 0x8e: 'KERNEL_MODE_EXCEPTION_NOT_HANDLED',
  0x9f: 'DRIVER_POWER_STATE_FAILURE', 0xa: 'IRQL_NOT_LESS_OR_EQUAL', 0xc2: 'BAD_POOL_CALLER', 0xc4: 'DRIVER_VERIFIER_DETECTED_VIOLATION',
  0xc5: 'DRIVER_CORRUPTED_EXPOOL', 0xd1: 'DRIVER_IRQL_NOT_LESS_OR_EQUAL', 0xef: 'CRITICAL_PROCESS_DIED', 0x101: 'CLOCK_WATCHDOG_TIMEOUT',
  0x109: 'CRITICAL_STRUCTURE_CORRUPTION', 0x124: 'WHEA_UNCORRECTABLE_ERROR', 0x133: 'DPC_WATCHDOG_VIOLATION',
  0x139: 'KERNEL_SECURITY_CHECK_FAILURE', 0x1a: 'MEMORY_MANAGEMENT', 0x4e: 'PFN_LIST_CORRUPT',
  0x7f: 'UNEXPECTED_KERNEL_MODE_TRAP', 0xbe: 'ATTEMPTED_WRITE_TO_READONLY_MEMORY', 0xfc: 'ATTEMPTED_EXECUTE_OF_NOEXECUTE_MEMORY',
};
function bugcheckName(code) {
  if (!code) return null;
  const n = Number(normCode(code));
  if (!Number.isFinite(n)) return null;
  return BUGCHECK_NAMES[n] || 'UNKNOWN_' + normCode(code);
}

// 0x00000050 e 0x50 sao o MESMO codigo: normaliza antes de comparar (bug medido: kd x eventlog
// davam "DIVERGENCIA" por causa dos zeros a' esquerda).
function normCode(code) {
  if (code === null || code === undefined) return null;
  const s = String(code).trim().toLowerCase().replace(/^0x/, '');
  if (!/^[0-9a-f]+$/.test(s)) return null;
  return '0x' + parseInt(s, 16).toString(16);
}

function findKd() {
  const cands = [
    process.env.HV_KD,
    'C:\\Program Files (x86)\\Windows Kits\\10\\Debuggers\\x64\\kd.exe',
    'C:\\Program Files\\Windows Kits\\10\\Debuggers\\x64\\kd.exe',
    'C:\\Program Files (x86)\\Windows Kits\\10\\Debuggers\\x64\\cdb.exe',
  ].filter(Boolean);
  for (const c of cands) { try { if (fs.existsSync(c)) return c; } catch (e) { /* segue */ } }
  return null;
}

// ---------------------------------------------------------------- indice de crashes
function dumpEntry(p, kind) {
  const st = fs.statSync(p);
  const crash_id = 'crash_' + crypto.createHash('sha1').update(kind + '|' + p.toLowerCase() + '|' + st.size + '|' + Math.round(st.mtimeMs)).digest('hex').slice(0, 12);
  return { crash_id, kind, path: p, file: path.basename(p), bytes: st.size, mtime: st.mtime.toISOString(), mtime_ms: st.mtimeMs };
}

function clientCrashFiles() {
  const out = [];
  for (const dir of [path.join(LOCAL, 'Roblox', 'logs', 'crashes'), path.join(HV_ROOT, 'crash')]) {
    try {
      for (const f of fs.readdirSync(dir)) {
        if (!/\.(dmp|json)$/i.test(f)) continue;
        if (/^exc-.*\.json$/i.test(f)) continue;   // registros do payload entram como evento, nao como dump
        const p = path.join(dir, f);
        try { out.push(dumpEntry(p, 'client_crash')); } catch (e) { /* arquivo sumiu */ }
      }
    } catch (e) { /* diretorio ausente */ }
  }
  return out;
}

function payloadCrashRecords() {
  const out = [];
  try {
    for (const f of fs.readdirSync(path.join(HV_ROOT, 'crash'))) {
      if (!/^exc-.*\.json$/.test(f)) continue;
      const p = path.join(HV_ROOT, 'crash', f);
      let j = null; try { j = JSON.parse(fs.readFileSync(p, 'utf8')); } catch (e) { /* json torto */ }
      const st = fs.statSync(p);
      out.push({ crash_id: 'crash_' + crypto.createHash('sha1').update('payload|' + p.toLowerCase()).digest('hex').slice(0, 12),
        kind: 'payload_exception', path: p, file: f, mtime: st.mtime.toISOString(), mtime_ms: st.mtimeMs, record: j });
    }
  } catch (e) { /* ausente */ }
  return out;
}

async function crashIndex(now) {
  const md = SEC.collectMinidumps();
  const bug = await SEC.collectBugchecks(now, 30 * 24 * 3600 * 1000);
  const dumps = md.dumps.map((d) => ({ crash_id: 'crash_' + crypto.createHash('sha1').update('dump|' + d.path.toLowerCase() + '|' + d.bytes + '|' + Math.round(d.mtime_ms)).digest('hex').slice(0, 12),
    kind: 'kernel_dump', path: d.path, file: d.file, bytes: d.bytes, mtime: d.mtime, mtime_ms: d.mtime_ms, age_ms: d.age_ms }));
  return { dumps: dumps.concat(clientCrashFiles()).sort((a, b) => b.mtime_ms - a.mtime_ms), bugchecks: bug, payload: payloadCrashRecords() };
}

// casa dump <-> evento 1001 pelo tempo (o 1001 e' escrito no boot seguinte) e confirma pelo codigo quando kd roda
function matchBugcheck(entry, bug) {
  if (!entry || !bug || !bug.events || !bug.events.length) return null;
  let best = null;
  for (const e of bug.events) {
    if (!e.at_utc) continue;
    const dt = Math.abs(Date.parse(e.at_utc) - entry.mtime_ms);
    if (dt <= 15 * 60 * 1000 && (!best || dt < best.dt)) best = { e, dt };
  }
  return best ? Object.assign({}, best.e, { match_delta_ms: best.dt, match_by: 'tempo (<=15 min)' }) : null;
}

// ---------------------------------------------------------------- parse do kd
function parseKd(txt) {
  const t = String(txt || '');
  const one = (re) => { const m = re.exec(t); return m ? m[1].trim() : null; };
  const kdCode = one(/^BUGCHECK_CODE:\s+([0-9a-fA-F]+)\s*$/m);
  const bugcheck = {
    code: kdCode ? normCode(kdCode) : null,
    p1: one(/^BUGCHECK_P1:\s+([0-9a-fA-F`]+)\s*$/m),
    p2: one(/^BUGCHECK_P2:\s+([0-9a-fA-F`]+)\s*$/m),
    p3: one(/^BUGCHECK_P3:\s+([0-9a-fA-F`]+)\s*$/m),
    p4: one(/^BUGCHECK_P4:\s+([0-9a-fA-F`]+)\s*$/m),
  };
  const out = {
    bugcheck,
    process: one(/^PROCESS_NAME:\s+(.+)$/m),
    module_name: one(/^MODULE_NAME:\s+(.+)$/m),
    image_name: one(/^IMAGE_NAME:\s+(.+)$/m),
    symbol_name: one(/^SYMBOL_NAME:\s+(.+)$/m),
    failure_bucket: one(/^FAILURE_BUCKET_ID:\s+(.+)$/m),
    failure_id_hash: one(/^FAILURE_ID_HASH:\s+(.+)$/m),
    probably_caused_by: one(/^Probably caused by\s*:\s*(.+)$/m),
    os_version: one(/^OS_VERSION:\s+(.+)$/m),
    trap_frame: one(/^TRAP_FRAME:\s+([0-9a-fA-F`]+)/m),
    stack: [],
  };
  const si = t.indexOf('STACK_TEXT:');
  if (si >= 0) {
    const lines = t.slice(si + 'STACK_TEXT:'.length).split(/\r?\n/);
    for (const line of lines) {
      if (!line.trim()) { if (out.stack.length) break; else continue; }
      if (/^[A-Z_]+:/.test(line.trim())) break;
      const m = /^([0-9a-fA-F`]+)\s+([0-9a-fA-F`]+)\s*:\s*(.*)$/.exec(line.trim());
      if (!m) { if (out.stack.length) break; else continue; }
      const tail = m[3];
      const parts = tail.split(/\s*:\s*/);
      const where = parts[parts.length - 1].trim();
      const mod = /^([A-Za-z0-9_.-]+)!(.+)$/.exec(where);
      out.stack.push({ addr: m[1], ret: m[2], where, module: mod ? mod[1] : null, symbol: mod ? mod[2] : null, in_module: !!mod });
      if (out.stack.length >= 20) break;
    }
  }
  out.stack_modules = [...new Set(out.stack.filter((f) => f.module).map((f) => f.module))];
  return out;
}

function symOffset(symbol) {
  if (!symbol) return null;
  // kd imprime offset HEX com ou sem prefixo 0x: "nt!MmAccessFault+0x400" e "nt!MiSystemFault+169c51".
  // Exigir "0x" fazia o offset grande (1,48 MB) virar 0 e a confianca do modulo sair "medium" por engano.
  const m = /\+0?x?([0-9a-f]+)$/i.exec(symbol);
  return m ? parseInt(m[1], 16) : 0;
}

// ---------------------------------------------------------------- classificacao (PURA)
// Nao inventa causa: cada conclusao cita o sinal medido que a sustenta.
function classify(sig) {
  const s = sig || {};
  const code = s.code ? String(s.code).toLowerCase() : null;
  const p4 = s.params && s.params.p4 ? String(s.params.p4).toLowerCase() : null;
  const access = p4 === '1' ? 'write' : p4 === '2' || p4 === '8' ? 'execute' : p4 === '0' ? 'read' : 'unknown';
  const signals = [];
  const p3n = s.params && s.params.p3 ? String(s.params.p3).replace(/[`']/g, '').toLowerCase() : null;
  const stackModules = s.stack_modules || s.loaded_modules || [];
  const sysModules = stackModules.filter((m) => /^(nv|amd|igd|rt|e1|ndis|tcpip|http|win32k|dxgkrnl|usb|hid|acpi|pci|stor|disk|volmgr|ntfs|fltmgr|wdf|hv|kd)/i.test(m));
  const ipFrame = p3n ? (() => {
    const canon = (x) => String(x || '').replace(/[`']/g, '').toLowerCase().replace(/^0x/, '');
    const cands = (s.stack || []).filter((f) => {
      const w = canon(f.where), a = canon(f.addr), r = canon(f.ret);
      return (w && w === p3n) || (a && a === p3n) || (r && r === p3n);
    });
    // kd imprime o endereco CRU (0x...) quando ele nao pertence a modulo nenhum; esse frame e' a
    // evidencia mais forte de execucao fora de imagem. Se so' houver frame nomeado, usa ele.
    return cands.find((f) => !f.in_module) || cands[0] || null;
  })() : null;
  const ipInModule = ipFrame ? !!ipFrame.in_module : (s.faulting_frame_in_module === undefined ? null : s.faulting_frame_in_module);
  const off = symOffset(s.symbol_name || s.probably_caused_by);
  const symPlausible = off === null ? null : off <= 0x20000;
  const proc = String(s.process || '').toLowerCase();
  const mod = String(s.module_name || s.faulting_frame_module || '').toLowerCase();
  const caused = String(s.probably_caused_by || '').toLowerCase();

  if (access !== 'unknown') signals.push({ name: 'acesso', value: access, evidence: 'BUGCHECK_P4=' + p4 });
  if (code === '0x50' && s.params && String(s.params.p2) === '0') signals.push({ name: 'p2_zero', value: true, evidence: 'BUGCHECK_P2=0: endereco de leitura/escrita/execucao nulo ou nao mapeado' });
  if (ipInModule === false) signals.push({ name: 'ip_fora_de_modulo', value: true, evidence: 'o frame do IP de falha nao tem modulo!simbolo (endereco nao pertence a imagem carregada)' });
  if (symPlausible === false) signals.push({ name: 'offset_de_simbolo_implausivel', value: off, evidence: `simbolo+0x${off.toString(16)} excede o tamanho plausivel de uma funcao: atribuicao de modulo NAO confiavel` });
  if (/^(nt|ntoskrnl|ntkrnlmp)$/i.test(mod) && symPlausible === false) signals.push({ name: 'modulo_nt_por_simbolo_frouxo', value: true, evidence: 'MODULE_NAME=nt veio de simbolo com offset implausivel' });

  let cause = 'unknown', conf = 'low', action = 'investigate', why = [];
  const isTargetProc = /robloxplayerbeta/.test(proc) || /roblox/.test(proc);
  const driverNamed = /\.sys/.test(caused) || /\.sys$/.test(mod) || sysModules.length > 0;
  if (isTargetProc) {
    cause = 'target'; conf = 'medium'; why.push('processo de falha e o cliente Roblox');
    action = 'safe_to_retry';
  } else if (proc === 'system' && access === 'execute' && ipInModule === false) {
    cause = 'memory'; conf = 'low';
    why.push('System tentou EXECUTAR um endereco que nao pertence a modulo conhecido (fluxo de controle corrompido)');
    why.push('um modulo de kernel pode ter corrompido a pilha/retorno, mas a analise NAO nomeia driver');
  } else if (driverNamed && access !== 'execute') {
    cause = 'driver'; conf = symPlausible === false ? 'low' : 'medium';
    why.push('ha' + ' modulo de driver na pilha/causa provavel');
  }
  if (s.kdnet_enabled === true || s.hvci_conflict === true) { signals.push({ name: 'ambiente_debug', value: true, evidence: 'kdnet/hvci em estado que altera timing' }); if (cause === 'unknown') cause = 'environment'; }
  return {
    likely_cause: cause, confidence: conf, action,
    applied: false, route_touched: false,
    reason: why.length ? why.join('; ') : 'sem sinal suficiente para nomear causa (nao invente: investigue com a pilha e os parametros acima)',
    signals,
    code_known: !!code,
  };
}

// ---------------------------------------------------------------- analise
async function analyze(a) {
  const opt = a || {};
  const t0 = Date.now();
  const now = Date.now();
  const idx = await crashIndex(now);
  const sinceMs = Number.isFinite(opt.since_min) ? Number(opt.since_min) * 60000 : 7 * 24 * 3600 * 1000;

  let entry = null;
  if (opt.crash_id) entry = idx.dumps.find((d) => d.crash_id === opt.crash_id) || null;
  if (!entry && opt.dump) {
    const want = String(opt.dump).toLowerCase();
    entry = idx.dumps.find((d) => d.path.toLowerCase() === want || d.file.toLowerCase() === want) || null;
    if (!entry && fs.existsSync(opt.dump)) { try { entry = dumpEntry(opt.dump, 'kernel_dump'); } catch (e) { entry = null; } }
    if (!entry) {
      // caminho pedido EXPLICITAMENTE e inexistente nao cai para "o mais recente": seria analisar
      // outro crash e devolver ok (falso positivo medido no gate).
      return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_crash_analyze', error: 'ERROR_ARTEFATO_AUSENTE',
        analysis_status: 'unavailable', dump: opt.dump, target_touched: false,
        destrava: 'informar um .dmp existente (C:\\Windows\\Minidump\\*.dmp) ou usar crash_id/since_min' };
    }
  }
  if (!entry && opt.crash_id) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_crash_analyze', error: 'ERROR_CRASH_ID_DESCONHECIDO',
      crash_id: opt.crash_id, analysis_status: 'unavailable', target_touched: false,
      destrava: 'listar com hv_crash ou usar since_min para escolher o crash mais recente' };
  }
  if (!entry) entry = idx.dumps.find((d) => (now - d.mtime_ms) <= sinceMs) || null;

  if (!entry) {
    const ev = idx.bugchecks.ok && idx.bugchecks.latest ? idx.bugchecks.latest : null;
    const base = {
      ok: true, tool: 'hv_crash_analyze', analysis_status: 'unavailable',
      crash_id: ev ? 'crash_' + crypto.createHash('sha1').update('evt|' + (ev.evidence_ref || '')).digest('hex').slice(0, 12) : null,
      bugcheck: ev ? { code: ev.code, name: bugcheckName(ev.code), parameters: { p1: ev.params[0] || null, p2: ev.params[1] || null, p3: ev.params[2] || null, p4: ev.params[3] || null } } : null,
      process: null, faulting_module: null, stack_summary: [], loaded_modules: [],
      evidence: { dump_path: null, kd_output_path: null, event_log_refs: ev ? [ev.evidence_ref] : [] },
      classification: { likely_cause: 'unknown', confidence: 'low', action: 'investigate', applied: false, route_touched: false,
        reason: 'nenhum dump no intervalo e nenhum evento de bugcheck: NAO sei o que houve' },
      analysis_notes: ["sem dump e sem bugcheck no intervalo: analysis_status=unavailable (ausencia de dado nao e' ausencia de problema)"],
      wall_ms: Date.now() - t0, target_id: null, target_present: false,
    };
    TEL.emit('crash_analysis', { crash_id: base.crash_id, analysis_status: 'unavailable', bugcheck_code: null, duration_ms: base.wall_ms });
    return base;
  }

  const kd = findKd();
  const bc = matchBugcheck(entry, idx.bugchecks);
  const notes = [];
  let parsed = null, kdOut = null, status = 'unavailable', kdErr = null, kdMs = null, cached = false;

  // cache por identidade do dump (size+mtime): analise de dump e' imutavel
  fs.mkdirSync(CACHE_DIR, { recursive: true });
  const cacheFile = path.join(CACHE_DIR, entry.crash_id + '.json');
  if (!opt.refresh) {
    try {
      const c = JSON.parse(fs.readFileSync(cacheFile, 'utf8'));
      if (c && c.dump && c.dump.bytes === entry.bytes && c.dump.mtime === entry.mtime && c.parsed) {
        parsed = c.parsed; status = c.analysis_status; kdOut = c.kd_output_path; kdErr = c.kd_error || null; kdMs = c.kd_ms || null;
        cached = true;
        notes.push('analise reusada do cache (dump inalterado: ' + entry.bytes + ' B, mtime ' + entry.mtime + ')');
      }
    } catch (e) { /* sem cache */ }
  }

  if (!parsed && opt.skip_kd === true) {
    notes.push('skip_kd=true: analise do dump NAO executada a pedido; bugcheck vem do evento 1001 (dados brutos preservados)');
    status = 'unavailable';
  } else if (!parsed && kd) {
    const outFile = path.join(OUTDIR, 'kd-' + entry.crash_id + '.txt');
    try { fs.rmSync(outFile, { force: true }); } catch (e) { /* nao existia */ }
    const t1 = Date.now();
    const r = await SEC.ax(kd, ['-z', entry.path, '-c', '!analyze -v;q', '-logo', outFile],
      { timeout_ms: Number.isFinite(opt.kd_timeout_ms) ? opt.kd_timeout_ms : 120000, max: 1 << 20,
        env: Object.assign({}, process.env, { _NT_SYMBOL_PATH: SYMBOL_PATH }) });
    kdMs = Date.now() - t1;
    let txt = '';
    try { txt = fs.readFileSync(outFile, 'utf8'); } catch (e) { txt = String(r.out || ''); }
    kdOut = fs.existsSync(outFile) ? outFile : null;
    parsed = parseKd(txt);
    if (parsed.bugcheck.code) status = txt.includes('Loading Kernel Symbols') && !parsed.process ? 'partial' : 'ok';
    else status = txt.trim().length ? 'partial' : 'unavailable';
    if (r.exit !== 0) {
      kdErr = 'kd exit ' + r.exit + (r.error ? ' (' + r.error + ')' : '');
      if (!parsed.bugcheck.code) status = 'unavailable';
    }
    fs.writeFileSync(cacheFile, JSON.stringify({ crash_id: entry.crash_id, dump: { bytes: entry.bytes, mtime: entry.mtime, path: entry.path },
      parsed, analysis_status: status, kd_output_path: kdOut, kd_error: kdErr, kd_ms: kdMs, analyzed_at: new Date().toISOString() }, null, 1));
  } else if (!parsed && !kd) {
    notes.push('kd.exe NAO encontrado (procurado em Windows Kits/10/Debuggers): analysis_status=unavailable, dados brutos preservados');
    status = 'unavailable';
  }

  // bugcheck: kd manda (dump e' a fonte primaria); evento 1001 cobre o que kd nao viu
  const kdCode = parsed && parsed.bugcheck ? parsed.bugcheck.code : null;
  const bcCode = normCode(bc && bc.code);
  const code = kdCode || bcCode || null;
  const params = kdCode
    ? { p1: parsed.bugcheck.p1, p2: parsed.bugcheck.p2, p3: parsed.bugcheck.p3, p4: parsed.bugcheck.p4 }
    : { p1: bc ? bc.params[0] : null, p2: bc ? bc.params[1] : null, p3: bc ? bc.params[2] : null, p4: bc ? bc.params[3] : null };
  if (kdCode && bcCode && kdCode !== bcCode) notes.push('DIVERGENCIA: kd=' + kdCode + ' x eventlog=' + bcCode + ' (casamento por tempo pode estar errado)');

  const faultingModule = (parsed && (parsed.module_name || parsed.image_name)) || null;
  const symOff = parsed ? symOffset(parsed.symbol_name || parsed.probably_caused_by) : null;
  const symPlausible = symOff === null ? null : symOff <= 0x20000;
  const faultBasis = faultingModule
    ? ('kd MODULE_NAME/IMAGE_NAME' + (symPlausible === false
      ? ` — ATENCAO: simbolo+0x${symOff.toString(16)} e' implausivel (funcao nao tem esse tamanho), a atribuicao de modulo NAO e' confiavel`
      : ''))
    : 'nenhuma evidencia nomeia modulo';
  const sig = {
    code, params,
    // WER 1001 NAO carrega o processo: sem kd, process e' null (nunca "System" por suposicao)
    process: (parsed && parsed.process) || null,
    module_name: parsed && parsed.module_name, symbol_name: parsed && parsed.symbol_name,
    probably_caused_by: parsed && parsed.probably_caused_by,
    stack: parsed ? parsed.stack : [], stack_modules: parsed ? parsed.stack_modules : [],
    kdnet_enabled: null,
  };
  const cls = classify(sig);
  cls.signals.push({ name: 'fonte_do_processo', value: sig.process, evidence: parsed && parsed.process ? 'kd PROCESS_NAME' : 'WER 1001 nao carrega processo' });
  if (bc && bc.match_delta_ms !== undefined) cls.signals.push({ name: 'casamento_dump_evento', value: bc.match_delta_ms, evidence: `delta ${Math.round(bc.match_delta_ms / 1000)} s entre mtime do dump e SystemTime do 1001` });

  const out = {
    ok: true, tool: 'hv_crash_analyze', analysis_status: status, cached,
    crash_id: entry.crash_id,
    bugcheck: { code, name: bugcheckName(code), parameters: params },
    process: sig.process,
    faulting_module: faultingModule || 'unknown',
    faulting_module_basis: faultBasis,
    faulting_module_confidence: faultingModule ? (symPlausible === false ? 'low' : 'medium') : 'none',
    stack_summary: (parsed ? parsed.stack : []).slice(0, 12),
    loaded_modules: (parsed ? parsed.stack_modules : []),
    loaded_modules_note: 'modulos que aparecem na pilha do crash (lista completa de drivers fica em security.drivers)',
    kd: parsed ? { symbol_name: parsed.symbol_name, failure_bucket: parsed.failure_bucket, failure_id_hash: parsed.failure_id_hash,
      probably_caused_by: parsed.probably_caused_by, os_version: parsed.os_version, trap_frame: parsed.trap_frame } : null,
    evidence: {
      dump_path: entry.path, dump_bytes: entry.bytes, dump_mtime: entry.mtime,
      kd_output_path: kdOut, event_log_refs: bc ? [bc.evidence_ref] : [],
      minidump_index_n: idx.dumps.length, kd_ms: kdMs, kd_error: kdErr, symbol_path: SYMBOL_PATH,
      target_id: null,
    },
    classification: cls,
    analysis_notes: notes,
    wall_ms: Date.now() - t0,
  };

  // v1.61 E2: 1-STRIKE — associa o crash a ultima tentativa registrada (janela temporal, sem atribuir causa)
  let quar = null;
  try {
    const POL = require('./policy.js');
    quar = POL.associate({ crash_ts: entry.mtime_ms, crash_id: out.crash_id, bugcheck: out.bugcheck,
      evidence: out.evidence.event_log_refs, target_id: opt.target_id || null, request_id: opt.request_id || null });
    out.quarantine = quar;
    if (quar && quar.associated) TEL.emit('crash_quarantine', { action: 'associate', attempt_id: quar.quarantine.attempt_id,
      experiment_id: quar.quarantine.experiment_id || null, tool: quar.quarantine.tool, target_id: quar.quarantine.target_id,
      crash_id: out.crash_id, bugcheck: out.bugcheck && out.bugcheck.code, delta_ms: quar.quarantine.delta_ms,
      mechanism: quar.mechanism, association: quar.association, confidence: quar.confidence });
    if (quar && quar.ambiguous) TEL.emit('crash_quarantine', { action: 'ambiguous', mechanism: quar.mechanism,
      crash_id: out.crash_id, n_candidates: (quar.candidates || []).length, quarantine: false });
  } catch (e) { out.quarantine = { ok: false, error: String((e && e.message) || e).slice(0, 120) }; }

  // ledger: evento crash_analysis (nunca REFUTED de rota)
  try {
    const rec = L.append({ kind: 'crash_analysis', crash_id: out.crash_id, analysis_status: status,
      bugcheck: out.bugcheck, process: out.process, faulting_module: out.faulting_module,
      classification: { likely_cause: cls.likely_cause, confidence: cls.confidence, action: cls.action, applied: false, route_touched: false },
      evidence: { dump_path: entry.path, kd_output_path: kdOut, event_log_refs: out.evidence.event_log_refs },
      ts: L.nowMs() });
    out.ledger = { kind: rec.kind, crash_id: rec.crash_id, ts: rec.ts };
  } catch (e) { notes.push('ledger nao gravou: ' + String((e && e.message) || e).slice(0, 120)); }
  TEL.emit('crash_analysis', { crash_id: out.crash_id, analysis_status: status, bugcheck_code: code, faulting_module: out.faulting_module,
    likely_cause: cls.likely_cause, confidence: cls.confidence, duration_ms: out.wall_ms, dump_path: entry.path });
  return out;
}

module.exports = { analyze, parseKd, classify, bugcheckName, findKd, crashIndex, BUGCHECK_NAMES, CACHE_DIR, matchBugcheck };