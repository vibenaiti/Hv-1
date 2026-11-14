'use strict';
// test-silence.js — mede o que o MCP faz com a tela.
// Lanca <serverDir>/server.js como processo SEM console (detached = DETACHED_PROCESS), faz o
// handshake MCP e dispara N chamadas de ferramenta que geram filhos de console. Quem conta as
// janelas e o console-watch.ps1 rodando em paralelo.
//
// Uso: node test-silence.js <serverDir> <N>
const { spawn, spawnSync } = require('node:child_process');
const path = require('node:path');

const dir = process.argv[2];
const N = Number(process.argv[3] || 10);
const server = path.join(dir, 'server.js');

// 1) amostrador de janelas — em BACKGROUND (senao ele termina antes do teste comecar)
const watchLog = `C:\\hv\\hv2mcp\\test\\watch-${path.basename(dir)}.log`;
try { require('node:fs').unlinkSync(watchLog); } catch { }
const sampler = spawn('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
  'C:\\hv\\hv2mcp\\test\\console-watch.ps1', String(6 + N * 0.5), watchLog],
  { detached: true, stdio: 'ignore', windowsHide: true });
sampler.unref();

const child = spawn(process.execPath, [server], {
  detached: true,          // DETACHED_PROCESS: sem console herdado — a condicao que gera janela
  windowsHide: false,      // de proposito: queremos ver o que o SERVIDOR faz com os filhos dele
  stdio: ['pipe', 'pipe', 'pipe'],
});

let buf = '';
const pending = new Map();
child.stdout.on('data', (d) => {
  buf += d.toString();
  let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
    if (!line) continue;
    let msg; try { msg = JSON.parse(line); } catch { continue; }
    if (msg.id && pending.has(msg.id)) { pending.get(msg.id)(msg); pending.delete(msg.id); }
  }
});
let err = ''; child.stderr.on('data', d => err += d.toString());

let seq = 0;
function rpc(method, params, timeout = 20000) {
  const id = ++seq;
  return new Promise((res, rej) => {
    const t = setTimeout(() => rej(new Error('timeout ' + method)), timeout);
    pending.set(id, (m) => { clearTimeout(t); res(m); });
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n');
  });
}

(async () => {
  try {
    await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'silence-test', version: '1' } });
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');

    const bursts = ['hv_report', 'hv_pstate', 'hv_status'];
    let ok = 0, fail = 0;
    for (let i = 0; i < N; i++) {
      const name = bursts[i % bursts.length];
      try {
        const r = await rpc('tools/call', { name, arguments: {} }, 15000);
        if (r.result) ok++; else fail++;
      } catch { fail++; }
      await new Promise(r => setTimeout(r, 250));
    }
    console.log(`chamadas ok=${ok} fail=${fail}`);
  } catch (e) {
    console.log('ERRO ' + e.message + (err ? ' / ' + err.slice(0, 300) : ''));
  } finally {
    try { child.kill(); } catch { }
    setTimeout(() => process.exit(0), 2500);   // deixa o sampler fechar a janela de tempo
  }
})();