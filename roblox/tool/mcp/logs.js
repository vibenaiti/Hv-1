// logs.js — leitor de logs do Fishstrap e do cliente Roblox para o MCP do HV-2.
// Motivo: o Fishstrap loga o ciclo inteiro (versao, launch, mods, flags) e o cliente loga join,
// place/universe, rede, erros e crash. Isto da visao sem precisar do executor vivo.
//
// Uso como CLI:
//   node logs.js --source fishstrap|roblox|both --tail 40 [--grep texto] [--since-min 30] [--level error|warn|all]
// Uso como modulo:
//   const { collectLogs } = require('./logs.js'); collectLogs({source:'both', tail:40})
require('./silent.js');   // SEMPRE primeiro: nenhum filho abre console (silent.js)
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');

const LOCAL = process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local');
const DIRS = {
  fishstrap: path.join(LOCAL, 'Fishstrap', 'Logs'),
  roblox: path.join(LOCAL, 'Roblox', 'logs'),
};

function listFiles(dir, limit) {
  let names = [];
  try { names = fs.readdirSync(dir); } catch { return []; }
  const out = names
    .filter((n) => n.toLowerCase().endsWith('.log'))
    .map((n) => {
      const p = path.join(dir, n);
      let st = null;
      try { st = fs.statSync(p); } catch { }
      return st ? { path: p, name: n, mtime: st.mtimeMs, size: st.size } : null;
    })
    .filter(Boolean)
    .sort((a, b) => b.mtime - a.mtime);
  return out.slice(0, limit || 3);
}

function readTail(file, maxBytes) {
  try {
    const st = fs.statSync(file);
    const start = Math.max(0, st.size - (maxBytes || 512 * 1024));
    const fd = fs.openSync(file, 'r');
    const buf = Buffer.alloc(st.size - start);
    fs.readSync(fd, buf, 0, buf.length, start);
    fs.closeSync(fd);
    return buf.toString('utf8');
  } catch { return ''; }
}

// Fishstrap: 2026-11-14T15:15:01Z [Classe::Metodo] mensagem
function parseFishstrapLine(line) {
  const m = line.match(/^(\d{4}-\d\d-\d\dT[\d:.]+Z)\s+\[([^\]]+)\]\s*(.*)$/);
  if (!m) return null;
  const msg = m[3];
  const low = msg.toLowerCase();
  let lvl = 'info';
  if (/\b(error|failed|fail|exception|fatal)\b/.test(low)) lvl = 'error';
  else if (/\b(warn|warning|retry|timeout)\b/.test(low)) lvl = 'warn';
  return { t: m[1], src: 'fishstrap', area: m[2], lvl, msg };
}

// Roblox: 2026-11-14T15:18:10.503Z,187.503799,2d98,6,Error [FLog::X] msg
function parseRobloxLine(line) {
  const m = line.match(/^(\d{4}-\d\d-\d\dT[\d:.]+Z),[^,]*,[^,]*,(\d+)(?:,(Info|Warning|Error|Debug))?\s+\[([^\]]+)\]\s*(.*)$/);
  if (!m) return null;
  const lvlNum = parseInt(m[2], 10);
  const named = m[3];
  // MEDIDO: o numero 6 acompanha Info E Error; quem desambigua e o NOME. Sem nome, mapeia a faixa.
  let lvl = 'info';
  if (named === 'Error') lvl = 'error';
  else if (named === 'Warning') lvl = 'warn';
  else if (!named) { if (lvlNum <= 2) lvl = 'error'; else if (lvlNum <= 5) lvl = 'warn'; }
  return { t: m[1], src: 'roblox', area: m[4], lvl, msg: m[5] };
}

const KEYS = [
  { re: /Roblox version|Version folder|VersionFolder|version-[0-9a-f]{16}/i, key: 'version' },
  { re: /Launching|Launch(ed)? Roblox|Starting Roblox|RobloxPlayerBeta\.exe/i, key: 'launch' },
  { re: /ApplyModifications|file mods|ModPreset/i, key: 'mods' },
  { re: /FastFlag|FlagProfile|ClientAppSettings/i, key: 'fastflags' },
  { re: /deeplink|joingame|Resolve-link/i, key: 'deeplink' },
  { re: /Joining game|placeId|place id|UniverseId|universe ?id/i, key: 'join' },
  { re: /Unauthorized|authentication|auth ticket|HTTP 40[13]|status 40[13]|invalid ticket/i, key: 'auth' },
  { re: /fatal error|Access Violation|exception code|BugCheck|terminated unexpectedly|minidump/i, key: 'crash' },
  { re: /HTTP error|status 5[0-9][0-9]|Connection timed out/i, key: 'httperr' },
  { re: /Tearing down|SessionTransitionFSM|Shutting down/i, key: 'end' },
];

function summarize(rows) {
  const s = {};
  for (const r of rows) {
    for (const k of KEYS) {
      if (k.re.test(r.msg) || (r.area && k.re.test(r.area))) {
        if (!s[k.key]) s[k.key] = [];
        if (s[k.key].length < 6 && !s[k.key].some((x) => x.msg === r.msg)) s[k.key].push(r);
      }
    }
  }
  return s;
}

function collectLogs(opts = {}) {
  const source = opts.source || 'both';
  const tail = Math.min(opts.tail || 60, 2000);
  const grep = opts.grep ? new RegExp(opts.grep, 'i') : null;
  const level = opts.level || 'all';
  const sinceMin = opts.since_min ? Number(opts.since_min) : 0;
  const cutoff = sinceMin ? Date.now() - sinceMin * 60000 : 0;

  const sources = source === 'both' ? ['fishstrap', 'roblox'] : [source];
  const files = [];
  let rows = [];

  for (const src of sources) {
    if (!DIRS[src]) return { ok: false, error: 'source invalida: ' + src };
    const list = listFiles(DIRS[src], src === 'roblox' ? 2 : 2);
    if (!list.length) { files.push({ src, dir: DIRS[src], found: 0 }); continue; }
    for (const f of list) {
      files.push({ src, path: f.path, size: f.size, mtime: new Date(f.mtime).toISOString() });
      const text = readTail(f.path, 512 * 1024);
      for (const line of text.split(/\r?\n/)) {
        if (!line.trim()) continue;
        const r = src === 'fishstrap' ? parseFishstrapLine(line) : parseRobloxLine(line);
        if (!r) continue;
        if (cutoff && Date.parse(r.t) < cutoff) continue;
        if (level !== 'all' && r.lvl !== level) continue;
        if (grep && !grep.test(r.msg) && !grep.test(r.area || '')) continue;
        rows.push(r);
      }
    }
  }

  rows.sort((a, b) => String(a.t).localeCompare(String(b.t)));
  const counts = { error: 0, warn: 0, info: 0 };
  for (const r of rows) counts[r.lvl] = (counts[r.lvl] || 0) + 1;
  const summary = summarize(rows);
  const picked = rows.slice(-tail);
  return {
    ok: true,
    files,
    counts,
    total: rows.length,
    summary: Object.fromEntries(Object.entries(summary).map(([k, v]) => [k, v.slice(-2).map((r) => `${r.t} ${r.area}: ${r.msg}`)])),
    lines: picked.map((r) => `${r.t} [${r.src}/${r.area || '-'}] ${r.lvl.toUpperCase()} ${r.msg}`),
  };
}

// ------------------------------------------------------------------ CLI
if (require.main === module) {
  const a = {};
  for (let i = 2; i < process.argv.length; i++) {
    const k = process.argv[i];
    if (!k.startsWith('--')) continue;
    const key = k.slice(2).replace(/-/g, '_');
    const v = process.argv[i + 1] && !process.argv[i + 1].startsWith('--') ? process.argv[++i] : true;
    a[key] = v;
  }
  const r = collectLogs({
    source: a.source || 'both',
    tail: a.tail ? Number(a.tail) : 40,
    grep: typeof a.grep === 'string' ? a.grep : undefined,
    level: typeof a.level === 'string' ? a.level : undefined,
    since_min: a.since_min ? Number(a.since_min) : undefined,
  });
  console.log(JSON.stringify(r, null, 1));
}

module.exports = { collectLogs, listFiles, parseFishstrapLine, parseRobloxLine, DIRS };