// manifest.js — v1.60 E1: MANIFESTO DE DEPLOY COMPLETO (substitui a lista fixa de 6 modulos).
//
// Defeito medido que isto fecha: verify-mcp.sh comparava 6 dos 12 modulos; um modulo novo (crash.js)
// nao entrava na verificacao e podia ficar fora do deploy sem ninguem ver.
//
// O manifesto e' GERADO (nunca escrito a mao): todos os *.js do diretorio, com caminho relativo,
// sha256 NORMALIZADO EM LF (o checkout do git converte CRLF e isso nao e' codigo diferente), tamanho,
// versao e dependencias diretas. `check` falha se:
//   - existir .js no diretorio sem entrada no manifesto (MODULO_FORA_DO_MANIFESTO);
//   - entrada do manifesto sem arquivo (MANIFESTO_APONTA_AUSENTE);
//   - hash do arquivo != hash do manifesto (MANIFESTO_HASH_DIVERGE);
//   - o deploy tiver arquivo extra/ausente/divergente (DEPLOY_*).
//
// Uso (comando dedicado):
//   node roblox/mcp/manifest.js --write [--dir <dir>]
//   node roblox/mcp/manifest.js --check [--dir <dir>] [--deployed C:/hv/hv2mcp] [--json]
//   node roblox/mcp/manifest.js --deploy --to C:/hv/hv2mcp
'use strict';
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');

const SCHEMA = 1;
const MANIFEST = 'mcp.manifest.json';
const EXTRA_FILES = ['policy.config.json'];
const DEFAULT_DEPLOYED = process.env.HV2MCP_DEPLOYED || 'C:\\hv\\hv2mcp';

function shaFile(p) {
  try {
    const t = fs.readFileSync(p, 'utf8').split('\r\n').join('\n');   // LF normalizado: CRLF de checkout nao conta
    return crypto.createHash('sha256').update(t).digest('hex');
  } catch (e) { return null; }
}
function jsFiles(dir) {
  return fs.readdirSync(dir, { withFileTypes: true })
    .filter((e) => e.isFile() && /\.js$/i.test(e.name))
    .map((e) => e.name)
    .sort();
}
function serverVersion(dir) {
  try {
    const t = fs.readFileSync(path.join(dir, 'server.js'), 'utf8');
    const m = /SERVER\s*=\s*\{\s*name:\s*'hv2',\s*version:\s*'([^']+)'/.exec(t);
    if (m) return m[1];
    const m2 = /version:\s*'(\d+\.\d+\.\d+)'/.exec(t);
    return m2 ? m2[1] : null;
  } catch (e) { return null; }
}
// dependencias diretas: require('./x.js') internas + require('node:x') / require('x') externas
function depsOf(src) {
  const internal = new Set(), external = new Set();
  const re = /require\(\s*['"]([^'"]+)['"]\s*\)/g;
  let m;
  while ((m = re.exec(src))) {
    const d = m[1];
    if (d.startsWith('.')) internal.add(d.startsWith('./') ? d : './' + d.replace(/^\.\//, ''));
    else external.add(d);
  }
  return { deps: [...internal].sort(), external: [...external].sort() };
}

function build(dir) {
  const d = path.resolve(dir || __dirname);
  const version = serverVersion(d);
  const files = jsFiles(d).map((name) => {
    const p = path.join(d, name);
    const src = fs.readFileSync(p, 'utf8');
    const dep = depsOf(src);
    return {
      path: name,
      sha256: shaFile(p),
      bytes: fs.statSync(p).size,
      version,
      deps: dep.deps,
      external: dep.external,
    };
  });
  return {
    schema: SCHEMA,
    generated_by: 'node roblox/mcp/manifest.js --write',
    generated_at: new Date().toISOString(),
    root: path.basename(d),
    server_version: version,
    count: files.length,
    files,
  };
}

function write(dir) {
  const d = path.resolve(dir || __dirname);
  const man = build(d);
  const p = path.join(d, MANIFEST);
  fs.writeFileSync(p, JSON.stringify(man, null, 1) + '\n');
  return { ok: true, file: p, count: man.count, version: man.server_version, files: man.files.map((f) => f.path) };
}

function readManifest(dir) {
  try { return JSON.parse(fs.readFileSync(path.join(path.resolve(dir || __dirname), MANIFEST), 'utf8')); } catch (e) { return null; }
}

// check({dir, deployed, manifest}) -> {ok, errors:[{code,path,detail}], checks:{...}}
function check(o) {
  const opt = o || {};
  const d = path.resolve(opt.dir || __dirname);
  const errors = [];
  const man = opt.manifest || readManifest(d);
  const out = { ok: false, dir: d, deployed: opt.deployed ? path.resolve(opt.deployed) : null, errors, checks: {} };
  if (!man) {
    errors.push({ code: 'MANIFESTO_AUSENTE', path: path.join(d, MANIFEST), detail: 'rodar: node roblox/mcp/manifest.js --write' });
    return out;
  }
  const disk = jsFiles(d);
  const listed = new Map((man.files || []).map((f) => [f.path, f]));
  out.checks.n_disk = disk.length;
  out.checks.n_manifest = listed.size;
  out.checks.server_version = man.server_version;
  out.checks.manifest_version = serverVersion(d);

  for (const f of disk) if (!listed.has(f)) errors.push({ code: 'MODULO_FORA_DO_MANIFESTO', path: f, detail: '.js no diretorio sem entrada no manifesto (regenerar o manifesto)' });
  for (const [f] of listed) if (!disk.includes(f)) errors.push({ code: 'MANIFESTO_APONTA_AUSENTE', path: f, detail: 'entrada do manifesto sem arquivo no diretorio' });
  const hashBad = [];
  for (const f of disk) {
    const e = listed.get(f);
    if (!e) continue;
    const h = shaFile(path.join(d, f));
    if (h !== e.sha256) { hashBad.push(f); errors.push({ code: 'MANIFESTO_HASH_DIVERGE', path: f, detail: 'arquivo ' + String(h).slice(0, 12) + ' != manifesto ' + String(e.sha256).slice(0, 12) }); }
    if (e.version !== man.server_version) errors.push({ code: 'MANIFESTO_VERSAO_DIVERGE', path: f, detail: 'entrada v' + e.version + ' != servidor v' + man.server_version });
  }
  out.checks.n_hash_ok = disk.length - hashBad.length;

  if (out.deployed) {
    if (!fs.existsSync(out.deployed)) {
      errors.push({ code: 'DEPLOY_AUSENTE', path: out.deployed, detail: 'diretorio implantado nao existe' });
    } else {
      const dep = jsFiles(out.deployed);
      out.checks.n_deployed = dep.length;
      for (const f of dep) if (!listed.has(f)) errors.push({ code: 'DEPLOY_MODULO_EXTRA', path: f, detail: '.js no deploy sem entrada no manifesto' });
      for (const [f, e] of listed) {
        if (!dep.includes(f)) { errors.push({ code: 'DEPLOY_MODULO_AUSENTE', path: f, detail: 'modulo do manifesto nao esta no deploy' }); continue; }
        const h = shaFile(path.join(out.deployed, f));
        if (h !== e.sha256) errors.push({ code: 'DEPLOY_HASH_DIVERGE', path: f, detail: 'deploy ' + String(h).slice(0, 12) + ' != manifesto ' + String(e.sha256).slice(0, 12) });
      }
    }
  }
  out.ok = errors.length === 0;
  return out;
}

// deploy completo: copia TODO arquivo do manifesto e verifica o hash no destino
function deploy(o) {
  const opt = o || {};
  const d = path.resolve(opt.dir || __dirname);
  const to = path.resolve(opt.to || DEFAULT_DEPLOYED);
  const man = readManifest(d);
  if (!man) return { ok: false, errors: [{ code: 'MANIFESTO_AUSENTE', path: path.join(d, MANIFEST), detail: 'rodar --write antes do deploy' }] };
  fs.mkdirSync(to, { recursive: true });
  const copiados = [];
  for (const f of man.files) {
    const src = path.join(d, f.path);
    if (!fs.existsSync(src)) return { ok: false, errors: [{ code: 'MANIFESTO_APONTA_AUSENTE', path: f.path, detail: 'nao ha o que copiar' }] };
    fs.copyFileSync(src, path.join(to, f.path));
    copiados.push(f.path);
  }
  // o manifesto VAI junto: o servidor implantado precisa poder se auto-verificar (hv_manifest op=check)
  try { fs.copyFileSync(path.join(d, MANIFEST), path.join(to, MANIFEST)); } catch (e) { /* manifesto ausente ja' falhou acima */ }
  // configs versionadas que o runtime le (nao sao modulos .js, mas sem elas o deploy muda de comportamento)
  for (const extra of EXTRA_FILES) {
    try { if (fs.existsSync(path.join(d, extra))) fs.copyFileSync(path.join(d, extra), path.join(to, extra)); } catch (e) { /* opcional */ }
  }
  const c = check({ dir: d, deployed: to, manifest: man });
  return { ok: c.ok, to, copiados, n: copiados.length, errors: c.errors, checks: c.checks };
}

function main(argv) {
  const a = argv.slice(2);
  const flag = (n) => { const i = a.indexOf(n); return i >= 0 ? a[i + 1] : null; };
  const has = (n) => a.includes(n);
  const dir = flag('--dir') || __dirname;
  if (has('--write')) {
    const r = write(dir);
    console.log(JSON.stringify(r, null, 1));
    return 0;
  }
  if (has('--deploy')) {
    const r = deploy({ dir, to: flag('--to') || DEFAULT_DEPLOYED });
    console.log(JSON.stringify(r, null, 1));
    return r.ok ? 0 : 1;
  }
  // default: --check
  const r = check({ dir, deployed: flag('--deployed') || null });
  if (has('--json')) console.log(JSON.stringify(r, null, 1));
  else {
    console.log('manifest: ' + r.checks.n_manifest + ' modulos no manifesto, ' + r.checks.n_disk + ' no diretorio' +
      (r.checks.n_deployed !== undefined ? ', ' + r.checks.n_deployed + ' no deploy' : '') +
      ' | versao servidor=' + r.checks.server_version + ' manifesto=' + r.checks.manifest_version);
    for (const e of r.errors) console.log('FAIL ' + e.code + ' ' + e.path + ' — ' + e.detail);
    console.log(r.ok ? 'RESULTADO-MANIFEST: OK (' + r.checks.n_manifest + '/' + r.checks.n_disk + ')' : 'RESULTADO-MANIFEST: ' + r.errors.length + ' FAIL');
  }
  return r.ok ? 0 : 1;
}

module.exports = { SCHEMA, MANIFEST, DEFAULT_DEPLOYED, shaFile, jsFiles, serverVersion, depsOf, build, write, readManifest, check, deploy, main };

if (require.main === module) process.exit(main(process.argv));