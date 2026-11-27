// hvcall.js — chama UMA tool do hv2mcp e imprime o corpo JSON em UMA linha (uso manual/caca a bug).
// Uso: node hvcall.js <tool> '<json args>' [--server C:/hv/hv2mcp/server.js]
'use strict';
const { spawn } = require('node:child_process');
const SERVER = process.env.HV2MCP_SERVER || 'C:/hv/hv2mcp/server.js';
const a = process.argv.slice(2);
const tool = a[0];
let args = {};
if (a[1]) { try { args = JSON.parse(a[1]); } catch (e) { console.error('args invalidos: ' + e.message); process.exit(2); } }
const ch = spawn(process.execPath, [SERVER], { stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true });
let buf = '', id = 0; const w = new Map();
ch.stdout.on('data', (d) => {
  buf += d.toString(); let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
    if (!line.startsWith('{')) continue;
    let m; try { m = JSON.parse(line); } catch (e) { continue; }
    if (m.id !== undefined && w.has(m.id)) { const f = w.get(m.id); w.delete(m.id); f(m); }
  }
});
function rpc(method, params) {
  return new Promise((res) => { const my = ++id; w.set(my, res); ch.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: my, method, params }) + '\n'); });
}
(async () => {
  await rpc('initialize', { protocolVersion: '2024-11-05', capabilities: {} });
  const r = await rpc('tools/call', { name: tool, arguments: args });
  let body = {};
  try { body = JSON.parse(r.result.content[0].text); } catch (e) { body = { raw: r.result && r.result.content }; }
  console.log(JSON.stringify(body));
  ch.stdin.end();
  process.exit(0);
})();