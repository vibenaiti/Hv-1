#!/usr/bin/env node
// hv2mcp — servidor MCP local do HV-2 (executor Roblox sobre o hypervisor HV-1).
// JSON-RPC 2.0 por stdio (uma mensagem JSON por linha), sem dependencias.
// Toda operacao passa pelo hv2ctl.exe (canal HV) ou pelo pipe \\.\pipe\hv2-ctl (UI viva).
//
// 18 ferramentas: hv_status, hv_probe, hv_read, hv_write, hv_players, hv_radar, hv_scripts,
// hv_instance, hv_modules, hv_exec, hv_exec_file, hv_exec_url, hv_log, hv_ui, hv_fs,
// hv_build, hv_library, hv_test_run.

require('./silent.js');   // SEMPRE primeiro: nenhum filho abre console (silent.js)
'use strict';
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const CTL = process.env.HV2CTL || path.join(HV_ROOT, 'hv2ctl.exe');
const RBXCC = process.env.RBXCC || path.join(HV_ROOT, 'rbxcc.exe');
const HOST = process.env.HV2HOST || path.join(HV_ROOT, 'mo-rbx-host.exe');
const SCRIPTS = process.env.RBX_SCRIPTS || path.join(HV_ROOT, 'rbx-scripts');
const FSROOT = process.env.RBX_FS || path.join(HV_ROOT, 'rbx-fs');
const SERVER = { name: 'hv2', version: '2.3.0' };

// ---------------------------------------------------------------- transporte
function send(msg) { process.stdout.write(JSON.stringify(msg) + '\n'); }
function reply(id, result) { send({ jsonrpc: '2.0', id, result }); }
function fail(id, code, message) { send({ jsonrpc: '2.0', id, error: { code, message } }); }
function text(id, s, isError) { reply(id, { content: [{ type: 'text', text: s }], isError: isError === true }); }
function sleep(ms) { return new Promise((r) => setTimeout(r, ms)); }

// ---------------------------------------------------------------- ponte
function ctl(args, timeout = 60000) {
  try {
    const out = execFileSync(CTL, args, { encoding: 'utf8', timeout, windowsHide: true, maxBuffer: 1 << 24 });
    const lines = out.split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
    if (!lines.length) return { ok: false, error: 'hv2ctl sem saida JSON', raw: out.slice(0, 2000) };
    return JSON.parse(lines[lines.length - 1]);
  } catch (e) {
    return { ok: false, error: `hv2ctl falhou: ${e.message}` };
  }
}
function ui(payload, timeout = 60000) { return ctl(['uis', JSON.stringify(payload)], timeout); }

// ---------------------------------------------------------------- ferramentas
const TOOLS = [
  { name: 'hv_status', description: 'Estado do executor vivo: pid, base, jogo, WS alvo, lock, overlay/painel, jogadores.', inputSchema: { type: 'object', properties: {}, additionalProperties: false } },
  { name: 'hv_probe', description: 'Cadeia do DataModel: place, game id, job, servidor, local player, posicao, Humanoid e camera.', inputSchema: { type: 'object', properties: {}, additionalProperties: false } },
  {
    name: 'hv_read',
    description: 'Le memoria do processo alvo por VA (CR3-walk; falha explicita).',
    inputSchema: { type: 'object', properties: { va: { type: 'string' }, n: { type: 'integer', default: 32 }, as_text: { type: 'boolean', default: false } }, required: ['va'], additionalProperties: false },
  },
  {
    name: 'hv_write',
    description: 'Escreve bytes (hex) no processo alvo e devolve readback.',
    inputSchema: { type: 'object', properties: { va: { type: 'string' }, hex: { type: 'string' } }, required: ['va', 'hex'], additionalProperties: false },
  },
  { name: 'hv_players', description: 'Jogadores com posicao, distancia do local player, vida e UserId.', inputSchema: { type: 'object', properties: {}, additionalProperties: false } },
  {
    name: 'hv_radar',
    description: 'N ticks de radar (posicoes por tick).',
    inputSchema: { type: 'object', properties: { ticks: { type: 'integer', default: 1 }, interval_ms: { type: 'integer', default: 500 } }, additionalProperties: false },
  },
  {
    name: 'hv_scripts',
    description: 'Walk de LocalScript/ModuleScript/Script (nome, VA, bytecode, hash).',
    inputSchema: { type: 'object', properties: { root: { type: 'string' }, depth: { type: 'integer', default: 6 } }, additionalProperties: false },
  },
  {
    name: 'hv_instance',
    description: 'Instancia por VA: classe/nome/parent, filho por nome ou arvore ate N niveis.',
    inputSchema: { type: 'object', properties: { va: { type: 'string' }, child: { type: 'string' }, depth: { type: 'integer', default: 0 } }, required: ['va'], additionalProperties: false },
  },
  { name: 'hv_modules', description: 'Manifesto de modulos (full/partial/absent + motivo).', inputSchema: { type: 'object', properties: {}, additionalProperties: false } },
  {
    name: 'hv_exec',
    description: 'Executa Luau no cliente vivo (mesmo caminho do EXECUTE) e devolve o log.',
    inputSchema: { type: 'object', properties: { code: { type: 'string' }, wait_ms: { type: 'integer', default: 1200 } }, required: ['code'], additionalProperties: false },
  },
  {
    name: 'hv_exec_file',
    description: 'Executa arquivo .lua/.luau local (empacota require quando necessario).',
    inputSchema: { type: 'object', properties: { path: { type: 'string' }, wait_ms: { type: 'integer', default: 1500 } }, required: ['path'], additionalProperties: false },
  },
  {
    name: 'hv_exec_url',
    description: 'Baixa um script da web (game:HttpGet) e executa no cliente vivo.',
    inputSchema: { type: 'object', properties: { url: { type: 'string' }, wait_ms: { type: 'integer', default: 2000 } }, required: ['url'], additionalProperties: false },
  },
  { name: 'hv_log', description: 'Ultimas linhas do log do executor.', inputSchema: { type: 'object', properties: { n: { type: 'integer', default: 60 } }, additionalProperties: false } },
  {
    name: 'hv_logs',
    description: 'Logs do Fishstrap (bootstrapper: versao, launch, mods, fastflags, deeplink) e do cliente Roblox (join, place/universe, rede, erros, crash). Devolve resumo destilado + linhas filtradas.',
    inputSchema: {
      type: 'object',
      properties: {
        source: { type: 'string', enum: ['fishstrap', 'roblox', 'both'], default: 'both' },
        tail: { type: 'integer', description: 'quantas linhas devolver (default 60, max 2000)' },
        grep: { type: 'string', description: 'regex case-insensitive aplicada a mensagem/area' },
        level: { type: 'string', enum: ['all', 'error', 'warn', 'info'], default: 'all' },
        since_min: { type: 'integer', description: 'so linhas dos ultimos N minutos' },
      },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_pstate',
    description: 'Estado de injecao medido: pids vivos, modulos do alvo, bytes do entry de user32!PeekMessageW com classificacao (original/patch14/MinHook), prova (inject-proof.log), ultimas injecoes e ultimas escritas. Diagnostico pronto, sem adivinhar.',
    inputSchema: { type: 'object', properties: { pid: { type: 'integer' } }, additionalProperties: false },
  },
  {
    name: 'hv_mem_read',
    description: 'Le memoria do alvo por VA (ou por modulo!export). Somente leitura.',
    inputSchema: { type: 'object', properties: { pid: { type: 'integer' }, va: { type: 'string' }, export: { type: 'string', description: 'ex: user32.dll!PeekMessageW' }, n: { type: 'integer', default: 32 } }, additionalProperties: false },
  },
  {
    name: 'hv_mem_write',
    description: 'ESCRITA SEGURA: dry-run por padrao (devolve before/after e protecao). Com confirm=true grava backup em hd, aplica VirtualProtectEx+WriteProcessMemory, le de volta e verifica; tudo entra no ledger com id para undo.',
    inputSchema: { type: 'object', properties: { pid: { type: 'integer' }, va: { type: 'string' }, hex: { type: 'string' }, confirm: { type: 'boolean', default: false } }, required: ['va', 'hex'], additionalProperties: false },
  },
  {
    name: 'hv_mem_undo',
    description: 'Restaura bytes a partir de um backup do ledger (id devolvido por hv_mem_write), com verify.',
    inputSchema: { type: 'object', properties: { id: { type: 'string' } }, required: ['id'], additionalProperties: false },
  },
  {
    name: 'hv_inject',
    description: 'Roda o injetor (load = mapa manual + bootstrap; patch = hot-patch simples), devolve saida parseada, a prova e o estado do entry depois. Registra em C:\\hv\\injections.jsonl.',
    inputSchema: { type: 'object', properties: { pid: { type: 'integer' }, which: { type: 'string', enum: ['load', 'patch'], default: 'load' }, dll: { type: 'string' }, export: { type: 'string' }, args: { type: 'array', items: { type: 'string' } }, timeout_ms: { type: 'integer' } }, additionalProperties: false },
  },
  {
    name: 'hv_events',
    description: 'Linha do tempo unificada com veredito: exit codes do watcher, nao-tratadas capturadas DENTRO do payload (codigo/endereco/modulo+offset), minidumps, crashes do cliente e WER do Windows. Nao depende de print do cliente.',
    inputSchema: { type: 'object', properties: { tail: { type: 'integer', default: 40 }, pid: { type: 'integer' } }, additionalProperties: false },
  },
  {
    name: 'hv_watch',
    description: 'Sobe um watcher do processo (exit code no instante da morte + stall do heartbeat). action=start|status|stop.',
    inputSchema: { type: 'object', properties: { action: { type: 'string', enum: ['start', 'status', 'stop'], default: 'start' }, pid: { type: 'integer' }, stall_sec: { type: 'integer', default: 20 } }, additionalProperties: false },
  },
  {
    name: 'hv_crash',
    description: 'Forense rapida: minidumps do Windows, crashes do cliente Roblox e logs de CrashHandler com data.',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_report',
    description: 'Relatorio unico para decidir proximo passo: estado do cliente, engine de hook, ticks, ultima injecao, ultima escrita e crashes.',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_ui',
    description: 'Controle da UI: overlay, painel, aba, WS alvo, lock, JP, hotkey, quit.',
    inputSchema: {
      type: 'object',
      properties: {
        overlay: { type: 'boolean' },
        panel: { type: 'boolean' },
        tab: { type: 'integer', description: '0=EXECUTOR, 1=SCRIPTS, 2=INFO' },
        ws: { type: 'number' },
        lock: { type: 'boolean' },
        jp_index: { type: 'integer' },
        vk: { type: 'integer' },
        quit: { type: 'boolean' },
      },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_fs',
    description: 'Filesystem do sandbox (C:\\hv\\rbx-fs) e leitura de scripts sob C:\\hv.',
    inputSchema: {
      type: 'object',
      properties: { op: { type: 'string', enum: ['read', 'write', 'list', 'delete'] }, path: { type: 'string' }, data: { type: 'string' } },
      required: ['op', 'path'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_build',
    description: 'Compilador acoplado: downlevel, bundle, minify (darklua) ou check de sintaxe.',
    inputSchema: {
      type: 'object',
      properties: { op: { type: 'string', enum: ['downlevel', 'bundle', 'minify', 'check'] }, input: { type: 'string' }, output: { type: 'string' } },
      required: ['op', 'input'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_library',
    description: 'Biblioteca de scripts externos (estilo Wave): listar, salvar por URL, executar e marcar para autoload (roda a cada inject).',
    inputSchema: {
      type: 'object',
      properties: {
        op: { type: 'string', enum: ['list', 'fetch', 'run', 'autoload', 'remove'] },
        name: { type: 'string', description: 'nome do arquivo na biblioteca' },
        url: { type: 'string', description: 'URL para baixar (op=fetch)' },
      },
      required: ['op'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_test_run',
    description: 'Roda um teste no executor vivo e devolve so o log dele (base do ciclo de testes).',
    inputSchema: {
      type: 'object',
      properties: { code: { type: 'string' }, path: { type: 'string' }, wait_ms: { type: 'integer', default: 4000 } },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_compat_probe',
    description: 'Audita QUALQUER script externo (URL ou arquivo) e classifica a compatibilidade: A roda, B roda com limitacao nomeada, C bloqueado. Mede bytes/hash/blobs/VM, instrumenta o ambiente real (getfenv(0)), lista capacidades chamadas, misses e falhas silenciosas.',
    inputSchema: {
      type: 'object',
      properties: {
        target: { type: 'string', description: 'URL ou caminho de arquivo' },
        runner: { type: 'string', enum: ['live', 'host'], description: 'live = executor no painel; host = CLI offline (sem game)' },
        strict: { type: 'boolean', description: 'instrumenta subchaves e nomeia ausencias' },
        budget_s: { type: 'integer', description: 'teto de tempo da execucao (default 20)' },
      },
      required: ['target'],
      additionalProperties: false,
    },
  },
];

// ---------------------------------------------------------------- execucao
// baixa uma URL usando https/http do proprio Node (segue ate 3 redirects)
function httpGet(url, depth = 0) {
  return new Promise((resolve, reject) => {
    if (depth > 3) return reject(new Error('redirects demais'));
    const lib = url.startsWith('https:') ? require('node:https') : require('node:http');
    const req = lib.get(url, { timeout: 15000, headers: { 'user-agent': 'hv2/2.3' } }, (res) => {
      if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location) {
        res.resume();
        return httpGet(new URL(res.headers.location, url).toString(), depth + 1).then(resolve, reject);
      }
      if (res.statusCode !== 200) { res.resume(); return reject(new Error('HTTP ' + res.statusCode)); }
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => resolve(Buffer.concat(chunks)));
    });
    req.on('timeout', () => req.destroy(new Error('timeout')));
    req.on('error', reject);
  });
}

const LIB = path.join(SCRIPTS, 'library');
const AUTO = path.join(SCRIPTS, 'autoload');

async function library(a) {
  fs.mkdirSync(LIB, { recursive: true });
  if (a.op === 'list') {
    return {
      ok: true,
      library: fs.existsSync(LIB) ? fs.readdirSync(LIB) : [],
      autoload: fs.existsSync(AUTO) ? fs.readdirSync(AUTO) : [],
    };
  }
  if (a.op === 'fetch') {
    if (!a.url) return { ok: false, error: 'url obrigatoria' };
    const base = (a.name || a.url.split('/').pop() || 'script').split('?')[0];
    const fname = /\.(lua|luau)$/i.test(base) ? base : base + '.lua';
    try {
      const body = await httpGet(a.url);
      const out = path.join(LIB, fname);
      fs.writeFileSync(out, body);
      return { ok: true, file: out, bytes: body.length };
    } catch (e) {
      return { ok: false, error: String((e && e.message) || e), url: a.url };
    }
  }
  if (a.op === 'run') {
    if (!a.name) return { ok: false, error: 'name obrigatorio' };
    const q = ui({ cmd: 'execfile', path: path.join(LIB, a.name) });
    await sleep(1500);
    return { ok: q.ok === true, queued: q, log: ui({ cmd: 'log', n: 40 }).log || '' };
  }
  if (a.op === 'autoload') {
    if (!a.name) return { ok: false, error: 'name obrigatorio' };
    fs.mkdirSync(AUTO, { recursive: true });
    fs.copyFileSync(path.join(LIB, a.name), path.join(AUTO, a.name));
    return { ok: true, autoload: fs.readdirSync(AUTO) };
  }
  if (a.op === 'remove') {
    if (!a.name) return { ok: false, error: 'name obrigatorio' };
    fs.rmSync(path.join(LIB, a.name), { force: true });
    return { ok: true, library: fs.readdirSync(LIB) };
  }
  return { ok: false, error: 'op desconhecida' };
}

async function callTool(name, a) {
  switch (name) {
    case 'hv_status': return ui({ cmd: 'status' });
    case 'hv_probe': return ctl(['probe']);
    case 'hv_read': {
      const args = ['read', a.va, String(a.n ?? 32)];
      if (a.as_text) args.push('--text');
      return ctl(args);
    }
    case 'hv_write': return ctl(['write', a.va, a.hex]);
    case 'hv_players': return ctl(['players']);
    case 'hv_radar': return ctl(['radar', '--ticks', String(a.ticks ?? 1), '--interval', String(a.interval_ms ?? 500)]);
    case 'hv_scripts': {
      const args = ['scripts', '--depth', String(a.depth ?? 6)];
      if (a.root) args.push('--root', a.root);
      return ctl(args);
    }
    case 'hv_instance': {
      if (a.depth > 0) return ctl(['tree', a.va, String(a.depth)]);
      if (a.child) return ctl(['child', a.va, a.child]);
      return ctl(['class', a.va]);
    }
    case 'hv_modules': return ui({ cmd: 'modules' });
    case 'hv_exec': {
      const q = ui({ cmd: 'exec', code: a.code });
      await sleep(a.wait_ms ?? 1200);
      return { queued: q, log: ui({ cmd: 'log', n: 60 }).log || '' };
    }
    case 'hv_exec_file': {
      const q = ui({ cmd: 'execfile', path: a.path });
      await sleep(a.wait_ms ?? 1500);
      return { queued: q, log: ui({ cmd: 'log', n: 80 }).log || '' };
    }
    case 'hv_exec_url': {
      const q = ui({ cmd: 'execurl', url: a.url });
      await sleep(a.wait_ms ?? 2000);
      return { queued: q, log: ui({ cmd: 'log', n: 80 }).log || '' };
    }
    case 'hv_log': {
      const r = ui({ cmd: 'log', n: a.n ?? 60 });
      return { ok: r.ok, log: r.log ?? '', lines: r.lines };
    }
    case 'hv_logs': {
      const { collectLogs } = require('./logs.js');
      return collectLogs({
        source: a.source || 'both',
        tail: a.tail ?? 60,
        grep: a.grep,
        level: a.level || 'all',
        since_min: a.since_min,
      });
    }
    case 'hv_pstate': {
      const S = require('./state.js');
      return S.pstate({ pid: a.pid });
    }
    case 'hv_mem_read': {
      const S = require('./state.js');
      return S.memRead(a);
    }
    case 'hv_mem_write': {
      const S = require('./state.js');
      return S.memWrite(a);
    }
    case 'hv_mem_undo': {
      const S = require('./state.js');
      return S.memUndo(a);
    }
    case 'hv_inject': {
      const S = require('./state.js');
      return S.inject(a);
    }
    case 'hv_crash': {
      const S = require('./state.js');
      return S.crashInfo();
    }
    case 'hv_events': {
      const S = require('./state.js');
      return S.events(a);
    }
    case 'hv_watch': {
      const S = require('./state.js');
      return S.watch(a);
    }
    case 'hv_report': {
      const S = require('./state.js');
      return S.report();
    }
    case 'hv_ui': {
      const out = {};
      if (typeof a.overlay === 'boolean') out.overlay = ui({ cmd: 'overlay', on: a.overlay });
      if (typeof a.panel === 'boolean') out.panel = ui({ cmd: 'panel', on: a.panel });
      if (typeof a.tab === 'number') out.tab = ui({ cmd: 'tab', index: a.tab });
      if (typeof a.ws === 'number') out.ws = ui({ cmd: 'ws', value: a.ws, lock: a.lock === undefined ? true : a.lock });
      else if (typeof a.lock === 'boolean') out.lock = ui({ cmd: 'lock', on: a.lock });
      if (typeof a.jp_index === 'number') out.jp = ui({ cmd: 'jp', index: a.jp_index });
      if (typeof a.vk === 'number') out.hotkey = ui({ cmd: 'hotkey', vk: a.vk });
      if (a.quit) out.quit = ui({ cmd: 'quit' });
      return Object.keys(out).length ? out : { ok: false, error: 'nada a fazer' };
    }
    case 'hv_fs': {
      const rel = String(a.path).replace(/^[\\/]+/, '');
      const inSandbox = path.resolve(FSROOT, rel);
      if (a.op === 'read') {
        const target = fs.existsSync(inSandbox) ? inSandbox : path.resolve(a.path);
        if (!target.toLowerCase().startsWith(HV_ROOT.toLowerCase())) return { ok: false, error: 'leitura fora de ' + HV_ROOT };
        return { ok: true, path: target, data: fs.readFileSync(target, 'utf8') };
      }
      if (a.op === 'write') {
        fs.mkdirSync(path.dirname(inSandbox), { recursive: true });
        fs.writeFileSync(inSandbox, a.data ?? '', 'utf8');
        return { ok: true, path: inSandbox, bytes: Buffer.byteLength(a.data ?? '') };
      }
      if (a.op === 'list') {
        const dir = fs.existsSync(inSandbox) ? inSandbox : path.resolve(a.path);
        if (!fs.existsSync(dir)) return { ok: false, error: 'diretorio nao existe: ' + dir };
        return { ok: true, path: dir, entries: fs.readdirSync(dir) };
      }
      if (a.op === 'delete') { fs.rmSync(inSandbox, { force: true }); return { ok: true, path: inSandbox }; }
      return { ok: false, error: 'op desconhecida' };
    }
    case 'hv_build': {
      try {
        if (a.op === 'check') {
          const out = execFileSync(HOST, ['--check', a.input], { encoding: 'utf8', windowsHide: true, timeout: 60000 });
          return { ok: /SYNTAX-OK/.test(out), output: out.trim() };
        }
        const out = execFileSync(RBXCC, [a.op, a.input, a.output], { encoding: 'utf8', windowsHide: true, timeout: 120000 });
        const size = fs.existsSync(a.output) ? fs.statSync(a.output).size : 0;
        return { ok: true, output: out.trim(), bytes: size };
      } catch (e) {
        return { ok: false, error: String(e.message || e), stdout: e.stdout ? String(e.stdout) : '' };
      }
    }
    case 'hv_library': return library(a);
    case 'hv_compat_probe': {
      const compatDir = path.join(HV_ROOT, 'compat');
      const cmdPath = process.env.HVCOMPAT || path.join(compatDir, 'hvcompat.cmd');
      if (!fs.existsSync(cmdPath)) return { ok: false, error: 'harness ausente: ' + cmdPath };
      const args = [cmdPath, a.target, a.runner || 'live', '--json'];
      if (a.strict) args.push('--strict');
      if (a.budget_s) args.push('--budget', String(a.budget_s));
      try {
        const out = execFileSync('cmd.exe', ['/c', ...args], {
          encoding: 'utf8', windowsHide: true, timeout: 240000, maxBuffer: 1 << 24, cwd: path.dirname(cmdPath),
        });
        const start = out.indexOf('{');
        const report = start >= 0 ? JSON.parse(out.slice(start)) : null;
        if (!report) return { ok: false, error: 'sem JSON do harness', raw: out.slice(0, 2000) };
        return {
          ok: true,
          verdict: report.verdict,
          runner: report.runner && report.runner.runner,
          static: report.static && {
            bytes: report.static.bytes, sha256: report.static.sha256, lines: report.static.lines,
            syntax: report.static.syntax, blobs: report.static.blobs, vm_signals: report.static.vm_signals,
          },
          dynamic: report.dynamic && {
            compiled: report.dynamic.compiled, ran: report.dynamic.ran, err: report.dynamic.err,
            calls: report.dynamic.call, miss: report.dynamic.miss, silent: report.dynamic.silent,
            seconds: report.dynamic.total_seconds,
          },
          runid: report.runid,
        };
      } catch (err) {
        return { ok: false, error: String((err && err.message) || err), stdout: err.stdout ? String(err.stdout).slice(0, 1500) : '' };
      }
    }
    case 'hv_test_run': {
      const before = ui({ cmd: 'log', n: 200 }).log ?? '';
      let q;
      if (a.path) q = ui({ cmd: 'execfile', path: a.path });
      else if (a.code) q = ui({ cmd: 'exec', code: a.code });
      else return { ok: false, error: 'informe code ou path' };
      await sleep(a.wait_ms ?? 4000);
      const after = ui({ cmd: 'log', n: 400 }).log ?? '';
      const fresh = after.length > before.length ? after.slice(before.length) : after;
      return { ok: q.ok === true, queued: q, new_log: fresh, saw_exec_ok: after.lastIndexOf('[exec] ok') !== -1 };
    }
    default:
      return { ok: false, error: 'ferramenta desconhecida: ' + name };
  }
}

// ---------------------------------------------------------------- loop
async function handle(msg) {
  const { id, method, params } = msg;
  if (method === 'initialize') {
    reply(id, {
      protocolVersion: '2024-11-05',
      capabilities: { tools: {} },
      serverInfo: SERVER,
      instructions: 'Controlador do executor HV-2 (Roblox via hypervisor HV-1). Comece por hv_status e hv_probe. hv_library cuida de scripts externos (fetch/run/autoload); hv_exec roda codigo no cliente vivo.',
    });
    return;
  }
  if (method === 'notifications/initialized' || method === 'initialized') return;
  if (method === 'ping') { reply(id, {}); return; }
  if (method === 'tools/list') { reply(id, { tools: TOOLS }); return; }
  if (method === 'tools/call') {
    const name = params && params.name;
    const args = (params && params.arguments) || {};
    try {
      const out = await callTool(name, args);
      text(id, JSON.stringify(out, null, 1), out && out.ok === false);
    } catch (e) {
      text(id, JSON.stringify({ ok: false, error: String((e && e.message) || e) }), true);
    }
    return;
  }
  if (id !== undefined) fail(id, -32601, `metodo nao suportado: ${method}`);
}

let g_pending = 0;
let buf = '';
process.stdin.setEncoding('utf8');
process.stdin.on('data', (chunk) => {
  buf += chunk;
  let idx;
  while ((idx = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, idx).trim();
    buf = buf.slice(idx + 1);
    if (!line) continue;
    if (/^Content-Length:/i.test(line)) continue;
    if (!line.startsWith('{')) continue;
    try {
      g_pending++;
      Promise.resolve(handle(JSON.parse(line))).finally(() => { g_pending--; });
    } catch (e) { /* linha invalida: ignora */ }
  }
});
process.stdin.on('end', () => {
  // espera as respostas pendentes antes de sair (stdin fechado por pipe/CLI)
  const t0 = Date.now();
  const timer = setInterval(() => {
    if (g_pending === 0 || Date.now() - t0 > 20000) { clearInterval(timer); process.exit(0); }
  }, 50);
});