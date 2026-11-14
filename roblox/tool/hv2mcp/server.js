#!/usr/bin/env node
// hv2mcp — servidor MCP local do HV-2 (executor Roblox sobre o hypervisor HV-1).
// Fala JSON-RPC 2.0 por stdio (uma mensagem JSON por linha) e nao tem dependencias.
// Toda operacao passa pelo hv2ctl.exe (canal HV) ou pelo pipe \\.\pipe\hv2-ctl (UI viva).
//
// Ferramentas: hv_status, hv_probe, hv_read, hv_write, hv_players, hv_radar, hv_scripts,
// hv_instance, hv_modules, hv_exec, hv_exec_file, hv_exec_url, hv_log, hv_ui,
// hv_fs, hv_build, hv_test_run.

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
const SERVER = { name: 'hv2', version: '2.0.1' };

// ---------- transporte ----------
function send(msg) { process.stdout.write(JSON.stringify(msg) + '\n'); }
function reply(id, result) { send({ jsonrpc: '2.0', id, result }); }
function fail(id, code, message, data) { send({ jsonrpc: '2.0', id, error: { code, message, data } }); }
function text(id, s, isError) { reply(id, { content: [{ type: 'text', text: s }], isError: isError === true }); }

// ---------- ponte com o executor ----------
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
function sleep(ms) { return new Promise((r) => setTimeout(r, ms)); }

// ---------- ferramentas ----------
const TOOLS = [
  {
    name: 'hv_status',
    description: 'Estado do executor em execucao: pid do Roblox, base do modulo, jogo (place/job), WS alvo, lock, overlay/painel, jogadores.',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_probe',
    description: 'Le a cadeia do DataModel: place, game id, job id, servidor, workspace, local player (nome/UserId/character), posicao, Humanoid (HP/WS/JumpPower/WSCheck) e camera (viewport/FOV).',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_read',
    description: 'Le memoria do processo alvo por endereco virtual (leitura fisica via CR3-walk; falha e explicita).',
    inputSchema: {
      type: 'object',
      properties: {
        va: { type: 'string', description: 'endereco virtual em hex, ex 0x1CFDA21F2C0' },
        n: { type: 'integer', description: 'bytes a ler (1..4096)', default: 32 },
        as_text: { type: 'boolean', description: 'devolve tambem a interpretacao ASCII', default: false },
      },
      required: ['va'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_write',
    description: 'Escreve bytes no processo alvo (hex). Devolve readback. Use com parcimonia: write em jogo tem validacao de servidor.',
    inputSchema: {
      type: 'object',
      properties: { va: { type: 'string' }, hex: { type: 'string', description: 'bytes em hex, ex 0000C842' } },
      required: ['va', 'hex'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_players',
    description: 'Lista jogadores com posicao, distancia do local player, vida e UserId.',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_radar',
    description: 'N ticks de radar (posicoes por tick). Util para medir movimento e estabilidade.',
    inputSchema: {
      type: 'object',
      properties: { ticks: { type: 'integer', default: 1 }, interval_ms: { type: 'integer', default: 500 } },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_scripts',
    description: 'Percorre a arvore procurando LocalScript/ModuleScript/Script (nome, VA, ponteiro de bytecode, hash).',
    inputSchema: {
      type: 'object',
      properties: { root: { type: 'string', description: 'VA da raiz (opcional; default PlayerScripts)' }, depth: { type: 'integer', default: 6 } },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_instance',
    description: 'Inspeciona instancias por VA: classe/nome/parent, filho por nome, ou arvore ate N niveis.',
    inputSchema: {
      type: 'object',
      properties: {
        va: { type: 'string' },
        child: { type: 'string', description: 'nome do filho a localizar' },
        depth: { type: 'integer', description: 'se >0 devolve arvore ate esse nivel', default: 0 },
      },
      required: ['va'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_modules',
    description: 'Manifesto de modulos do executor com estado (full/partial/absent), contagem de funcoes e motivo da limitacao.',
    inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  },
  {
    name: 'hv_exec',
    description: 'Executa codigo Luau dentro do executor em execucao (mesmo caminho do botao EXECUTE). Devolve o que entrou no log.',
    inputSchema: {
      type: 'object',
      properties: { code: { type: 'string' }, wait_ms: { type: 'integer', default: 1200 } },
      required: ['code'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_exec_file',
    description: 'Executa um arquivo .lua/.luau local (o painel empacota require("./x") via rbxcc quando necessario).',
    inputSchema: {
      type: 'object',
      properties: { path: { type: 'string' }, wait_ms: { type: 'integer', default: 1500 } },
      required: ['path'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_exec_url',
    description: 'Baixa um script da web (game:HttpGet) e executa no executor vivo.',
    inputSchema: {
      type: 'object',
      properties: { url: { type: 'string' }, wait_ms: { type: 'integer', default: 2000 } },
      required: ['url'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_log',
    description: 'Ultimas linhas do log do executor (print, warn, erros, eventos de build).',
    inputSchema: { type: 'object', properties: { n: { type: 'integer', default: 60 } }, additionalProperties: false },
  },
  {
    name: 'hv_ui',
    description: 'Controla a UI: overlay on/off, painel on/off, lock de WalkSpeed, alvo de WS, indice de JumpPower, hotkey.',
    inputSchema: {
      type: 'object',
      properties: {
        overlay: { type: 'boolean' },
        panel: { type: 'boolean' },
        ws: { type: 'number' },
        lock: { type: 'boolean' },
        jp_index: { type: 'integer', description: '0=off, 1..3 = alvos' },
        vk: { type: 'integer', description: 'tecla virtual a pressionar' },
        quit: { type: 'boolean' },
      },
      additionalProperties: false,
    },
  },
  {
    name: 'hv_fs',
    description: 'Filesystem do executor (sandbox) e do projeto: read/write/list dentro de C:\\hv\\rbx-fs, ou leitura de scripts em C:\\hv\\rbx-scripts.',
    inputSchema: {
      type: 'object',
      properties: {
        op: { type: 'string', enum: ['read', 'write', 'list', 'delete'] },
        path: { type: 'string', description: 'caminho relativo ao sandbox (ou absoluto dentro de C:\\hv para leitura)' },
        data: { type: 'string' },
      },
      required: ['op', 'path'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_build',
    description: 'Compilador acoplado (darklua): downlevel (Luau -> Lua 5.1), bundle (require por caminho inline), minify, ou check de sintaxe no host Luau.',
    inputSchema: {
      type: 'object',
      properties: {
        op: { type: 'string', enum: ['downlevel', 'bundle', 'minify', 'check'] },
        input: { type: 'string' },
        output: { type: 'string' },
      },
      required: ['op', 'input'],
      additionalProperties: false,
    },
  },
  {
    name: 'hv_test_run',
    description: 'Roda um script de teste no executor vivo e devolve APENAS o log produzido por ele (marcado por "[exec] ok"). Base do ciclo de testes automatico.',
    inputSchema: {
      type: 'object',
      properties: {
        code: { type: 'string', description: 'codigo do teste (opcional se path informado)' },
        path: { type: 'string' },
        wait_ms: { type: 'integer', default: 4000 },
      },
      additionalProperties: false,
    },
  },
];

// ---------- execucao das ferramentas ----------
async function callTool(name, a) {
  switch (name) {
    case 'hv_status':
      return ui({ cmd: 'status' });
    case 'hv_probe':
      return ctl(['probe']);
    case 'hv_read': {
      const args = ['read', a.va, String(a.n ?? 32)];
      if (a.as_text) args.push('--text');
      return ctl(args);
    }
    case 'hv_write':
      return ctl(['write', a.va, a.hex]);
    case 'hv_players':
      return ctl(['players']);
    case 'hv_radar':
      return ctl(['radar', '--ticks', String(a.ticks ?? 1), '--interval', String(a.interval_ms ?? 500)]);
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
    case 'hv_modules':
      return ui({ cmd: 'modules' });
    case 'hv_exec': {
      const q = ui({ cmd: 'exec', code: a.code });
      await sleep(a.wait_ms ?? 1200);
      const log = ui({ cmd: 'log', n: 60 });
      return { queued: q, log: log.log ?? '' };
    }
    case 'hv_exec_file': {
      const q = ui({ cmd: 'execfile', path: a.path });
      await sleep(a.wait_ms ?? 1500);
      const log = ui({ cmd: 'log', n: 80 });
      return { queued: q, log: log.log ?? '' };
    }
    case 'hv_exec_url': {
      const q = ui({ cmd: 'execurl', url: a.url });
      await sleep(a.wait_ms ?? 2000);
      const log = ui({ cmd: 'log', n: 80 });
      return { queued: q, log: log.log ?? '' };
    }
    case 'hv_log': {
      const r = ui({ cmd: 'log', n: a.n ?? 60 });
      return { ok: r.ok, log: r.log ?? '', lines: r.lines };
    }
    case 'hv_ui': {
      const out = {};
      if (typeof a.overlay === 'boolean') out.overlay = ui({ cmd: 'overlay', on: a.overlay });
      if (typeof a.panel === 'boolean') out.panel = ui({ cmd: 'panel', on: a.panel });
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
    case 'hv_test_run': {
      const before = ui({ cmd: 'log', n: 200 }).log ?? '';
      let q;
      if (a.path) q = ui({ cmd: 'execfile', path: a.path });
      else if (a.code) q = ui({ cmd: 'exec', code: a.code });
      else return { ok: false, error: 'informe code ou path' };
      await sleep(a.wait_ms ?? 4000);
      const after = ui({ cmd: 'log', n: 400 }).log ?? '';
      // devolve so' o que apareceu depois do exec
      const marker = '[exec] ok';
      const cut = after.lastIndexOf(marker);
      const fresh = after.length > before.length ? after.slice(before.length) : after;
      return { ok: q.ok === true, queued: q, new_log: fresh, saw_exec_ok: cut !== -1 };
    }
    default:
      return { ok: false, error: 'ferramenta desconhecida: ' + name };
  }
}

// ---------- loop ----------
async function handle(msg) {
  const { id, method, params } = msg;
  if (method === 'initialize') {
    reply(id, {
      protocolVersion: '2024-11-05',
      capabilities: { tools: {} },
      serverInfo: SERVER,
      instructions: 'Controlador do executor HV-2 (Roblox via hypervisor HV-1). Comece por hv_status e hv_probe. hv_exec roda codigo no cliente vivo; hv_test_run roda um teste e devolve o log dele.',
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
      text(id, JSON.stringify({ ok: false, error: String(e && e.message || e) }), true);
    }
    return;
  }
  if (id !== undefined) fail(id, -32601, `metodo nao suportado: ${method}`);
}

let buf = '';
process.stdin.setEncoding('utf8');
process.stdin.on('data', (chunk) => {
  buf += chunk;
  let idx;
  while ((idx = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, idx).trim();
    buf = buf.slice(idx + 1);
    if (!line) continue;
    if (/^Content-Length:/i.test(line)) continue;          // tolera framing LSP
    if (!line.startsWith('{')) continue;
    try { handle(JSON.parse(line)); }
    catch (e) { /* linha invalida: ignora sem derrubar o servidor */ }
  }
});
process.stdin.on('end', () => process.exit(0));