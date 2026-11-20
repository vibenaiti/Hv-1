// mcptest.js — harness de teste do servidor MCP hv2 (JSON-RPC por stdio).
// Uso: node mcptest.js "tool" '{"args":...}' [--server C:/hv/hv2mcp/server.js]
// Sem tool: roda lista de tools + tools/call padrao e valida o contrato.
'use strict';
const { spawn } = require('node:child_process');
const path = require('node:path');

const SERVER = process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js';
const args = process.argv.slice(2);
let tool = null, targs = {};
if (args.length && !args[0].startsWith('--')) { tool = args[0]; if (args[1]) targs = JSON.parse(args[1]); }

const child = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
let buf = '', id = 0;
const waiters = new Map();

child.stdout.on('data', (d) => {
  buf += d.toString();
  let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
    if (!line.startsWith('{')) continue;
    let msg; try { msg = JSON.parse(line); } catch (e) { continue; }
    if (msg.id !== undefined && waiters.has(msg.id)) { const w = waiters.get(msg.id); waiters.delete(msg.id); w(msg); }
  }
});
child.stderr.on('data', (d) => process.stderr.write('[srv] ' + d));

function rpc(method, params) {
  return new Promise((resolve, reject) => {
    const myid = ++id;
    waiters.set(myid, resolve);
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: myid, method, params }) + '\n');
    const tt = setTimeout(() => { if (waiters.has(myid)) { waiters.delete(myid); reject(new Error('timeout ' + method)); } }, 600000);
    tt.unref();
  });
}
function call(name, a) { return rpc('tools/call', { name, arguments: a || {} }); }
function body(r) { return JSON.parse(r.result.content[0].text); }

(async () => {
  await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
  child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  const list = await rpc('tools/list', {});
  const names = list.result.tools.map((t) => t.name);
  console.log('TOOLS=' + names.length);
  if (!tool) {
    console.log(names.join(','));
    child.stdin.end(); return;
  }
  if (!names.includes(tool)) { console.log('FALHA: tool nao existe: ' + tool); child.stdin.end(); process.exit(1); }
  const t0 = Date.now();
  const r = await call(tool, targs);
  const isErr = r.result && r.result.isError === true;
  const b = body(r);
  console.log(JSON.stringify({ tool, ms: Date.now() - t0, isError: isErr, exit: b.exit, verdict: b.verdict, body: b }, null, 1));
  child.stdin.end();
})().catch((e) => { console.error('ERRO: ' + e.message); child.stdin.end(); process.exit(2); });