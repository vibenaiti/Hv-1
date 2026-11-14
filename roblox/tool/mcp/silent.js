'use strict';
// silent.js — silencio total dos filhos do MCP do HV-2.
//
// Problema medido: o servidor MCP e lancado por `cmd.exe /c run.cmd` e cada filho
// (hv_load/hv_mem/hv2ctl/tasklist/wevtutil/powershell/cmd /c *.cmd) e um binario de console.
// Quando o pai nao tem console, o Windows aloca um NOVO console para cada filho e a janela
// pisca na tela. `windowsHide: true` no Node vira CREATE_NO_WINDOW, que mata essa janela.
//
// Em vez de auditar ~20 call sites (um esquecido = uma janela piscando), este modulo
// intercepta o modulo nativo ANTES de qualquer destructuring `const {execFileSync} = ...`
// e forca windowsHide:true em toda criacao de processo. Requerido como PRIMEIRA linha.
const cp = require('node:child_process');

const FORCED = { windowsHide: true };

// spawn(command[, args][, options]) / execFile(file[, args][, options][, cb])
function shape(a, b, c) {
  let args = a, opts = b, cb = c;
  if (!Array.isArray(args)) { cb = opts; opts = args; args = undefined; }
  if (typeof opts === 'function') { cb = opts; opts = undefined; }
  return { args, opts, cb };
}

const origSpawn = cp.spawn;
cp.spawn = function (cmd, a, b, c) {
  const s = shape(a, b, c);
  return origSpawn.call(cp, cmd, s.args, Object.assign({}, FORCED, s.opts || {}), s.cb);
};

const origSpawnSync = cp.spawnSync;
cp.spawnSync = function (cmd, a, b) {
  const s = shape(a, b);
  return origSpawnSync.call(cp, cmd, s.args, Object.assign({}, FORCED, s.opts || {}));
};

const origExecFile = cp.execFile;
cp.execFile = function (file, a, b, c) {
  const s = shape(a, b, c);
  return origExecFile.call(cp, file, s.args, Object.assign({}, FORCED, s.opts || {}), s.cb);
};

const origExecFileSync = cp.execFileSync;
cp.execFileSync = function (file, a, b) {
  const s = shape(a, b);
  return origExecFileSync.call(cp, file, s.args, Object.assign({}, FORCED, s.opts || {}));
};

// exec(command[, options][, cb]) — roda por shell, mesmo tratamento
const origExec = cp.exec;
cp.exec = function (cmd, o, cb) {
  if (typeof o === 'function') { cb = o; o = undefined; }
  return origExec.call(cp, cmd, Object.assign({}, FORCED, o || {}), cb);
};

const origExecSync = cp.execSync;
cp.execSync = function (cmd, o) {
  return origExecSync.call(cp, cmd, Object.assign({}, FORCED, o || {}));
};

// fork(modulePath[, args][, options]) — usado para subprocessos JS
const origFork = cp.fork;
cp.fork = function (mod, a, b) {
  const s = shape(a, b);
  return origFork.call(cp, mod, s.args, Object.assign({}, FORCED, s.opts || {}));
};

module.exports = { FORCED, enforced: true };