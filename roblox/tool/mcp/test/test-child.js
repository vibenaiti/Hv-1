'use strict';
// test-child.js — controle do detector: processo SEM console que dispara filhos de console.
// Uso: node test-child.js <modo: raw|silent> <N>
//   raw    = chama o child_process original (esperado: janelas de console visiveis)
//   silent = require('./silent.js') antes (esperado: nenhuma janela)
const mode = process.argv[2] || 'raw';
const N = Number(process.argv[3] || 6);
const tag = mode === 'silent' ? 'silent' : 'raw';

if (mode === 'silent') require('../silent.js');
const { execFileSync } = require('node:child_process');

const out = `C:\\hv\\hv2mcp\\test\\child-${tag}.marker`;
require('node:fs').writeFileSync(out, 'start ' + new Date().toISOString() + '\n');

for (let i = 0; i < N; i++) {
  // binario de console LONGO (~2 s) para o amostrador de 40 ms nao perder a janela
  try { execFileSync('C:\\Windows\\System32\\ping.exe', ['-n', '3', '127.0.0.1'], { encoding: 'utf8', timeout: 8000 }); } catch { }
  require('node:fs').appendFileSync(out, 'run ' + i + '\n');
}
require('node:fs').appendFileSync(out, 'done\n');