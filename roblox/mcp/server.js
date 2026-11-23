#!/usr/bin/env node
// hv2mcp — servidor MCP local do HV-2 (executor Roblox sobre o hypervisor HV-1).
// JSON-RPC 2.0 por stdio (uma mensagem JSON por linha), sem dependencias.
//
// v2.4 (MCP): as primitivas forenses moram no hv2ctl.exe (C++, medido) e este servidor so' as expoe.
//  - TODO retorno carrega {tool, exit, verdict, sess{base,build,sid,dm,ts,exe}}.
//  - exit code nomeado propagado: 0=ok 3=sem_premissa 4=falso_positivo 5=instrumento_invalido.
//  - saida grande vai para arquivo: {truncated:true, log:"C:\\hv\\hv2out\\...", preview:"..."}.
//  - hv_batch: N comandos numa chamada (o MCP gasta 1 round-trip por tool).
require('./silent.js');   // SEMPRE primeiro: nenhum filho abre console (silent.js)
'use strict';
const { execFileSync, spawn } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const HV_ROOT = process.env.HV_ROOT || 'C:\\hv';
const CTL = process.env.HV2CTL || path.join(HV_ROOT, 'hv2ctl.exe');
const RBXCC = process.env.RBXCC || path.join(HV_ROOT, 'rbxcc.exe');
const HOST = process.env.HV2HOST || path.join(HV_ROOT, 'mo-rbx-host.exe');
const SCRIPTS = process.env.RBX_SCRIPTS || path.join(HV_ROOT, 'rbx-scripts');
const FSROOT = process.env.RBX_FS || path.join(HV_ROOT, 'rbx-fs');
const OUTDIR = process.env.HV2OUT || path.join(HV_ROOT, 'hv2out');
const REPO = process.env.HV_REPO || 'C:\\Users\\Administrator\\work\\hv-1';
const HVPY = process.env.HVPY || 'C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe';
const BASH = process.env.HVBASH || 'C:\\Program Files\\Git\\bin\\bash.exe';
const SERVER = { name: 'hv2', version: '2.12.0' };
const L = require('./ledger.js');      // v1.55 D1/D2: offsets REFUTED, rotas, prova fresca
const SST = require('./studio.js');    // v1.55 D4/D5/D6: place_run, listener, ui_delta, verify, release
const DOC = require('./doctor.js');    // v1.55 D3 + v1.60 E1: hv_doctor com security snapshot e 4 estados
const ST = require('./selftest.js');   // v1.55 D8 + v1.60 E1: positivo/negativo + casos da fundacao
const TG = require('./target.js');     // v1.60 E1: target_id imutavel + prova assinada
const FR = require('./freshness.js');  // v1.60 E1: estado de cache com freshness explicita
const SEC = require('./security.js');  // v1.60 E1: snapshot de seguranca + veredito
const CA = require('./crash_analyze.js'); // v1.60 E1: hv_crash_analyze
const TEL = require('./telemetry.js'); // v1.60 E1: eventos estruturados append-only
const MAN = require('./manifest.js');  // v1.60 E1: manifesto/deploy completo
const POL = require('./policy.js');    // v1.61 E2: taxonomia de risco + decide() antes de executar
const LK = require('./locks.js');      // v1.61 E2: locks por recurso (target/build/listener/ledger/...)
const MUT = require('./mutate.js');    // v1.61 E2: dry-run -> backup -> escrita -> side effect -> undo
const EXP = require('./experiment.js'); // v1.62 E3: experimento como entidade (plano -> attempt -> gates)
const BGT = require('./bench_gate.js'); // v1.62 E3: bench gate pre/post (inject|driver obrigatorio)
const SURF = require('./surface.js');   // v1.62 E3: superficie do alvo (regioes/modulos/mitigacoes)
const AR = require('./active_runs.js'); // v1.62 E3: registro de execucao ativa (build/test/experiment)
const BT = require('./bench_target.js'); // v1.63 E4: alvo de bancada descartavel (nunca o cliente)
const BSC = require('./bench_scenario.js'); // v1.63 E4: cenarios deterministicos da bancada
const BENCH = require('./bench_run.js');    // v1.63 E4: execucao de cenario como experimento + relatorio
const BIG = 48 * 1024;          // acima disto: grava arquivo e devolve preview
const CAP_DEFAULT = 64;
// E3 #9: allowlist de filesystem (escrita/delete) e teto de tamanho. Resolve .. e exige prefixo.
const FS_ALLOW = (process.env.HV2_FS_ALLOWLIST || [FSROOT, OUTDIR].join(';')).split(';').filter(Boolean);
const FS_MAX_BYTES = Number(process.env.HV2_FS_MAX_BYTES || 4 * 1024 * 1024);
function fsPathOf(p) { return path.resolve(FSROOT, String(p || '').replace(/^[\\/]+/, '')); }
function fsAllowed(p) {
  const r = path.resolve(p).toLowerCase();
  return FS_ALLOW.some((d) => { const dd = path.resolve(d).toLowerCase(); return r === dd || r.startsWith(dd + path.sep); });
}

// ---------------------------------------------------------------- transporte
function send(msg) { process.stdout.write(JSON.stringify(msg) + '\n'); }
function reply(id, result) { send({ jsonrpc: '2.0', id, result }); }
function fail(id, code, message) { send({ jsonrpc: '2.0', id, error: { code, message } }); }
function text(id, s, isError) { reply(id, { content: [{ type: 'text', text: s }], isError: isError === true }); }
function sleep(ms) { return new Promise((r) => setTimeout(r, ms)); }

// ---------------------------------------------------------------- ponte
function parseOut(out) {
  const lines = String(out || '').split(/\r?\n/).filter((l) => l.trim().startsWith('{'));
  if (!lines.length) return null;
  try { return JSON.parse(lines[lines.length - 1]); } catch (e) { return null; }
}

// exit != 0 NAO e' falha de transporte: 3/4/5 sao vereditos. A saida JSON continua valida.
function exec5(file, args, timeout, opts) {
  const o = Object.assign({ encoding: 'utf8', windowsHide: true, timeout, maxBuffer: 1 << 26 }, opts || {});
  try {
    const out = execFileSync(file, args, o);
    return { json: parseOut(out), raw: out, exit: 0 };
  } catch (e) {
    const out = (e && e.stdout) ? String(e.stdout) : '';
    const err = (e && e.stderr) ? String(e.stderr) : '';
    const json = parseOut(out);
    const code = (e && typeof e.status === 'number') ? e.status : (e && e.killed ? 124 : 1);
    return { json, raw: out || err, exit: code, error: e && e.message };
  }
}

function ctl(args, timeout = 120000) {
  const r = exec5(CTL, args, timeout);
  if (r.json) {
    if (r.exit !== 0 && r.json.exit === undefined) r.json.exit = r.exit;
    // v1.65: spill do hv2ctl (>48 KB) virou envelope valido com o caminho; o detalhe esta no arquivo.
    // Le de volta para o consumidor nao perder a lista (quem quiser payload menor usa --page/--cursor).
    if (r.json.truncated === true && r.json.log && fs.existsSync(String(r.json.log))) {
      try {
        const full = JSON.parse(fs.readFileSync(String(r.json.log), 'utf8'));
        full.was_truncated = true;
        full.spill_log = r.json.log;
        return full;
      } catch (e) { /* mantem o envelope truncado */ }
    }
    return r.json;
  }
  return { ok: false, verdict: 'instrumento_invalido', exit: r.exit || 1, error: r.error || 'hv2ctl sem saida JSON', raw: String(r.raw).slice(0, 2000) };
}
function ui(payload, timeout = 60000) { return ctl(['uis', JSON.stringify(payload)], timeout); }

// ---------------------------------------------------------------- saida grande -> arquivo
function spill(tool, tid, obj) {
  const s = JSON.stringify(obj);
  if (s.length <= BIG) return obj;
  fs.mkdirSync(OUTDIR, { recursive: true });
  const p = path.join(OUTDIR, `mcp-${tool}-${Date.now()}-${tid}.json`);
  fs.writeFileSync(p, s);
  const preview = s.slice(0, 4000);
  return { ok: obj.ok !== false, truncated: true, bytes: s.length, log: p, tool, verdict: obj.verdict, exit: obj.exit, preview };
}

// cap numerico explicito em toda lista que o host controla
function capOf(a, def) {
  const v = Number.isFinite(a.max) ? a.max : (Number.isFinite(a.cap) ? a.cap : def);
  return Math.max(1, Math.min(2000, Math.floor(v || def)));
}

// ---------------------------------------------------------------- ferramentas
const T = (name, description, props, required) => ({
  name, description,
  inputSchema: { type: 'object', properties: props || {}, required: required || [], additionalProperties: false },
});

const TOOLS = [
  // ---- estado / sessao
  T('hv_status', 'Estado do executor vivo: pid, base, jogo, WS alvo, lock, overlay/painel, jogadores.'),
  T('hv_client', 'CICLO DE VIDA DO CLIENTE ROBLOX (nao toca memoria): op=status devolve pid/pids, alive, state closed|gamelib_or_loading|in_place, place_id/datamodel quando em jogo, build/sessao, anchor, auth_403 e ultimo crash; op=start sobe o cliente instalado no gamelib (RobloxPlayerBeta.exe --fast) e espera o processo; op=stop fecha (WM_CLOSE e, se preciso, taskkill /F) e confirma pids_after=0; op=restart = stop+start; op=wait_ready espera o DataModel ficar legivel (join manual no gamelib conta) ate timeout_ms; op=join tenta o deep link do Fishstrap e, sem ticket, devolve MANUAL_JOIN_REQUIRED com a instrucao. O join por clique no gamelib e MANUAL (o deep link sem ticket da 403).',
    { op: { type: 'string', enum: ['status', 'start', 'stop', 'restart', 'wait_ready', 'join'] },
      timeout_ms: { type: 'integer', description: 'timeout de start/wait_ready/join (default 60s/120s/15s)' },
      place_id: { type: 'string', description: 'place esperado no join/wait_ready (default C:/hv/live_place.txt)' },
      force: { type: 'boolean', description: 'stop: pula o WM_CLOSE e usa taskkill /F direto' } }),
  T('hv_smap', 'MAPA DE SESSAO (barato, ~30 ms): base, build (PE TimeDateStamp+SizeOfImage), sid (FILETIME de criacao do processo), regioes, threads, MB commit/reserve/free, DataModel ja resolvido. Use ANTES de publicar qualquer numero: sid diferente = numero de outra sessao.'),
  T('hv_dm', 'DataModel/minimo: datamodel, place_id, game_id, workspace, job_id, servidor. ANCORA PERSISTENTE (C:/hv/hv2mcp-dm-anchor.txt) revalidada por pid+sid+build_hash+conteudo (place_id + hash FNV de campos estaveis) e por idade (default 5 s; vencida -> revalida por log+hash e renova ts, sem varredura). cache.hit=true = 20-50 ms; refresh=true forca leitura nova. Codigos: ERROR_DM_CACHE (ancora rejeitada) x ERROR_CHAIN_DEAD (sem ancora e cadeia morta). Resposta COMPACTA: cache.hit/age_ms + cache_age_ms (idade da ancora) + session_age_s (uptime do processo) sao idades DIFERENTES; verbose=true devolve dm_cache, age_kind, source/captured_at/anchor e o caminho completo do exe.',
    { refresh: { type: 'boolean', description: 'ignora a ancora e remede o DataModel (reancora)' },
      verbose: { type: 'boolean', description: 'inclui dm_cache, age_kind, cache.source/captured_at/anchor e o caminho completo do exe' },
      validate_only: { type: 'boolean', description: 'valida a ancora (build/pid/sid/dhash/idade) SEM rescan ancorado; em rejeicao devolve ERROR_DM_CACHE + stale_reason e datamodel=0x0 (teste/diagnostico)' },
      max_age_ms: { type: 'integer', description: 'idade maxima da ancora antes de revalidar (default 5000)' } }),
  T('hv_probe', 'Cadeia completa do DataModel: place, game id, job, servidor, local player, posicao, Humanoid e camera (pode levar ~200 s na primeira vez: varredura ancorada).'),
  // ---- memoria
  T('hv_read', 'Le memoria do processo alvo por VA. Canais: CR3-walk (fisico) e ReadProcessMemory (user-mode, faz page-in). Se o fisico falhar em pagina paged-out, o fallback RPM roda sozinho e method=rpm_fallback/page_in=true; --rwm forca o RPM. Se AMBOS falharem (VA invalido ou pagina sem backing), o erro e NOMEADO: ERROR_READ_FISICA + fallback_tried=true (nunca um zero silencioso).',
    { va: { type: 'string' }, n: { type: 'integer', default: 32 }, as_text: { type: 'boolean', default: false },
      rwm: { type: 'boolean', description: 'forca o canal user-mode (ReadProcessMemory) para testar o fallback page-in' } }, ['va']),
  T('hv_write', 'Escreve bytes (hex) no processo alvo e devolve readback.',
    { va: { type: 'string' }, hex: { type: 'string' } }, ['va', 'hex']),
  T('hv_needle', 'AGULHA EM LOTE: varre a memoria viva em chunks de 1 MiB e devolve os slots (VA, regiao, protect, type) com coverage MB_varridos/MB_totais, reads_ok/falhas e ms. Cada hit e re-lido (reread_ok). ~470 MB/s. ORACULO (#4): oracle=<campo do probe> devolve o VA cujo valor casa com o campo (datamodel|workspace|place_id|game_id|job_id|server), seguindo oracle_hop (ex. +0x1a0 ou *+0x18); 1 chamada no lugar de 1 sondagem por candidato. PAGINACAO (#5): cursor+page devolvem um bloco de slots com next_cursor.',
    {
      route_family: { type: 'string', description: 'v1.55: familia de rota; com 3 refutacoes a tentativa aborta ANTES de tocar o alvo (ERROR_NAO_HA_9A_CLASSE)' },
      pattern: { type: 'string', description: 'qword hex (16 chars) | bytes hex | texto' },
      type: { type: 'string', enum: ['qword', 'hex', 'str'], default: 'qword' },
      max: { type: 'integer', description: 'cap de slots devolvidos (default 64, max 2000)' },
      chunk: { type: 'integer', description: 'bytes por ReadProcessMemory (default 1048576)' },
      max_bytes: { type: 'integer', description: 'teto de bytes varridos (default: tudo)' },
      prot: { type: 'string', enum: ['rw', 'rx', 'any'] },
      mem: { type: 'string', enum: ['private', 'image', 'any'] },
      align: { type: 'integer', description: 'passo de comparacao (default 8 p/ qword)' },
      tick_ms: { type: 'integer', description: 'mantem o cliente em tick durante a varredura' },
      oracle: { type: 'string', enum: ['datamodel', 'dm', 'workspace', 'place_id', 'game_id', 'job_id', 'server'], description: 'resolvedor por oraculo: campo do probe cujo valor identifica o VA certo' },
      oracle_hop: { type: 'string', description: 'onde ler o campo: +0x1a0 (no proprio hit), *+0x18 (dereferencia o hit e soma), *+0x18+0x10' },
      oracle_type: { type: 'string', enum: ['qword', 'u32', 'str'], description: 'tipo do campo (default qword; job_id/server = str)' },
      oracle_eq: { type: 'string', description: 'valor esperado explicito (teste/replay); aceita 0x... ou decimal' },
      oracle_max: { type: 'integer', description: 'cap de candidatos checados pelo oraculo (default 4096)' },
      start: { type: 'string', description: 'VA inicial da varredura (reduz o universo)' },
      end: { type: 'string', description: 'VA final (exclusivo)' },
      cursor: { type: 'integer', description: 'paginacao: indice do primeiro slot devolvido' },
      page: { type: 'integer', description: 'paginacao: slots por pagina (default: todos)' },
    }, ['pattern']),
  T('hv_chain', 'CADEIA DECLARATIVA: start (0xVA ou base+0xOFF) + hops ("+0x78" le qword e segue, "+0x78:u32" le e para, "+0x78:hex32" le bytes). Por salto devolve VA, protect/type, legivel? e hex. Toda rota de sessao era isso feito a mao.',
    { start: { type: 'string' }, hops: { type: 'array', items: { type: 'string' } }, tick_ms: { type: 'integer' }, route_family: { type: 'string' } }, ['start']),
  T('hv_valid', 'VALIDADOR PLUGAVEL (tstring|classname|proto|luatable|lua_state) com --plant: constroi o controle positivo E o negativo em memoria do alvo e devolve instrument_validated. Regra embutida: nunca devolve count=0 sem controle positivo (exit 5). tstring sabe as DUAS regras (len@0x0C e len@0x10) e diz qual fechou.',
    {
      validator: { type: 'string', enum: ['tstring', 'classname', 'proto', 'luatable', 'lua_state'] },
      va: { type: 'string' }, plant: { type: 'boolean' },
      k: { type: 'string' }, sizek: { type: 'string' }, code: { type: 'string' }, sizecode: { type: 'string' },
    }, ['validator', 'va']),
  T('hv_ts', 'Atalho de valid tstring: len, regra (0x0C ou 0x10), texto e hex em uma chamada.',
    { va: { type: 'string' }, plant: { type: 'boolean' } }, ['va']),
  T('hv_offsets', 'REGISTRO DE OFFSETS medidos por sessao/build. op=check lista nomes (OFF_TS_PTR,OFF_DM_SCRCTX,...): cada um volta live|dead + a evidencia que o matou. op=record grava NAME=VA em C:\\hv\\hv-offsets.jsonl. op=list devolve o registro.',
    {
      op: { type: 'string', enum: ['check', 'record', 'list', 'refute'] },
      names: { type: 'string', description: 'op=check: lista separada por virgula' },
      name: { type: 'string' }, va: { type: 'string' },
      proof: { type: 'object', description: 'op=refute: {n, how, evidence} — sem isso a gravacao e recusada (LEDGER_SEM_PROVA)' },
      build_hash: { type: 'string' }, max_age_ms: { type: 'integer' },
    }, ['op']),
  // ---- threads / mapa
  T('hv_threads', 'CONTEXT_FULL de todas as threads com disciplina embutida: alinhamento 16, contraprova buffer+8 (tem de dar err=998), RIP por modulo e stack scan (validado por .pdata quando a tabela existe; senao rx_scan, declarado).',
    { max: { type: 'integer', description: 'cap de threads devolvidas' }, stack_words: { type: 'integer', default: 256 }, tick_ms: { type: 'integer' } }),
  T('hv_protmap', 'Mapa agregado por (State,Type,Protect) com MB e contagem; --free inclui as linhas MEM_FREE.',
    { free: { type: 'boolean' }, min_mb: { type: 'integer' } }),
  T('hv_tick', 'Mantem o cliente EM TICK durante a medicao (bait de CFrame no Primitive do HumanoidRootPart) e devolve iters + engine_overrides. Sem isso, amostrar "rajadas" de VM e loteria.',
    { ms: { type: 'integer', default: 2000 }, dry: { type: 'boolean' } }),
  // ---- diff / snapshot
  T('hv_snap', 'Snapshot: mapa de regioes (default) ou CFrame/posicao dos Parts do personagem (parts=true) para arquivo JSON.',
    { file: { type: 'string' }, parts: { type: 'boolean' }, max: { type: 'integer' } }),
  T('hv_diff', 'Compara o mapa atual com um snapshot: new_rx_regions/new_rx_bytes (o criterio "0 paginas RX novas"), gone_pages, protect_changes + detalhe. Recusa comparar snapshot de outra sessao (exit 3).',
    { file: { type: 'string' }, max_age_ms: { type: 'integer' } }),
  T('hv_restore', 'Restaura posicao/rotacao dos Parts a partir de um snapshot --parts, conferindo nome+classe+primitive VA antes de escrever (nao escreve em objeto que mudou).',
    { file: { type: 'string' }, dry: { type: 'boolean' }, max_age_ms: { type: 'integer' } }, ['file']),
  // ---- jogo
  T('hv_players', 'Jogadores com posicao, distancia do local player, vida e UserId.'),
  T('hv_radar', 'N ticks de radar (posicoes por tick).',
    { ticks: { type: 'integer', default: 1 }, interval_ms: { type: 'integer', default: 500 } }),
  T('hv_scripts', 'Walk de LocalScript/ModuleScript/Script (nome, VA, bytecode, hash).',
    { root: { type: 'string' }, depth: { type: 'integer', default: 6 } }),
  T('hv_instance', 'Instancia por VA: classe/nome/parent, filho por nome ou arvore ate N niveis.',
    { va: { type: 'string' }, child: { type: 'string' }, depth: { type: 'integer', default: 0 } }, ['va']),
  T('hv_modules', 'Manifesto de modulos (full/partial/absent + motivo).'),
  T('hv_exec', 'Executa Luau no cliente vivo (mesmo caminho do EXECUTE) e devolve o log.',
    { code: { type: 'string' }, wait_ms: { type: 'integer', default: 1200 } }, ['code']),
  T('hv_exec_file', 'Executa arquivo .lua/.luau local (empacota require quando necessario).',
    { path: { type: 'string' }, wait_ms: { type: 'integer', default: 1500 } }, ['path']),
  T('hv_exec_url', 'Baixa um script da web (game:HttpGet) e executa no cliente vivo.',
    { url: { type: 'string' }, wait_ms: { type: 'integer', default: 2000 } }, ['url']),
  T('hv_log', 'Ultimas linhas do log do executor.', { n: { type: 'integer', default: 60 } }),
  T('hv_logs', 'Logs do Fishstrap e do cliente Roblox (join, place/universe, rede, erros, crash): resumo destilado + linhas filtradas.',
    {
      source: { type: 'string', enum: ['fishstrap', 'roblox', 'both'], default: 'both' },
      tail: { type: 'integer' }, grep: { type: 'string' },
      level: { type: 'string', enum: ['all', 'error', 'warn', 'info'], default: 'all' },
      since_min: { type: 'integer' },
    }),
  T('hv_pstate', 'Estado de injecao medido: pids, modulos do alvo, bytes do entry de user32!PeekMessageW, prova, ultimas injecoes/escritas.',
    { pid: { type: 'integer' } }),
  T('hv_mem_read', 'Le memoria do alvo por VA (ou modulo!export). Somente leitura.',
    { pid: { type: 'integer' }, va: { type: 'string' }, export: { type: 'string' }, n: { type: 'integer', default: 32 } }),
  T('hv_mem_write', 'ESCRITA SEGURA: dry-run por padrao; confirm=true grava backup, aplica e verifica; entra no ledger com id para undo.',
    { pid: { type: 'integer' }, va: { type: 'string' }, hex: { type: 'string' }, confirm: { type: 'boolean', default: false } }, ['va', 'hex']),
  T('hv_mem_undo', 'Restaura bytes de um backup do ledger (id devolvido por hv_mem_write).', { id: { type: 'string' } }, ['id']),
  T('hv_inject', 'Roda o injetor (load = mapa manual + bootstrap; patch = hot-patch simples), devolve saida parseada e a prova.',
    { pid: { type: 'integer' }, which: { type: 'string', enum: ['load', 'patch'], default: 'load' }, dll: { type: 'string' }, export: { type: 'string' }, args: { type: 'array', items: { type: 'string' } }, timeout_ms: { type: 'integer' } }),
  T('hv_events', 'Linha do tempo unificada com veredito: exit codes do watcher, nao-tratadas, minidumps, crashes e WER.',
    { tail: { type: 'integer', default: 40 }, pid: { type: 'integer' } }),
  T('hv_watch', 'Watcher do processo (exit code no instante da morte + stall do heartbeat). action=start|status|stop.',
    { action: { type: 'string', enum: ['start', 'status', 'stop'], default: 'start' }, pid: { type: 'integer' }, stall_sec: { type: 'integer', default: 20 } }),
  T('hv_crash', 'Forense rapida: minidumps, crashes do cliente e logs de CrashHandler.'),
  T('hv_report', 'Relatorio unico: estado do cliente, engine de hook, ticks, ultima injecao, ultima escrita e crashes.'),
  T('hv_ui', 'Controle da UI: overlay, painel, aba, WS alvo, lock, JP, hotkey, quit.',
    { overlay: { type: 'boolean' }, panel: { type: 'boolean' }, tab: { type: 'integer' }, ws: { type: 'number' }, lock: { type: 'boolean' }, jp_index: { type: 'integer' }, vk: { type: 'integer' }, quit: { type: 'boolean' } }),
  T('hv_fs', 'Filesystem do sandbox (C:\\hv\\rbx-fs) e leitura de scripts sob C:\\hv.',
    { op: { type: 'string', enum: ['read', 'write', 'list', 'delete'] }, path: { type: 'string' }, data: { type: 'string' } }, ['op', 'path']),
  T('hv_build', 'Compilador acoplado: downlevel, bundle, minify (darklua) ou check de sintaxe.',
    { op: { type: 'string', enum: ['downlevel', 'bundle', 'minify', 'check'] }, input: { type: 'string' }, output: { type: 'string' } }, ['op', 'input']),
  T('hv_library', 'Biblioteca de scripts externos: list, fetch (URL), run, autoload, remove.',
    { op: { type: 'string', enum: ['list', 'fetch', 'run', 'autoload', 'remove'] }, name: { type: 'string' }, url: { type: 'string' } }, ['op']),
  T('hv_test_run', 'Roda um teste no executor vivo e devolve so o log dele.',
    { code: { type: 'string' }, path: { type: 'string' }, wait_ms: { type: 'integer', default: 4000 } }),
  T('hv_compat_probe', 'Audita script externo (URL ou arquivo): A roda, B roda com limitacao nomeada, C bloqueado.',
    { target: { type: 'string' }, runner: { type: 'string', enum: ['live', 'host'] }, strict: { type: 'boolean' }, budget_s: { type: 'integer' } }, ['target']),
  // ---- higiene de sessao / lote / canonico / probes promovidos
  T('hv_batch', 'N comandos numa chamada (economiza round-trip do MCP; cap 64). Cada item {tool, args}; valida ferramenta+schema+confirmacao ANTES, roda em sequencia com budget_ms total e devolve verdict/exit/dry_run por item. hv_mem_write e aceito com dry-run por item (default); allow_confirm=true + confirm=true libera execucao real pelo pipeline normal (politica/prova/lock/backup/undo). Nao aceita exec/canon/hv_write.',
    { calls: { type: 'array', items: { type: 'object' } }, budget_ms: { type: 'integer', description: 'orcamento total; ao estourar, para e diz stopped=budget_ms' },
      allow_confirm: { type: 'boolean', description: 'libera hv_mem_write com confirm=true no lote (default false)' },
      dry_run_all: { type: 'boolean', default: true, description: 'default TRUE: toda mutacao do lote e plano; execucao real exige dry_run_all=false + allow_confirm=true + confirm=true' } }, ['calls']),
  T('hv_canon', 'Canonico DETACHED: action=start dispara scripts/run_tests.sh com log em arquivo e devolve pid+log (o agregado nao cabe no foreground de 420 s); action=status devolve a ultima linha de progresso e o EXIT= quando terminou.',
    { action: { type: 'string', enum: ['start', 'status'], default: 'status' }, repo: { type: 'string' }, script: { type: 'string' } }),
  T('hv_probes', 'Probes reaproveitados promovidos a tool (mesmo caminho de 6 rodadas): aob_info, aob_dm, aob_scan, aob_strings, client_ready, d2_l80, d4_ext_verify. Devolve stdout, ultima linha JSON e caminho do log.',
    {
      name: { type: 'string', enum: ['aob_info', 'aob_dm', 'aob_scan', 'aob_strings', 'client_ready', 'd2_l80', 'd4_ext_verify'] },
      args: { type: 'array', items: { type: 'string' } },
      timeout_ms: { type: 'integer', default: 180000 },
    }, ['name']),
  // ---- v1.55: memoria de prova, canal do lugar, diagnostico, aliases, selftest
  T('hv_doctor', 'DIAGNOSTICO EM UMA CHAMADA (wall < 3 s): verdict ok|degraded|blocked|unknown (funcao pura dos fatos medidos; NUNCA ok com bugcheck recente, cliente fechado ou listener morto), pode_medir, cliente{pid,base,build,place,job,ready}, canal, offsets_ok{build,build_state}, listener{state,dead_for_ms,restart_allowed}, studio{mode,mode_is_current,freshness}, security{hvci,vbs,kdnet,mitigations,boot,uptime,drivers,bugchecks,minidumps,active_suites,locks}, actions{memory_read,memory_write,inject,place_run}, warnings[], proximo_passo.'),
  T('hv_route_ledger', 'LEDGER DE ROTAS. op=list devolve as familias refutadas; op=refute {family, proof{n,how,evidence}} grava REFUTED (sem prova -> LEDGER_SEM_PROVA); op=attempt testa a familia ANTES de tocar o alvo: com N=3 refutacoes da mesma familia devolve ERROR_NAO_HA_9A_CLASSE e target_touched=false.',
    {
      op: { type: 'string', enum: ['list', 'refute', 'attempt'], default: 'list' },
      family: { type: 'string' },
      build_hash: { type: 'string' },
      proof: { type: 'object', description: '{n, how, evidence} - sem isso REFUTED nao grava' },
    }, ['op']),
  T('hv_place_run', 'Entrega pelo LUGAR via StudioMCP: autora Script (run_mode=server) ou LocalScript (run_mode=client) com o FONTE do arquivo, roda o play, coleta o evento do listener, poe sha_src==sha_readback e limpa. Recusa com ERROR_LISTENER_MORTO antes de rodar se o listener estiver morto (nunca events=0 por instrumento).',
    {
      script: { type: 'string', description: 'arquivo .lua a autorar' },
      run_mode: { type: 'string', enum: ['server', 'client'], default: 'server', description: 'ONDE o script roda (server=Script, client=LocalScript). NAO e o modo de politica' },
      mode: { type: 'string', enum: ['server', 'client'], description: 'DEPRECADO: use run_mode (E3 #8). Emite warning na telemetria' },
      also_server: { type: 'string', description: 'segundo script (relay) em ServerScriptService' },
      wait_s: { type: 'integer', default: 20 },
      console_grep: { type: 'string' },
      clean: { type: 'boolean', default: true },
      name: { type: 'string' },
      require_listener: { type: 'boolean', default: true },
      timeout_ms: { type: 'integer' },
    }, ['script']),
  T('hv_place_clean', 'LEFTOVERS do lugar: lista (e com apply=true remove) Scripts de rodadas anteriores por prefixo (default HVPlace_,HVClient_,HVRelay_) em ServerScriptService/StarterPlayerScripts + HVRelay. Rodar ANTES de medir: leftover gera evento extra.',
    { prefixes: { type: 'array', items: { type: 'string' } }, apply: { type: 'boolean', default: false }, timeout_ms: { type: 'integer' } }),
  T('hv_listener', 'LISTENER do efeito fora do processo (e1_listener.py, C:/hv/e1_events.log). op=start sobe detached e faz health check (TCP + GET /health) em vez de espera cega; op=stop; op=health. Morto -> ERROR_LISTENER_MORTO com o que destrava.',
    { op: { type: 'string', enum: ['start', 'stop', 'health'], default: 'health' }, port: { type: 'integer' }, life_s: { type: 'integer' } }, ['op']),
  T('hv_ui_delta', 'DELTA de UI na VM DO CLIENTE em um comando: settle do PlayerGui + snapshot + delta por classe + new_guis + ret_type, e control=true roda o MESMO harness sem o projeto (controle negativo do instrumento). Publica por LocalScript + relay (HTTP e server-only).',
    {
      project: { type: 'string', description: 'arquivo .lua do projeto' },
      control: { type: 'boolean', default: false },
      also_server: { type: 'string' },
      wait_s: { type: 'integer', default: 45 },
      console_grep: { type: 'string' },
      timeout_ms: { type: 'integer' },
    }, ['project']),
  T('hv_verify', 'CANONICO sem passar NOTES= a mao: deriva as notas do ULTIMO release-notes-v*.md do repo, roda verify-all.sh e devolve PASS/FAIL/SKIP + log. Recusa se nao houver nota.',
    { no_build: { type: 'boolean', default: true }, notes_only: { type: 'boolean', default: false }, timeout_ms: { type: 'integer' } }),
  T('hv_release', 'Monta a secao de binarios (sha256 REAL de cada binario do disco) para a nota da versao. tree suja -> RELEASE_TREE_SUJA com a lista; HEAD != origin/main -> RELEASE_HEAD_NAO_PUBLICADO. write=true grava na nota.',
    { version: { type: 'string' }, notes: { type: 'string' }, write: { type: 'boolean', default: false } }),
  T('hv_selftest', 'SELFTEST do servidor: positivo (declarada + schema + handler roteavel) e NEGATIVO por tool (chamada real recusada com erro nomeado; caso derivado do schema garante um negativo por tool). run_mode=schema (default, offline) ou live. mode= e DEPRECADO (use run_mode).',
    { run_mode: { type: 'string', enum: ['schema', 'live'], default: 'schema', description: 'schema=offline, live=com alvo. NAO e o modo de politica' },
      mode: { type: 'string', enum: ['schema', 'live'], description: 'DEPRECADO: use run_mode (E3 #8)' } }),
  T('hv_where', 'ESTADO PARA COMECAR em UMA chamada (antes eram 3): sessao (pid/base/build/sid/dm/age_s) + cadeia do DataModel + offsets vivos/refutados da build + proximo_passo.'),
  T('hv_see', 'Alias de leitura com texto por default: bytes de VA como string (n=64).', { va: { type: 'string' }, n: { type: 'integer', default: 64 }, as_text: { type: 'boolean', default: true } }, ['va']),
  T('hv_look', 'Alias de mapa: protmap agregado por (State,Type,Protect) em MB.', { free: { type: 'boolean' }, min_mb: { type: 'integer' } }),
  T('hv_poke', 'Alias de escrita: escreve bytes hex no alvo e devolve readback.', { va: { type: 'string' }, hex: { type: 'string' } }, ['va', 'hex']),
  T('hv_run', 'Alias de execucao: roda Luau no cliente vivo (mesmo caminho do hv_exec).', { code: { type: 'string' }, wait_ms: { type: 'integer' } }, ['code']),
  T('hv_grab', 'Alias de snapshot: mapa de regioes (ou parts=true) para arquivo JSON, com prova {pid,base,build,ts}.', { file: { type: 'string' }, parts: { type: 'boolean' }, max: { type: 'integer' } }),
  T('hv_ps', 'Alias de jogadores: posicao, distancia do local player, vida e UserId.'),
  // ---- v1.60 E1: fundacao de confianca (identidade do alvo, crash estruturado, listener, manifesto)
  T('hv_target', 'IDENTIDADE IMUTAVEL DO ALVO: target_id=tgt_<sha256> derivado de machine_id+boot_id+pid+base+build+sha256(exe)+session_id, com evidence{fonte,valor,precision} por componente e identity_complete. Sem alvo -> target_present:false (nunca um alvo inventado). Informe target_id em qualquer tool para exigir que ela rode no MESMO alvo (ERROR_TARGET_MISMATCH).'),
  T('hv_crash_analyze', 'ANALISE ESTRUTURADA DE CRASH: bugcheck{code,name,parameters}, process, faulting_module, stack_summary, modulos da pilha, evidence{dump_path,kd_output_path,event_log_refs} e classification{likely_cause,confidence,action}. Fonte: dump (kd -z "!analyze -v") e/ou evento 1001 do log System. Sem kd -> analysis_status:"unavailable" com os dados brutos preservados. Resultado entra no ledger como kind=crash_analysis e NAO refuta rota sozinho.',
    { dump: { type: 'string', description: 'caminho do .dmp (opcional)' }, crash_id: { type: 'string', description: 'crash_... devolvido por hv_crash_analyze/hv_crash' },
      since_min: { type: 'integer', description: 'janela para escolher o crash mais recente (default 10080 = 7 dias)' },
      kd_timeout_ms: { type: 'integer', description: 'timeout do kd (default 120000)' }, skip_kd: { type: 'boolean' }, refresh: { type: 'boolean' } }),
  T('hv_listener_restart', "RESTART EXPLICITO do listener (stop + start + health check). Nunca automatico: o doctor sugere quando e' seguro; esta tool so faz quando chamada. Devolve previous{pid,state,dead_for_ms}.",
    { port: { type: 'integer' }, life_s: { type: 'integer' } }),
  T('hv_manifest', 'MANIFESTO/Deploy: op=check compara repo x manifesto x servidor implantado (hash sha256 normalizado LF; modulo fora do manifesto -> MODULO_FORA_DO_MANIFESTO); op=write regenera mcp.manifest.json; op=deploy copia todos os modulos e verifica o destino.',
    { op: { type: 'string', enum: ['check', 'write', 'deploy'], default: 'check' }, dir: { type: 'string' }, to: { type: 'string' }, deployed: { type: 'string' } }),
  T('hv_telemetry', 'TELEMETRIA append-only (JSONL): ultimos eventos estruturados (tool_invocation, policy_decision, proof_validation, target_mismatch, crash_analysis, cache_staleness, listener_lifecycle, manifest_verify, lock_*, side_effect, dry_run, undo, backup, binary_hash, crash_quarantine), correlacionaveis por request_id. Conteudo de memoria/hex/payload e caminhos completos sao redigidos na origem.',
    { tail: { type: 'integer', default: 50 }, kind: { type: 'string' }, full: { type: 'boolean', default: false } }),
  // ---- v1.61 E2: politica e locks
  T('hv_policy', 'POLITICA DE EXECUCAO: op=list devolve o contrato das 68 tools (risk, capabilities, requires, modes, dry_run padrao, rate limit, rollback, lock); op=explain SIMULA decide() para {tool,args,mode} SEM executar (nao pega lock nem consome rate); op=quarantine_list lista quarentenas 1-strike (visao COMPACTA: ativos sempre presentes e inativos capados; evidencia completa no arquivo); op=quarantine_release {attempt_id, justification} libera (exige bench+justificativa >=10 chars).',
    { op: { type: 'string', enum: ['list', 'explain', 'quarantine_list', 'quarantine_release'], default: 'list' },
      tool: { type: 'string' }, args: { type: 'object' }, mode: { type: 'string', enum: ['lab', 'bench', 'production'] },
      attempt_id: { type: 'string' }, justification: { type: 'string' } }),
  T('hv_locks', 'LOCKS POR RECURSO: op=list devolve locks ativos (owner, pid, TTL, remaining_ms, state). op=release so libera lock do PROPRIO request_id (outro owner -> LOCK_OWNER_MISMATCH); admin=true exige justificativa. op=renew renova o proprio lock (heartbeat de operacao longa).',
    { op: { type: 'string', enum: ['list', 'release', 'renew'], default: 'list' },
      resource: { type: 'string' }, owner: { type: 'string' }, ttl_ms: { type: 'integer' },
      admin: { type: 'boolean', default: false }, justification: { type: 'string' } }),
  // ---- v1.62 E3: experimento, bench gate, superficie
  T('hv_experiment', 'EXPERIMENTO como entidade: op=create {name,hypothesis,target_id,mode,risk,primitive,max_attempts} -> exp_...; op=plan {experiment_id} (politica decide e grava o plano APROVADO); op=run {experiment_id,tool,args} (attempt_id criado ANTES, lock com dono=attempt, bench gate OBRIGATORIO para risk inject|driver, side effect, gates e veredito); op=status/list/abort/reap. Experimento sem target_id, sem plano allow ou com plano expirado NAO executa.',
    { op: { type: 'string', enum: ['create', 'plan', 'run', 'status', 'list', 'abort', 'reap'], default: 'status' },
      experiment_id: { type: 'string' }, name: { type: 'string' }, hypothesis: { type: 'string' },
      risk: { type: 'string', enum: ['inject', 'driver', 'mutate'] }, primitive: { type: 'string' },
      route_id: { type: 'string' }, max_attempts: { type: 'integer' }, tool: { type: 'string' }, args: { type: 'object' },
      gate: { type: 'string', enum: ['auto', 'on', 'off'], default: 'auto' }, reason: { type: 'string' } }),
  T('hv_bench_gate', 'BENCH GATE pre|post de experimento: captura target_id, prova, cliente, uptime, boot id, sha256 do binario, minidumps, bugchecks, drivers, listener, locks, suites em voo, hashes de artefatos e disco; no pos compara por DELTA. Novo minidump/bugcheck -> fail; cliente morto/boot trocado/binario trocado -> blocked. Obrigatorio para risk inject|driver.',
    { op: { type: 'string', enum: ['pre', 'post', 'capture', 'list'], default: 'capture' },
      experiment_id: { type: 'string' }, attempt_id: { type: 'string' }, pre_gate_id: { type: 'string' } }),
  T('hv_surface', 'SUPERFICIE DO ALVO (read-only): mitigacoes efetivas (CFG/ACG/CIG/DEP/ASLR, basis measured|unavailable), regioes via VirtualQueryEx (base/size/state/protect/type), regioes writable+executable, modulos (fonte canonica EnumProcessModulesEx com total/retornado/truncamento e hash quando viavel; signed unverified|verified|invalid|unavailable), assinatura do exe e heap_proxy explicito (private+commit+rw, method=virtual_query_proxy — NAO HeapWalk). Nao escreve no alvo.',
    { max_regions: { type: 'integer', default: 400 }, filter: { type: 'string', enum: ['all', 'commit', 'rwx', 'writable', 'exec'], default: 'all' } }),
  // ---- v1.63 E4: bancada (alvo descartavel; NENHUMA escrita no cliente Roblox)
  T('hv_bench_target', 'CICLO DE VIDA DO ALVO DE BANCADA (descartavel; NUNCA o cliente Roblox; binario proprio com marcador hv-bench-target): op=create {ttl_seconds} prepara um run dir com copia fresca do exe; op=start sobe detached e espera o state.json (health check com deadline de 10 s); op=inspect mede pid/base/build/hash de modulos; op=stop mata com taskkill /f e verifica a morte; op=cleanup remove os temporarios (exige processo morto); op=list lista ativos/encerrados. O target_id segue o MESMO formato do alvo real.',
    { op: { type: 'string', enum: ['create', 'start', 'inspect', 'stop', 'cleanup', 'list'] },
      bench_id: { type: 'string', description: 'id retornado por op=create (descartavel)' },
      ttl_seconds: { type: 'integer', description: 'vida maxima do alvo (default 300; max 3600)' },
      token: { type: 'string', description: 'token do run (default: gerado)' } }, ['op']),
  T('hv_bench_scenario', 'CENARIOS DA BANCADA: op=list devolve os 8 cenarios deterministicos (memory_write_roundtrip|misaligned|out_of_range|proof_mismatch, inject_payload_roundtrip, inject_bad_payload, crash_simulation, surface_snapshot) com objetivo/pre-condicoes/passos/mutacao esperada/rollback/criterios/risco/artefatos; op=describe {scenario} detalha um. Metadado: NAO toca alvo.',
    { op: { type: 'string', enum: ['list', 'describe'], default: 'list' }, scenario: { type: 'string' } }, []),
  T('hv_bench_run', 'EXECUTA um cenario de bancada como EXPERIMENTO completo: alvo de bancada (cria/seleciona) -> target_id -> experimento -> attempt -> gate pre -> execucao -> side effects -> gate pos -> undo -> verificacao de restauracao -> encerra/limpa -> relatorio. Nenhum cenario mutante roda sem experimento/attempt/gate/lock/politica. Crash simulado gera crash_suspected + quarentena (nunca sucesso). NENHUMA escrita no cliente Roblox.',
    { scenario: { type: 'string', description: 'cenario da bancada (ver hv_bench_scenario op=list)' },
      bench_id: { type: 'string', description: 'reusar um alvo de bancada ativo (default: cria um novo)' },
      ttl_seconds: { type: 'integer', description: 'vida do alvo criado por esta chamada' } }, ['scenario']),
  T('hv_bench_report', 'RELATORIO baseado em EVIDENCIA da corrida de bancada: {experiment_id|attempt_id|run_id|since_min} devolve esperado/observado/delta/side effects/undo/crash/veredito + paridade declarada; op=list lista corridas recentes. passed SO com pre-run, execucao, pos-run e undo verificado (quando reversivel); crash_suspected nunca vira sucesso.',
    { op: { type: 'string', enum: ['report', 'list'], default: 'report' },
      experiment_id: { type: 'string' }, attempt_id: { type: 'string' }, run_id: { type: 'string' },
      since_min: { type: 'integer' }, limit: { type: 'integer' } }, []),
];

// v1.60 E1: TODA tool aceita target_id opcional (e todo retorno traz target_id/target_present).
// v1.61 E2: TODA tool aceita mode (lab|bench|production) e as mutantes aceitam dry_run/irreversible_ack.
// Injetado no schema para nao quebrar a validacao ARG_NAO_DECLARADO. Excecao: tool que JA' tem `mode`
// com outro significado (hv_selftest: schema|live) mantem o seu — o modo operacional vem do ambiente.
const MODE_ARG_TOOLS = new Set();
// E3 #8: tools com `mode` PROPRIO (server|client, schema|live) usam `run_mode`; `mode` antigo segue aceito
// com warning de deprecacao. O modo de POLITICA nunca vem desses argumentos.
const RUN_MODE_TOOLS = new Set(['hv_place_run', 'hv_selftest']);
function runModeOf(name, a) {
  const arg = a || {};
  if (!RUN_MODE_TOOLS.has(name)) return { value: arg.mode, deprecated: false, source: 'mode' };
  if (arg.run_mode !== undefined && arg.run_mode !== null && arg.run_mode !== '') return { value: arg.run_mode, deprecated: false, source: 'run_mode' };
  if (arg.mode !== undefined && arg.mode !== null && arg.mode !== '') return { value: arg.mode, deprecated: true, source: 'mode(deprecado)' };
  return { value: undefined, deprecated: false, source: 'default' };
}
for (const t of TOOLS) {
  t.inputSchema.properties.target_id = { type: 'string',
    description: 'opcional: exige que a tool rode NESTE alvo (tgt_...); divergencia -> ERROR_TARGET_MISMATCH' };
  t.inputSchema.properties.decision_token = { type: 'string',
    description: 'opcional: token do hv_policy op=explain (TTL 30 s) que vincula o plano explicado a ESTA execucao; contexto diferente -> POLICY_DECISION_STALE' };
  const own = t.inputSchema.properties.mode;
  if (own && Array.isArray(own.enum) && !own.enum.includes('lab')) continue;   // mode proprio (run_mode)
  t.inputSchema.properties.mode = { type: 'string', enum: ['lab', 'bench', 'production'],
    description: 'opcional: modo de operacao DESTA chamada (sobrepoe sessao/env/config). Sem modo explicito, o servidor usa sessao > HV2_MODE > policy.config.json (default lab = dry-run em mutacao)' };
  MODE_ARG_TOOLS.add(t.name);
}
// E4: bench_id aceito por TODAS as tools (levantado em callToolImpl): roteia a chamada para o alvo de
// bancada selecionado. A decisao de mutacao segue a POLITICA POR RISCO (capability/prova/lock/backup/
// undo/gate) por chamada — sem bloqueio por target_kind (v1.63 repair).
for (const t of TOOLS) {
  if (t.inputSchema.properties.bench_id) continue;
  t.inputSchema.properties.bench_id = { type: 'string',
    description: 'opcional (E4): rodar contra o alvo de BANCADA bench_<hex> (kind=bench). Roteia a chamada para a bancada; mutacao real passa pela politica por risco (prova/lock/backup/undo) em qualquer kind' };
}
// tools com run_mode proprio: `mode` antigo entra no schema SEM default (compat) e o handler avisa
for (const n of RUN_MODE_TOOLS) {
  const t = TOOLS.find((x) => x.name === n);
  if (t && t.inputSchema.properties.mode) delete t.inputSchema.properties.mode.default;
}
for (const [name, extra] of Object.entries({
  hv_mem_write: ['dry_run'], hv_place_run: ['dry_run'], hv_ui_delta: ['dry_run'], hv_restore: ['dry_run'],
  hv_fs: ['dry_run'], hv_library: ['dry_run'],
  hv_inject: ['dry_run', 'irreversible_ack'], hv_write: ['dry_run', 'irreversible_ack'], hv_poke: ['dry_run', 'irreversible_ack'],
  hv_exec: ['dry_run', 'irreversible_ack'], hv_run: ['dry_run', 'irreversible_ack'], hv_exec_file: ['dry_run', 'irreversible_ack'],
  hv_exec_url: ['dry_run', 'irreversible_ack'], hv_test_run: ['dry_run', 'irreversible_ack'],
})) {
  const t = TOOLS.find((x) => x.name === name);
  if (!t) continue;
  if (extra.includes('dry_run')) t.inputSchema.properties.dry_run = { type: 'boolean',
    description: 'default true em lab (plano sem tocar o alvo). Execucao real exige dry_run=false + confirm (quando aplicavel) + mode=bench' };
  if (extra.includes('irreversible_ack')) t.inputSchema.properties.irreversible_ack = { type: 'boolean', default: false,
    description: 'acao IRREVERSIVEL: sem true a politica devolve require_approval (POLICY_APPROVAL_REQUIRED)' };
  if (name === 'hv_mem_write' && !t.inputSchema.properties.confirm) t.inputSchema.properties.confirm = { type: 'boolean', default: false };
  if (name === 'hv_mem_write' && !t.inputSchema.properties.require_alignment) t.inputSchema.properties.require_alignment = { type: 'boolean', default: false,
    description: 'E4: exige va 8-alinhado; desalinhado -> ERROR_ALINHAMENTO antes de tocar o alvo (o aviso padrao continua existindo sem esta flag)' };
}

// ---------------------------------------------------------------- execucao
function httpGet(url, depth = 0) {
  return new Promise((resolve, reject) => {
    if (depth > 3) return reject(new Error('redirects demais'));
    const lib = url.startsWith('https:') ? require('node:https') : require('node:http');
    const req = lib.get(url, { timeout: 15000, headers: { 'user-agent': 'hv2/2.4' } }, (res) => {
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
    const h = POL.hostAllowed(a.url);
    if (!h.ok) return { ok: false, exit: 3, verdict: 'sem_premissa', error: h.code, host: h.host, allowlist: h.allowlist || null };
    const base = (a.name || a.url.split('/').pop() || 'script').split('?')[0];
    const fname = /\.(lua|luau)$/i.test(base) ? base : base + '.lua';
    try {
      const body = await httpGet(a.url);
      const MAX = 2 * 1024 * 1024;
      if (body.length > MAX) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_FETCH_TAMANHO', bytes: body.length, max_bytes: MAX };
      const text = body.toString('utf8');
      if (/[\x00-\x08\x0e-\x1f]/.test(text.slice(0, 4096))) {
        return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_FETCH_CONTEUDO_BINARIO', bytes: body.length };
      }
      const out = path.join(LIB, fname);
      fs.writeFileSync(out, text);
      return { ok: true, file: out, bytes: body.length, host: h.host, sha256: MUT.sha256Text(text) };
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

// v1.55 D2: consumidor de artefato declara a idade maxima aceita (default 2 s quando ha prova)
function artifactStale(a) {
  if (!a || !a.file) return null;
  if (!require('node:fs').existsSync(String(a.file))) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_ARTEFATO_AUSENTE', arquivo: a.file, target_touched: false,
      destrava: 'gerar o snapshot com hv_grab/hv_snap antes de comparar/restaurar' };
  }
  const pf = String(a.file) + '.proof.json';
  let pr = null;
  try { pr = JSON.parse(require('node:fs').readFileSync(pf, 'utf8')); } catch (e) { pr = null; }
  if (!pr) {
    if (Number.isFinite(a.max_age_ms)) {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ERROR_PROVA_SEM_TS', arquivo: a.file,
        motivo: 'snapshot sem prova (<arquivo>.proof.json): anterior a v1.55', destrava: 'refazer o snapshot com hv_grab/hv_snap' };
    }
    return null;
  }
  const bad = L.staleCheck(pr, Number.isFinite(a.max_age_ms) ? a.max_age_ms : undefined);
  if (bad) return Object.assign({ arquivo: a.file, prova: pr, target_touched: false }, bad);
  return null;
}

// ------------------------------------------------ primitivas (delegam ao hv2ctl, sem reparse)
// v1.65 (#1): o hv2ctl devolve o dm ancorado (~21 ms). Aqui fica o cache de PROCESSO (1 s) para varias
// chamadas na mesma conexao; a ancora de arquivo continua sendo a fonte e e' revalidada por ela.
// v1.66 (R2): resposta COMPACTA por default. O que era redundante saiu do caminho quente:
// - `dm_cache` era uma COPIA de `cache`; - `age_kind` e' constante (documentada no schema);
// - `cache.source/stale_reason/captured_at/anchor` sao diagnostico -> `verbose:true`;
// - `sess.exe` completo (100 chars) -> basename (o exe_sha256 na prova continua sendo a identidade).
// O que NAO sai: cache.hit/age_ms, cache_age_ms, session_age_s, place/game/workspace/job/server, sess.
function compactDm(r, verbose) {
  if (!r || typeof r !== 'object') return r;
  // valores de idade sao copiados ANTES de enxugar; os dois nomes sobrevivem no topo (R8).
  const cacheAge = r.cache && r.cache.age_ms !== undefined ? r.cache.age_ms : null;
  const sessAge = r.sess ? r.sess.age_s : undefined;
  if (!verbose) {
    delete r.dm_cache;
    delete r.age_kind;
    delete r.dm_source;                 // redundante com cache.hit
    if (r.sess) {
      if (r.sess.exe) r.sess.exe = path.basename(String(r.sess.exe));
      delete r.sess.ts;
      delete r.sess.age_kind;           // o envelope readiciona; aqui e' constante
      delete r.sess.dm;                 // duplica o datamodel do topo
      delete r.sess.age_s;              // fica em session_age_s
    }
    if (r.cache) {
      delete r.cache.revalidated;       // evidencia de R3 -> verbose
      delete r.cache.mem_hit;
      delete r.cache.mem_age_ms;
      delete r.cache.age_ms;            // fica em cache_age_ms
    }
  } else {
    r.dm_cache = r.cache || null;
    r.age_kind = { session_age_s: 'process_uptime_s', cache_age_ms: 'anchor_measurement_ms' };
  }
  r.cache_age_ms = cacheAge;
  r.session_age_s = sessAge === undefined ? null : sessAge;
  return r;
}

let DM_MEM = null;
function dmNow(a) {
  const opt = a || {};
  const verbose = opt.verbose === true;
  const validateOnly = opt.validate_only === true;
  const t0 = Date.now();
  // hook de TESTE (off por default): exercita os codigos distintos sem depender de cliente morto
  const force = process.env.HV2_DM_FORCE;
  if (force) {
    const code = force === 'cache_error' ? 'ERROR_DM_CACHE' : 'ERROR_CHAIN_DEAD';
    return { ok: false, exit: 3, verdict: 'sem_premissa', cmd: 'dm', datamodel: '0x0', error: code,
      why: 'falha forcada por HV2_DM_FORCE=' + force + ' (hook de teste; nada foi lido do alvo)',
      test_hook: true, target_touched: false,
      cache: { hit: false, source: 'forced', stale_reason: force === 'cache_error' ? 'build_changed' : 'anchor_missing' },
      destrava: code === 'ERROR_DM_CACHE' ? 'hv_dm refresh=true (reancora) ou hv_probe (varredura ancorada)'
        : 'hv_probe (varredura ancorada) uma vez; a ancora passa a ser reusada' };
  }
  if (!verbose && !validateOnly && !opt.refresh && DM_MEM && Date.now() - DM_MEM.at < 1000 && DM_MEM.pid && L.pidAlive(DM_MEM.pid)) {
    const b = Object.assign({}, DM_MEM.body);
    const memAge = Date.now() - DM_MEM.at;
    b.cache = Object.assign({}, b.cache || {}, { hit: true });
    b.cache_age_ms = (b.cache_age_ms !== null && b.cache_age_ms !== undefined ? b.cache_age_ms : 0) + memAge;
    b.session_age_s = b.session_age_s === undefined ? null : b.session_age_s;
    b.ms = Date.now() - t0;
    return b;
  }
  const args = ['dm'];
  if (Number.isFinite(opt.max_age_ms)) args.push('--max-age-ms', String(opt.max_age_ms));
  if (verbose) args.push('--verbose');
  if (validateOnly) args.push('--validate-only');
  const r = ctl(args);
  compactDm(r, verbose);
  if (r && r.ok !== false && r.datamodel && r.datamodel !== '0x0') {
    if (!verbose) DM_MEM = { at: Date.now(), pid: r.sess && r.sess.pid, body: r };
  } else if (r && !r.error) {
    // binario antigo (sem os codigos): separa pelo stale_reason devolvido pela ancora
    const why = (r.cache && r.cache.stale_reason) || 'anchor_missing';
    r.error = (why === 'anchor_missing' || why === 'corrupt') ? 'ERROR_CHAIN_DEAD' : 'ERROR_DM_CACHE';
    r.destrava = r.error === 'ERROR_DM_CACHE' ? 'hv_dm refresh=true ...' : 'hv_probe ...';
  }
  r.ms = Date.now() - t0;
  return r;
}
const PRIM = {
  hv_smap: (a) => ctl(['smap']),
  hv_dm: (a) => dmNow(a),
  hv_protmap: (a) => {
    const args = ['protmap'];
    if (a.free) args.push('--free');
    if (Number.isFinite(a.min_mb)) args.push('--min-mb', String(a.min_mb));
    return ctl(args);
  },
  hv_needle: (a) => {
    const args = ['needle', String(a.pattern), '--type', a.type || 'qword', '--max', String(capOf(a, CAP_DEFAULT))];
    if (Number.isFinite(a.chunk)) args.push('--chunk', String(a.chunk));
    if (Number.isFinite(a.max_bytes)) args.push('--max-bytes', String(a.max_bytes));
    if (a.prot && a.prot !== 'any') args.push('--prot', a.prot);
    if (a.mem && a.mem !== 'any') args.push('--mem', a.mem);
    if (Number.isFinite(a.align)) args.push('--align', String(a.align));
    if (Number.isFinite(a.tick_ms)) args.push('--tick', String(a.tick_ms));
    if (a.oracle) {
      args.push('--oracle', String(a.oracle));
      if (a.oracle_hop) args.push('--oracle-hop', String(a.oracle_hop));
      if (a.oracle_type) args.push('--oracle-type', String(a.oracle_type));
      if (a.oracle_eq !== undefined && a.oracle_eq !== null && a.oracle_eq !== '') args.push('--oracle-eq', String(a.oracle_eq));
      if (Number.isFinite(a.oracle_max)) args.push('--oracle-max', String(a.oracle_max));
    }
    if (a.start) args.push('--start', String(a.start));
    if (a.end) args.push('--end', String(a.end));
    if (Number.isFinite(a.cursor)) args.push('--cursor', String(a.cursor));
    if (Number.isFinite(a.page)) args.push('--page', String(a.page));
    return ctl(args, 600000);
  },
  hv_chain: (a) => {
    const hops = Array.isArray(a.hops) ? a.hops : [];
    const args = ['chain', String(a.start), ...hops.map(String)];
    if (Number.isFinite(a.tick_ms)) args.push('--tick', String(a.tick_ms));
    return ctl(args);
  },
  hv_valid: (a) => {
    const args = ['valid', String(a.validator), String(a.va)];
    if (a.plant) args.push('--plant');
    for (const k of ['k', 'sizek', 'code', 'sizecode']) if (a[k] !== undefined) args.push('--' + k, String(a[k]));
    return ctl(args);
  },
  hv_ts: (a) => {
    // tstring sem CONTROLE POSITIVO nao pode dizer "nao e'": o atalho ja' pede --plant por padrao
    const args = ['ts', String(a.va)];
    if (a.plant === false) { /* sem controle: o veredito vira instrumento_invalido, de proposito */ }
    else args.push('--plant');
    return ctl(args);
  },
  hv_offsets: (a) => {
    if (a.op === 'refute') {
      if (!a.name) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'NOME_OBRIGATORIO' };
      return L.refuteOffset(a);
    }
    if (a.op === 'check') {
      // D2: registro de ledger tambem tem idade; consumir medicao velha e' ERROR_PROVA_STALE.
      // E1: o registro do ledger e' append-only (confiavel por construcao) e NAO carrega assinatura —
      // a checagem aqui e' de IDADE/PID do registro, nao de prova de artefato.
      if (!a.names) return { ok: false, verdict: 'instrumento_invalido', exit: 5, error: 'NAMES_OBRIGATORIO' };
      if (Number.isFinite(a.max_age_ms)) {
        for (const nm of String(a.names).split(',')) {
          const rec = L.stateOf(nm.trim(), (L.sess() || {}).build || 'desconhecida');
          if (!rec) continue;
          const age = L.nowMs() - Number(rec.ts);
          if (age > a.max_age_ms) {
            return { ok: false, exit: 3, verdict: 'prova_stale', error: 'ERROR_PROVA_STALE', offset: nm.trim(),
              registro: rec, age_ms: age, max_age_ms: a.max_age_ms, target_id: rec.target_id || null, target_touched: false,
              destrava: 'remedir o offset nesta build (op=record) antes de consumir' };
          }
          if (rec.pid && !L.pidAlive(rec.pid)) {
            return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_PID_MORTO', offset: nm.trim(),
              pid: rec.pid, age_ms: age, target_touched: false };
          }
        }
      }
      return ctl(['offsets', 'check', String(a.names)]);
    }
    if (a.op === 'record') {
      if (!a.name || !a.va) return { ok: false, verdict: 'instrumento_invalido', exit: 5, error: 'RECORD_NAME_VA_OBRIGATORIOS' };
      const r = ctl(['offsets', 'record', `${a.name}=${a.va}`]);
      const rec = L.recordOffset({ name: a.name, va: a.va });
      return Object.assign({}, r, { ledger: rec, prova: L.proofOf(sessFast(), rec.ts) });
    }
    return ctl(['offsets', 'list']);
  },
  hv_threads: (a) => {
    const args = ['threads', '--max', String(capOf(a, 400)), '--stack-words', String(Number.isFinite(a.stack_words) ? a.stack_words : 256)];
    if (Number.isFinite(a.tick_ms)) args.push('--tick', String(a.tick_ms));
    return ctl(args, 180000);
  },
  hv_tick: (a) => ctl(['tick', '--ms', String(Number.isFinite(a.ms) ? a.ms : 2000)].concat(a.dry ? ['--dry'] : [])),
  hv_read_impl: (a) => {
    const args = ['read', a.va, String(a.n ?? 32)];
    if (a.as_text) args.push('--text');
    if (a.rwm) args.push('--rwm');
    return ctl(args);
  },
  hv_snap: (a) => {
    const args = ['snap'];
    if (a.file) args.push('--file', String(a.file));
    if (a.parts) args.push('--parts');
    if (Number.isFinite(a.max)) args.push('--max', String(a.max));
    const r = ctl(args);
    // v1.55 D2: a prova do artefato mora ao lado do snapshot (o hv2ctl nao escreve ts dentro do mapa)
    if (a.file) {
      const pr = L.proofOf(sessFast(), L.nowMs());
      try { require('node:fs').writeFileSync(String(a.file) + '.proof.json', JSON.stringify(pr, null, 1)); } catch (e) { /* sem prova: consumidor acusa */ }
      if (r && typeof r === 'object') r.proof = pr;
    }
    return r;
  },
  hv_diff: (a) => {
    const st = artifactStale(a);
    if (st) return st;
    return ctl(a.file ? ['diff', '--file', String(a.file)] : ['diff']);
  },
  hv_restore: (a) => {
    const st = artifactStale(a);
    if (st) return st;
    return ctl(['restore', '--file', String(a.file)].concat(a.dry ? ['--dry'] : []));
  },
  hv_canon: (a) => {
    const args = ['canon'];
    if ((a.action || 'status') === 'status') args.push('--status');
    if (a.repo) args.push('--repo', String(a.repo));
    if (a.script) args.push('--script', String(a.script));
    const r = ctl(args, 30000);
    // E3 #6: canon start entra no registro de execucao ativa com o PID real da suite (pid vivo = run ativo)
    if (r && r.pid && r.running === true && (a.action || 'status') === 'start') {
      AR.start({ run_id: 'run_canon_' + r.pid, pid: r.pid, resource: 'build',
        command: 'canon ' + String(a.script || 'scripts/run_tests.sh'), lock_ref: 'build' });
    }
    if (r && r.pid && r.running === false && r.finished === true) {
      AR.finish('run_canon_' + r.pid, { exit_code: Number.isFinite(r.suite_exit) ? r.suite_exit : null, status: 'finished' });
    }
    return r;
  },
};

// ------------------------------------------------ probes promovidos
const PROBES = {
  aob_info: { kind: 'py', script: 'roblox/tool/probes/aob_live.py', args: (a, pid) => [pid, 'info'] },
  aob_dm: { kind: 'py', script: 'roblox/tool/probes/aob_live.py', args: (a, pid) => [pid, 'dm'] },
  aob_scan: { kind: 'py', script: 'roblox/tool/probes/aob_live.py', args: (a, pid) => [pid, 'scan', ...(a || [])] },
  aob_strings: { kind: 'py', script: 'roblox/tool/probes/aob_live.py', args: (a, pid) => [pid, 'strings', ...(a || [])] },
  d2_l80: { kind: 'py', script: 'roblox/tool/probes/d2_l80.py', args: (a, pid) => [pid, ...(a || [])] },
  d4_ext_verify: { kind: 'py', script: 'roblox/tool/probes/d4_ext_verify.py', args: (a, pid) => [pid, ...(a || [])] },
  client_ready: { kind: 'sh', script: 'roblox/tool/probes/client_ready.sh', args: (a) => (a || []) },
};

function probePid() {
  const s = ctl(['status']);
  return s && (s.roblox_pid || s.pid) ? String(s.roblox_pid || s.pid) : null;
}

function runProbe(a) {
  const spec = PROBES[a.name];
  if (!spec) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'probe nao promovido: ' + a.name };
  let pid = null;
  if (spec.kind === 'py') {
    pid = probePid();
    if (!pid) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'cliente nao esta rodando (pid=0)' };
  }
  const args = spec.kind === 'py' ? spec.args(a.args, pid) : spec.args(a.args);
  const file = spec.kind === 'py' ? HVPY : BASH;
  const argv = spec.kind === 'py' ? [path.join(REPO, spec.script), ...args] : [spec.script, ...args];
  const t0 = Date.now();
  const r = exec5(file, argv, Number.isFinite(a.timeout_ms) ? a.timeout_ms : 180000, { cwd: REPO });
  fs.mkdirSync(OUTDIR, { recursive: true });
  const log = path.join(OUTDIR, `probe-${a.name}-${Date.now()}.log`);
  fs.writeFileSync(log, String(r.raw || ''));
  const lines = String(r.raw || '').trim().split(/\r?\n/);
  return {
    ok: r.exit === 0 || (r.json && r.json.ok !== false),
    probe: a.name, pid, exit: r.exit, ms: Date.now() - t0, log,
    last: lines[lines.length - 1] || '',
    json: r.json || null,
    stdout_tail: lines.slice(-12),
  };
}

// ------------------------------------------------ lote
// v1.65 (#2): o lote aceita hv_mem_write com DRY-RUN POR ITEM (default) e cap de 64. Execucao real so'
// com allow_confirm=true + confirm=true no item (e continua passando por politica/prova/lock/backup/undo).
// A validacao de ferramenta, schema e confirmacao e' PREVIA: item invalido nao chega a rodar.
const BATCH_CAP = 64;
const BATCH_ALLOW = new Set([...Object.keys(PRIM), 'hv_read', 'hv_players', 'hv_radar', 'hv_scripts', 'hv_instance',
  'hv_modules', 'hv_status', 'hv_log', 'hv_pstate', 'hv_mem_read', 'hv_mem_write', 'hv_report', 'hv_probe']);
const BATCH_FORBID = new Set(['hv_exec', 'hv_exec_file', 'hv_exec_url', 'hv_write', 'hv_poke', 'hv_inject', 'hv_canon', 'hv_batch', 'hv_test_run']);
const BATCH_MUT = new Set(['hv_mem_write']);
// v1.68 (#0.3): a allowlist do lote fica VISIVEL no schema (antes so' se descobria pelo erro).
{ const tb = TOOLS.find((t) => t.name === 'hv_batch');
  if (tb) tb.description += ' Allowlist: ' + [...BATCH_ALLOW].sort().join(', ')
    + ' (+ primitivas PRIM). Proibidas: ' + [...BATCH_FORBID].sort().join(', ') + '.'; }

// v1.66 (R5): decisao de politica SIMULADA por item, ANTES de qualquer execucao do lote.
// `simulate:true` nao adquire lock nem consome rate (policy.js), entao esta fase e' read-only.
async function policyPreflight(name, args) {
  const target = currentTargetCached();
  const proof = target ? L.proofOf(sessFast(), Date.now(), { target }) : null;
  const dec = await POL.decide({ tool: name, args, mode: MODE_ARG_TOOLS.has(name) ? args.mode : undefined,
    target, proof, request_id: (TEL.context() || {}).request_id || null, ctl,
    tasklist_rows: tasklistRowsFor(name, args), simulate: true });
  return { decision: dec && dec.decision, denial_code: dec && dec.denial_code, reason: dec && dec.reason,
    risk: dec && dec.risk, mode: dec && dec.mode };
}

async function batch(a) {
  const req = Array.isArray(a.calls) ? a.calls : [];
  if (!req.length) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'CALLS_VAZIO' };
  const list = req.slice(0, BATCH_CAP);
  const dropped = Math.max(0, req.length - list.length);
  const budget = Number.isFinite(a.budget_ms) ? a.budget_ms : 60000;
  // v1.66 (R5): default EXPLICITO. Mesmo com allow_confirm=true, sem dry_run_all=false o item e' plano.
  const dryAll = a.dry_run_all !== false;
  const t0 = Date.now();
  // ---- PREFLIGHT 1: ferramenta + schema + regra de confirmacao (sync)
  const pre = [];
  for (const it of list) {
    const tool = String((it && it.tool) || '');
    const args = Object.assign({}, (it && it.args) || {});
    let p;
    if (BATCH_FORBID.has(tool) || (!BATCH_ALLOW.has(tool) && !PROBES[tool.replace(/^hv_probes:/, '')])) {
      p = { ok: false, tool, exit: 5, code: 'BATCH_TOOL_NAO_PERMITIDA', error: 'tool nao permitida em lote: ' + tool,
        permitidas: [...BATCH_ALLOW].sort(), proibidas: [...BATCH_FORBID].sort() };
    } else {
      const bad = validateArgs(tool, args);
      if (bad) p = { ok: false, tool, exit: bad.exit || 5, code: 'BATCH_ARGS_INVALIDOS', error: bad.error };
      else if (BATCH_MUT.has(tool)) {
        if (dryAll) { args.dry_run = true; p = { ok: true, tool, args, dry_run: true }; }
        else if (a.allow_confirm !== true) {
          args.dry_run = true;   // sem allow_confirm, o default continua plano
          p = args.confirm === true
            ? { ok: false, tool, exit: 3, code: 'BATCH_CONFIRM_BLOCKED',
                error: 'mutacao real no lote exige allow_confirm=true (o default e dry-run por item)' }
            : { ok: true, tool, args, dry_run: true };
        } else p = { ok: true, tool, args, dry_run: args.dry_run === true };
      } else p = { ok: true, tool, args, dry_run: null };
    }
    pre.push(p);
  }
  // ---- PREFLIGHT 2: politica POR ITEM antes de executar qualquer item (R5)
  let polAllowed = 0, polDenied = 0;
  for (const p of pre) {
    if (!p.ok) continue;
    try {
      const d = await policyPreflight(p.tool, p.args);
      p.policy_decision = d.decision;
      p.policy_mode = d.mode;
      if (d.decision === 'deny') {
        polDenied++;
        p.ok = false; p.preflight = true; p.exit = 3;
        p.code = d.denial_code || 'POLICY_DENIED';
        p.error = 'politica por item negou ANTES do lote: ' + (d.denial_code || d.decision);
        p.policy_reason = d.reason || null;
      } else polAllowed++;
    } catch (e) {
      p.ok = false; p.preflight = true; p.exit = 5; p.code = 'BATCH_POLICY_ERRO';
      p.error = 'politica por item falhou no preflight: ' + String((e && e.message) || e);
    }
  }
  const preFailed = pre.filter((p) => !p.ok);
  const results = [];
  let stopped = null;
  for (let i = 0; i < list.length; i++) {
    const p = pre[i];
    if (!p.ok) {
      results.push({ tool: p.tool, ok: false, exit: p.exit, verdict: 'sem_premissa', error: p.error,
        preflight: true, code: p.code, policy_reason: p.policy_reason || null,
        permitidas: p.permitidas || undefined, proibidas: p.proibidas || undefined });   // v1.68 (#0.3)
      continue;
    }
    if (Date.now() - t0 > budget) { stopped = 'budget_ms'; break; }
    const t1 = Date.now();
    let r;
    try { r = await callTool(p.tool, p.args); } catch (e) { r = { ok: false, exit: 1, verdict: 'sem_premissa', error: String(e && e.message) }; }
    const brief = {
      tool: p.tool, ok: r && r.ok !== false, exit: (r && r.exit) || 0,
      verdict: (r && r.verdict) || (((r && r.exit) || 0) === 0 ? 'ok' : 'sem_premissa'), ms: Date.now() - t1,
      dry_run: r && r.dry_run !== undefined ? r.dry_run : p.dry_run,
      applied: !!(r && r.applied === true), target_touched: !!(r && r.target_touched === true),
      policy_decision: p.policy_decision || null,
    };
    for (const kk of ['hits', 'coverage', 'io', 'count', 'returned', 'regions', 'threads', 'live', 'dead', 'unknown',
      'new_rx_regions', 'new_rx_bytes', 'gone_pages', 'protect_changes', 'same_session', 'accepted', 'slots_total',
      'instrument_validated', 'dm_cheap', 'parts', 'verdicts', 'plan_valid', 'backup_created', 'undo_token', 'oracle']) {
      if (r && r[kk] !== undefined) brief[kk] = r[kk];
    }
    if (r && r.sess) brief.sess = { sid: r.sess.sid, base: r.sess.base, build: r.sess.build };
    if (r && r.error) brief.error = r.error;
    if (r && r.log) brief.log = r.log;
    results.push(brief);
  }
  const failed = results.filter((r) => r.ok === false || (r.exit && r.exit !== 0)).map((r) => r.tool);
  const bad = failed.length;
  return { ok: true, tool: 'hv_batch', verdict: bad ? 'sem_premissa' : 'ok', exit: bad ? 3 : 0,
    n: results.length, requested: req.length, cap: BATCH_CAP, dropped, dry_run_all: dryAll,
    ms: Date.now() - t0, stopped,
    preflight: { ok: pre.length - preFailed.length, failed: preFailed.map((p) => ({ tool: p.tool, code: p.code })),
      policy: { allowed: polAllowed, denied: polDenied },
      regra: 'tool+schema+confirmacao e POLITICA (simulada, por item) validados ANTES; hv_mem_write roda dry_run=true por item; execucao real exige dry_run_all=false + allow_confirm=true + confirm=true' },
    results, failed, resumo: `${results.length - bad}/${results.length} ok` };
}

// ------------------------------------------------ v1.55: validacao de schema + guarda de prova
const TIDX = new Map(TOOLS.map((t) => [t.name, t]));
function validateArgs(name, a) {
  const t = TIDX.get(name);
  if (!t) return { ok: false, exit: 2, verdict: 'instrumento_invalido', error: 'ARG_TOOL_DESCONHECIDA: ' + name };
  const props = t.inputSchema.properties || {};
  const req = t.inputSchema.required || [];
  for (const r of req) {
    if (a[r] === undefined || a[r] === null || a[r] === '') {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ARG_OBRIGATORIO: ' + r, tool: name, esperado: req };
    }
  }
  for (const k of Object.keys(a)) {
    if (!props[k]) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ARG_NAO_DECLARADO: ' + k, tool: name };
    const s = props[k];
    if (s.enum && !s.enum.includes(a[k])) {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ARG_ENUM: ' + k + '=' + a[k], aceitos: s.enum, tool: name };
    }
    const ty = s.type;
    const okType = !ty
      || (ty === 'string' && typeof a[k] === 'string')
      || (ty === 'integer' && Number.isInteger(a[k]))
      || (ty === 'number' && Number.isFinite(a[k]))
      || (ty === 'boolean' && typeof a[k] === 'boolean')
      || (ty === 'object' && typeof a[k] === 'object' && !Array.isArray(a[k]))
      || (ty === 'array' && Array.isArray(a[k]));
    if (!okType) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'ARG_TIPO: ' + k + ' esperado ' + ty, tool: name };
  }
  return null;
}

// prova de sessao: cache de 3 s (o hv2ctl responde smap em ~74 ms, mas 1 por chamada e' desperdicio).
// v1.60 E1: a MESMA medicao resolve o target_id (machine/boot/exe ficam em cache de processo).
// v1.66 (R1): a PRIMEIRA chamada de todo processo MCP novo pagava ~418 ms (smap + targetFor frios:
// exe_sha256 do binario do cliente + boot_id). A identidade da sessao e' a MESMA para todos os processos
// enquanto pid+sid+build+exe(path,size,mtime) nao mudam, entao ela e' cacheada em ARQUIVO. A validacao
// inclui a ancora do dm (pid/sid/build) — build_hash novo invalida na hora. Sem ancora, cai no smap.
const SESS_CACHE_FILE = process.env.HV2_SESSION_CACHE || path.join(HV_ROOT, 'hv2mcp-session-proof.json');
const SESS_CACHE_TTL_MS = Number(process.env.HV2_SESSION_CACHE_TTL_MS || 120000);
const DM_ANCHOR_FILE = process.env.HV2_DM_ANCHOR || path.join(HV_ROOT, 'hv2mcp-dm-anchor.txt');

function dmAnchorIdentity() {
  try {
    const t = fs.readFileSync(DM_ANCHOR_FILE, 'utf8');
    const g = (k) => { const m = new RegExp('^' + k + '=(.*)$', 'm').exec(t); return m ? m[1].trim() : null; };
    const pid = Number(g('pid')); const sid = g('sid'); const build = g('build');
    if (!pid || !sid || !build) return null;
    return { pid, sid, build };
  } catch (e) { return null; }
}

function sessCacheRead() {
  try {
    const c = JSON.parse(fs.readFileSync(SESS_CACHE_FILE, 'utf8'));
    if (!c || c.schema !== 1 || !c.sess || !c.target || !c.target.target_id) return null;
    if (!Number.isFinite(c.at) || Date.now() - c.at > SESS_CACHE_TTL_MS) return null;
    if (!c.sess.pid || !L.pidAlive(c.sess.pid)) return null;
    if (!c.sess.exe) return null;
    let st; try { st = fs.statSync(c.sess.exe); } catch (e) { return null; }
    if (st.size !== c.exe_size || Math.round(st.mtimeMs) !== c.exe_mtime) return null;
    const a = dmAnchorIdentity();
    if (!a) return null;   // sem ancora nao ha build_hash para validar: caminho frio (smap)
    if (a.pid !== c.sess.pid || a.sid !== c.sess.sid || a.build !== c.sess.build) return null;
    const comp = c.target.components || {};
    if (comp.pid !== c.sess.pid || comp.session_id !== c.sess.sid || comp.build !== c.sess.build) return null;
    return Object.assign({}, c.sess, { target: c.target });
  } catch (e) { return null; }
}

function sessCacheWrite(raw, v) {
  try {
    let st = null; try { st = fs.statSync(raw.exe); } catch (e) { st = null; }
    const c = { schema: 1, at: Date.now(), sess: raw, exe_size: st ? st.size : null,
      exe_mtime: st ? Math.round(st.mtimeMs) : null, target: v.target };
    const tmp = SESS_CACHE_FILE + '.tmp.' + process.pid;
    fs.writeFileSync(tmp, JSON.stringify(c));
    fs.renameSync(tmp, SESS_CACHE_FILE);
  } catch (e) { /* cache e' otimizacao: falha nao bloqueia a medicao */ }
}

let PROOF_CACHE = null;
function sessFast() {
  if (PROOF_CACHE && Date.now() - PROOF_CACHE.at < 3000) return PROOF_CACHE.v;
  const cached = sessCacheRead();
  if (cached) { PROOF_CACHE = { at: Date.now(), v: cached }; return cached; }
  const s = ctl(['smap']);
  const raw = s && s.sess ? { pid: s.sess.pid, base: s.sess.base, build: s.sess.build, exe: s.sess.exe, sid: s.sess.sid } : null;
  let v = null;
  if (raw) {
    try { v = Object.assign({}, raw, { target: TG.targetFor(raw) }); } catch (e) { v = raw; }
  }
  if (v && v.target && v.target.target_id) sessCacheWrite(raw, v);
  PROOF_CACHE = { at: Date.now(), v };
  return v;
}
function currentTargetCached() {
  const s = sessFast();
  return (s && s.target) || null;
}
// E4: durante uma chamada de bancada, o alvo EFETIVO e' o alvo de bancada selecionado (kind=bench);
// fora dela, o alvo e' a sessao de producao. O tipo NUNCA se confunde: a selecao e' por chamada.
const BENCH_TOOLS = new Set(['hv_bench_target', 'hv_bench_scenario', 'hv_bench_run', 'hv_bench_report']);
function currentTargetEffective() {
  const b = BT.selected();
  if (b && b.target_id) return b;
  return currentTargetCached();
}
// resolveBenchTarget(name, args): bench SO' quando EXPLICITO (bench_id) ou quando o pid E' o pid do
// alvo de bancada ativo (nunca por semelhanca com o cliente)
function resolveBenchTarget(name, a) {
  const arg = a || {};
  if (arg.bench_id) { const t = BT.targetFor({ bench_id: arg.bench_id }); if (t) return t; }
  if (arg.pid) { const at = BT.activeTarget(); if (at && Number(at.components.pid) === Number(arg.pid)) return at; }
  if (name === 'hv_bench_run') return BT.activeTarget() || null;
  return null;
}

// v1.55 D7: alias e compostos (1 chamada no lugar de 3)
async function whereNow() {
  const t0 = Date.now();
  const smap = ctl(['smap']);
  const dm = dmNow({});
  const sess = (smap && smap.sess) || {};
  const build = sess.build || 'desconhecida';
  const all = L.readAll();
  const vivos = all.filter((r) => r.kind === 'offset' && r.state === 'live' && r.build_hash === build).length;
  const refut = all.filter((r) => r.kind === 'offset' && r.state === 'REFUTED' && (r.build_hash === build || r.build_hash === '*')).length;
  const alive = !!(sess.pid && L.pidAlive(sess.pid));
  return {
    ok: alive, exit: alive ? 0 : 3, verdict: alive ? 'ok' : 'sem_premissa', tool: 'hv_where',
    estado: alive ? 'pronto_para_medir' : 'SEM_CLIENTE',
    target_id: (sess.target && sess.target.target_id) || null, target_present: !!(sess.target && sess.target.target_present),
    sess: { pid: sess.pid || null, base: sess.base || null, build: sess.build || null, sid: sess.sid || null, dm: sess.dm || null,
      age_s: sess.age_s, session_age_s: sess.age_s, age_kind: 'process_uptime_s' },
    dm: { datamodel: (dm && dm.datamodel) || null, place_id: (dm && dm.place_id) || null, chain_live: !!(smap && smap.dm_chain_live),
      why: (dm && dm.why) || null, error: (dm && dm.error) || null, cache: (dm && dm.cache) || null },
    dm_cache: (dm && dm.cache) || null, cache_age_ms: dm && dm.cache_age_ms !== undefined ? dm.cache_age_ms : null,
    age_kind: { session_age_s: 'process_uptime_s', cache_age_ms: 'anchor_measurement_ms' },
    offsets: { vivos, refutados_na_build: refut }, provas: 'offset REFUTED nunca volta como 0: devolve ERROR_OFFSET_REFUTADO com a prova',
    proof: L.proofOf(sess, t0),
    proximo_passo: alive ? (dm && dm.datamodel && dm.datamodel !== '0x0' ? 'hv_see/hv_needle com a sessao acima' : 'DataModel 0x0 (menu/loading): hv_probe uma vez ou entrar em jogo') : 'abrir o cliente',
  };
}

// ------------------------------------------------ v1.67: ciclo de vida do cliente Roblox
// O bloqueio operacional medido: abrir/fechar/reabrir o cliente exigia sequencia manual e o MCP nao
// sabia se o cliente estava fechado, no gamelib ou em jogo. Aqui o processo e' a fonte da verdade:
// o cliente sobe com o MESMO caminho instalado (`--fast` cai no gamelib) e `hv_dm` decide se ha DataModel.
// O join por clique no gamelib continua MANUAL (o deep link do Fishstrap sem ticket da 403); wait_ready
// detecta o join e devolve in_place.
const CLIENT_IMAGE = 'RobloxPlayerBeta.exe';
const CLIENT_PLACE_FILE = process.env.HV2_LIVE_PLACE || path.join(HV_ROOT, 'live_place.txt');
function clientExe() {
  const env = process.env.RBX_PLAYER;
  if (env && fs.existsSync(env)) return env;
  const local = process.env.LOCALAPPDATA || 'C:/Users/Administrator/AppData/Local';
  const root = path.join(local, 'Fishstrap', 'Versions');
  try {
    for (const d of fs.readdirSync(root)) {
      const p = path.join(root, d, 'RobloxPlayerBeta.exe');
      if (fs.existsSync(p)) return p;
    }
  } catch (e) { /* sem Fishstrap */ }
  return path.join(local, 'Fishstrap', 'Versions', 'WindowsPlayer', 'RobloxPlayerBeta.exe');
}
function clientPids() {
  try {
    const out = execFileSync('tasklist', ['/fi', 'imagename eq ' + CLIENT_IMAGE, '/fo', 'csv', '/nh'],
      { encoding: 'utf8', windowsHide: true, timeout: 15000 });
    return out.split(/\r?\n/).map((l) => /^"([^"]+)","([0-9]+)"/.exec(l.trim()))
      .filter(Boolean).map((m) => Number(m[2]));
  } catch (e) { return []; }
}
function newestLog(re) {
  const local = process.env.LOCALAPPDATA || 'C:/Users/Administrator/AppData/Local';
  const dir = path.join(local, 'Roblox', 'logs');
  let best = null;
  try {
    for (const f of fs.readdirSync(dir)) {
      if (!re.test(f)) continue;
      const p = path.join(dir, f); const st = fs.statSync(p);
      if (!best || st.mtimeMs > best.mtimeMs) best = { path: p, mtimeMs: st.mtimeMs, file: f };
    }
  } catch (e) { /* sem logs */ }
  return best;
}
function readTail(file, bytes) {
  try {
    const st = fs.statSync(file);
    const n = Math.min(st.size, bytes || 262144);
    const fd = fs.openSync(file, 'r'); const buf = Buffer.alloc(n);
    fs.readSync(fd, buf, 0, n, st.size - n); fs.closeSync(fd);
    return buf.toString('utf8');
  } catch (e) { return ''; }
}
function expectedPlace(a) {
  const x = String((a && a.place_id) || '').trim();
  if (x) return x;
  try { return fs.readFileSync(CLIENT_PLACE_FILE, 'utf8').trim() || null; } catch (e) { return null; }
}
function clientStatusSync() {
  const pids = clientPids();
  const pid = pids.length ? pids[0] : null;
  let dm = null;
  if (pid) { try { dm = ctl(['dm']); } catch (e) { dm = { ok: false, error: String((e && e.message) || e) }; } }
  const dmOk = !!(dm && dm.ok !== false && dm.datamodel && dm.datamodel !== '0x0');
  const state = !pid ? 'closed' : (dmOk ? 'in_place' : 'gamelib_or_loading');
  const log = newestLog(/_Player_.*_last\.log$/i);
  const crash = newestLog(/_CrashHandler_last\.log$/i);
  const tail = log ? readTail(log.path, 262144) : '';
  const auth403 = /Authentication Failed|Error Code:\s*403/i.test(tail);
  return {
    ok: true, op: 'status', pid, pids, alive: !!pid, state,
    place_id: dmOk ? dm.place_id : null, game_id: dmOk ? dm.game_id : null,
    datamodel: dmOk ? dm.datamodel : null,
    build: dm && dm.sess ? dm.sess.build : null, session_age_s: dm && dm.sess ? dm.sess.age_s : null,
    anchor: dm && dm.cache ? dm.cache : null,
    auth_403: auth403,
    last_player_log: log ? log.path : null, last_crash_log: crash ? crash.path : null,
    expected_place: expectedPlace(null), exe: clientExe(),
    manual_join_hint: 'no gamelib, clique no tile do lugar (Continue) ou use o app; o deep link do Fishstrap sem ticket da 403',
  };
}
async function clientTool(a) {
  const arg = a || {};
  const op = String(arg.op || 'status');
  const timeout = Number.isFinite(arg.timeout_ms) ? arg.timeout_ms : (op === 'wait_ready' ? 120000 : op === 'join' ? 15000 : 60000);
  if (op === 'status') return clientStatusSync();
  if (op === 'start') {
    const cur = clientStatusSync();
    if (cur.pid) return Object.assign(cur, { started: false, reason: 'cliente ja rodando' });
    const exe = clientExe();
    if (!fs.existsSync(exe)) return { ok: false, op: 'start', error: 'CLIENT_EXE_AUSENTE', exe };
    const t0 = Date.now();
    const ch = spawn(exe, ['--fast'], { detached: true, stdio: 'ignore', windowsHide: false });
    ch.unref();
    while (Date.now() - t0 < timeout) {
      if (clientPids().length) return Object.assign(clientStatusSync(), { started: true, ms: Date.now() - t0, exe });
      await sleep(500);
    }
    return { ok: false, op: 'start', error: 'CLIENT_START_TIMEOUT', exe, ms: Date.now() - t0 };
  }
  if (op === 'stop') {
    const before = clientPids();
    if (!before.length) return Object.assign(clientStatusSync(), { stopped: false, reason: 'cliente ja fechado', pids_before: [] });
    let forced = false;
    for (const pid of before) {
      try { execFileSync('taskkill', arg.force === true ? ['/F', '/PID', String(pid)] : ['/PID', String(pid)], { windowsHide: true, timeout: 15000 }); } catch (e) { /* ja saiu */ }
    }
    await sleep(1500);
    let left = clientPids();
    if (left.length) {
      forced = true;
      for (const pid of left) { try { execFileSync('taskkill', ['/F', '/PID', String(pid)], { windowsHide: true, timeout: 15000 }); } catch (e) { /* ja saiu */ } }
      await sleep(800); left = clientPids();
    }
    return Object.assign(clientStatusSync(), { op: 'stop', stopped: left.length === 0, pids_before: before, pids_after: left, forced });
  }
  if (op === 'restart') {
    const st = await clientTool({ op: 'stop', force: arg.force, timeout_ms: timeout });
    if (!st.stopped && !(Array.isArray(st.pids_before) && st.pids_before.length === 0)) return Object.assign(st, { ok: false, op: 'restart', error: 'CLIENT_STOP_FALHOU' });
    const started = await clientTool({ op: 'start', timeout_ms: timeout });
    return Object.assign(started, { op: 'restart', restarted: true, stop: { pids_before: st.pids_before, forced: st.forced } });
  }
  if (op === 'wait_ready') {
    const t0 = Date.now(); let st = clientStatusSync(); const want = expectedPlace(arg);
    while (Date.now() - t0 < timeout) {
      st = clientStatusSync();
      if (st.state === 'in_place') break;
      await sleep(1000);
    }
    const ready = st.state === 'in_place';
    const mismatch = !!(ready && want && String(st.place_id) !== String(want));
    return Object.assign(st, { op: 'wait_ready', ready, waited_ms: Date.now() - t0, expected_place: want,
      place_mismatch: mismatch, error: ready ? (mismatch ? 'PLACE_MISMATCH' : undefined) : 'WAIT_READY_TIMEOUT' });
  }
  if (op === 'join') {
    const want = expectedPlace(arg);
    if (!want) return { ok: false, op: 'join', error: 'PLACE_NAO_INFORMADO', destrava: 'place_id ou C:/hv/live_place.txt' };
    const url = 'roblox-player:1+launchmode:play+gameinfo:+launchtime:' + Date.now()
      + '+placelauncherurl:https%3A%2F%2Fassetgame.roblox.com%2Fgame%2FPlaceLauncher.ashx%3FplaceId%3D'
      + encodeURIComponent(want) + '%26isPlayTogetherGame%3Dfalse';
    try { spawn('cmd.exe', ['/c', 'start', '', '"' + url + '"'], { detached: true, stdio: 'ignore', windowsHide: true }).unref(); } catch (e) { /* reporta abaixo */ }
    const t0 = Date.now(); let st = clientStatusSync();
    while (Date.now() - t0 < timeout) {
      st = clientStatusSync();
      if (st.state === 'in_place') return Object.assign(st, { op: 'join', joined: true, waited_ms: Date.now() - t0, expected_place: want });
      await sleep(1000);
    }
    return Object.assign(st, { ok: false, op: 'join', joined: false, error: 'MANUAL_JOIN_REQUIRED',
      waited_ms: Date.now() - t0, expected_place: want, deep_link_attempt: url,
      destrava: 'no gamelib, clicar no tile do lugar (Continue) ou usar o app; o deep link sem ticket (gameinfo vazio) da 403' });
  }
  return { ok: false, op, error: 'OP_INVALIDA', aceitos: ['status', 'start', 'stop', 'restart', 'wait_ready', 'join'] };
}

const ALIAS = {
  hv_where: () => whereNow(),
  hv_client: (a) => clientTool(a),
  hv_see: (a) => PRIM.hv_read_impl(a),
  hv_look: (a) => PRIM.hv_protmap(a),
  hv_poke: (a) => ctl(['write', a.va, a.hex]),
  hv_run: (a) => callTool('hv_exec', { code: a.code, wait_ms: a.wait_ms }),
  hv_grab: (a) => PRIM.hv_snap(a),
  hv_ps: () => ctl(['players']),
};

const NEW = {
  hv_doctor: (a) => DOC.doctor(a),
  hv_route_ledger: (a) => {
    if (a.op === 'refute') return L.refuteRoute(a);
    if (a.op === 'attempt') return L.attemptRoute(String(a.family), (L.sess() || {}).build || 'desconhecida');
    const all = L.readAll().filter((r) => r.kind === 'route');
    const fam = {};
    for (const r of all) fam[r.family] = (fam[r.family] || 0) + 1;
    return { ok: true, exit: 0, verdict: 'ok', rotas: fam, n: all.length, sementes: 8, limite: L.N_ROTA, ledger: L.FILE };
  },
  hv_place_run: (a) => SST.placeRun(withRunModeArg('hv_place_run', a)),
  hv_place_clean: (a) => SST.placeClean(a),
  hv_listener: (a) => SST.listenerCall(a),
  hv_listener_restart: (a) => SST.listenerRestart(a),
  hv_ui_delta: (a) => SST.uiDelta(a),
  hv_verify: (a) => withRun('test', 'hv_verify notes_only=' + (a.notes_only === true), 'build', async () => SST.verify(a)),
  hv_release: (a) => SST.release(a),
  hv_selftest: (a) => ST.run(withRunModeArg('hv_selftest', a)),
  hv_target: () => targetNow(),
  hv_crash_analyze: (a) => CA.analyze(Object.assign({}, a, { target_id: (currentTargetCached() || {}).target_id || null })),
  hv_manifest: (a) => manifestOp(a),
  hv_telemetry: (a) => telemetryView(a),
  hv_policy: (a) => policyTool(a),
  hv_locks: (a) => locksTool(a),
  hv_experiment: (a) => experimentTool(a),
  hv_bench_gate: (a) => benchGateTool(a),
  hv_surface: (a) => surfaceTool(a),
  hv_bench_target: (a) => benchTargetTool(a),
  hv_bench_scenario: (a) => benchScenarioTool(a),
  hv_bench_run: (a) => benchRunTool(a),
  hv_bench_report: (a) => benchReportTool(a),
};

// ---------------------------------------------------------------- v1.63 E4: bancada
function benchSessOf(t) {
  return t && t.components ? { pid: t.components.pid, base: t.components.base, build: t.components.build,
    exe: t.exe_path || null, sid: t.components.session_id } : {};
}
async function benchTargetTool(a) {
  const arg = a || {};
  const op = arg.op || 'list';
  if (op === 'create') return BT.create({ ttl_seconds: arg.ttl_seconds, token: arg.token, bench_id: arg.bench_id });
  if (op === 'start') return BT.start({ bench_id: arg.bench_id });
  if (op === 'inspect') return BT.inspect({ bench_id: arg.bench_id, regions: arg.regions });
  if (op === 'stop') return BT.stop({ bench_id: arg.bench_id });
  if (op === 'cleanup') return BT.cleanup({ bench_id: arg.bench_id });
  if (op === 'list') return BT.list();
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'OP_DESCONHECIDA', op };
}
function benchScenarioTool(a) {
  const arg = a || {};
  const op = arg.op || 'list';
  if (op === 'list') return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_scenario', op, n: BSC.list().length, scenarios: BSC.list() };
  if (op === 'describe') {
    const d = BSC.describe(arg.scenario);
    if (!d) return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_bench_scenario', error: 'SCENARIO_DESCONHECIDO', scenario: arg.scenario || null, aceitos: Object.keys(BSC.DEFS) };
    return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_scenario', op, scenario: d };
  }
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', tool: 'hv_bench_scenario', error: 'OP_DESCONHECIDA', op };
}
async function benchRunTool(a) {
  const arg = a || {};
  const rid = (TEL.context() && TEL.context().request_id) || null;
  let lh = null;
  try { lh = await SST.listenerHealth(); } catch (e) { lh = null; }
  return BENCH.run({ scenario: arg.scenario, bench_id: arg.bench_id, ttl_seconds: arg.ttl_seconds,
    request_id: rid, listener: lh, rows: tasklistRowsCached(), client_ready: true,
    decide: async (o) => {
      const d = await POL.decide({ tool: o.tool, args: o.args || {}, mode: o.mode, request_id: o.request_id, target: o.target,
        proof: o.target ? L.proofOf(benchSessOf(o.target), Date.now(), { target: o.target }) : null,
        simulate: o.simulate === true,
        ctl, tasklist_rows: tasklistRowsCached() });
      POL.audit(d, { tool: 'hv_bench_run', action: o.simulate ? 'plan' : 'run', target_kind: o.target && o.target.kind || null, attempt_id: o.request_id });
      return d;
    } });
}
function benchReportTool(a) {
  const arg = a || {};
  if ((arg.op || 'report') === 'list') return BENCH.listRuns(arg.limit);
  return BENCH.report({ experiment_id: arg.experiment_id, attempt_id: arg.attempt_id, run_id: arg.run_id,
    since_min: arg.since_min, prod_target: currentTargetCached() });
}

// E3 #8: mapeia run_mode -> o argumento interno que o handler espera (mode server|client / schema|live)
function withRunModeArg(name, a) {
  const rm = runModeOf(name, a);
  if (rm.value === undefined) return a;
  return Object.assign({}, a, { mode: rm.value });
}

// ---------------------------------------------------------------- v1.61 E2: hv_policy / hv_locks
async function policyTool(a) {
  const arg = a || {};
  const op = arg.op || 'list';
  const rid = (TEL.context() && TEL.context().request_id) || null;
  if (op === 'list') {
    const cfg = POL._internals.CFG_CACHE() || null;
    const cfgNow = cfg || { exists: false };
    const sess = (() => { try { return JSON.parse(require('node:fs').readFileSync(POL.SESSION_FILE, 'utf8')); } catch (e) { return null; } })();
    const rm = POL.resolveMode({});
    return {
      ok: true, exit: 0, verdict: 'ok', tool: 'hv_policy', op,
      policy_version: POL.POLICY_VERSION, risk_levels: POL.RISK_LEVELS, modes: POL.MODES,
      mode_caps: POL.MODE_CAPS,
      resolved: { mode: rm.mode, source: rm.source, preview_only: true, mode_used_by_this_call: arg.mode || null },
      config: { file: POL.CONFIG_FILE, exists: !!cfgNow.exists, mode: cfgNow.mode || null, revoke: cfgNow.revoke || {} },
      session: { file: POL.SESSION_FILE, exists: !!sess, mode: sess ? sess.mode : null },
      env: { HV2_MODE: process.env.HV2_MODE || null },
      n_tools: POL.describeAll().length,
      net_allowlist: POL.netAllowlist(),
      fs_allowlist: FS_ALLOW,
      tools: POL.describeAll(),
      note: 'a decisao REAL de uma chamada esta em policy.decision/audit_ref da resposta dela; aqui e o contrato declarado',
    };
  }
  if (op === 'explain') {
    if (!arg.tool) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'TOOL_OBRIGATORIO' };
    const target = currentTargetCached();
    const simArgs = Object.assign({}, arg.args || {});
    const dec = await POL.decide({ tool: arg.tool, args: simArgs, mode: arg.mode || simArgs.mode, target,
      proof: target ? L.proofOf(sessFast(), Date.now(), { target }) : null, request_id: rid, simulate: true,
      ctl, tasklist_rows: tasklistRowsFor(arg.tool, simArgs) });
    POL.audit(dec, { simulate: true, executed: false });
    const tok = dec.decision === 'allow'
      ? POL.issueDecisionToken({ tool: arg.tool, target_id: target && target.target_id, mode: dec.mode, risk: dec.risk, args: simArgs })
      : null;
    return Object.assign({ ok: true, exit: 0, verdict: 'ok', tool: 'hv_policy', op, simulated: true, executed: false,
      target_touched: false, note: 'SIMULACAO: nada foi executado, nenhum lock foi pego, nenhuma cota consumida' },
      tok || {}, dec, { target_touched: false });   // explain e' SIMULACAO: o campo de topo nunca reflete toque
  }
  if (op === 'quarantine_list') {
    // v1.63 repair-2: visao COMPACTA. O retorno com a evidencia completa passou de 48 KB (crescimento
    // do arquivo ao longo das rodadas) e virava spill sem o array `quarantines` — o gate/operador nao
    // achavam o attempt. Ativos NUNCA sao omitidos; inativos entram capados (max/cap, default 60).
    const q = POL.quarantineState();
    const KEEP = ['kind', 'attempt_id', 'experiment_id', 'tool', 'target_id', 'crash_id', 'mechanism',
      'association', 'confidence', 'requires_review', 'ts', 'justification', 'by'];
    const slim = (r) => { const o = {}; for (const k of KEEP) if (r[k] !== undefined) o[k] = r[k]; o.active = !!r.active; return o; };
    const active = q.filter((x) => x.active);
    const max = capOf(arg, 60);
    const inativos = q.filter((x) => !x.active).slice(0, max);
    return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_policy', op, file: POL.QUAR_FILE, n: q.length,
      active: active.length, capped: active.length + inativos.length < q.length, max_inativos: max,
      note: 'visao compacta (evidencia completa por attempt no arquivo `file`); ativos nunca sao omitidos',
      quarantines: active.map(slim).concat(inativos.map(slim)) };
  }
  if (op === 'quarantine_release') {
    const mode = arg.mode || (TEL.context() && null) || POL.resolveMode({}).mode;
    if (mode !== 'bench') {
      return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_MODE_FORBIDDEN',
        motivo: 'liberar quarentena exige mode=bench explicito', mode };
    }
    const r = POL.releaseQuarantine(arg.attempt_id, arg.justification, 'operador:' + (rid || 'sem-request'));
    TEL.emit('crash_quarantine', { action: 'release', attempt_id: arg.attempt_id, ok: !!r.ok, code: r.code || null });
    return Object.assign({ ok: !!r.ok, exit: r.ok ? 0 : 3, verdict: r.ok ? 'ok' : 'sem_premissa',
      error: r.code || null, tool: 'hv_policy', op }, r);
  }
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'OP_DESCONHECIDA', op };
}

function locksTool(a) {
  const arg = a || {};
  const op = arg.op || 'list';
  const rid = (TEL.context() && TEL.context().request_id) || null;
  if (op === 'list') {
    const r = LK.list();
    return Object.assign({ tool: 'hv_locks', op, exit: 0, verdict: 'ok' }, r);
  }
  if (op === 'release') {
    if (!arg.resource) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'RESOURCE_OBRIGATORIO', tool: 'hv_locks' };
    const owner = arg.owner || rid;
    if (arg.admin === true && (!arg.justification || String(arg.justification).trim().length < 10)) {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'JUSTIFICATIVA_OBRIGATORIA',
        motivo: 'admin=true exige justification >= 10 chars (fica auditado)' };
    }
    const r = LK.release(arg.resource, owner, { admin: arg.admin === true });
    TEL.emit('lock_release', { resource: arg.resource, owner, admin: arg.admin === true, ok: !!r.ok,
      code: r.code || null, was_owner: r.was_owner || null });
    return Object.assign({ ok: !!r.ok, exit: r.ok ? 0 : 3, verdict: r.ok ? 'ok' : 'sem_premissa',
      tool: 'hv_locks', op, error: r.ok ? undefined : (r.code || 'LOCK_NAO_LIBERADO'), denied_code: r.ok ? undefined : r.code }, r);
  }
  if (op === 'renew') {
    if (!arg.resource) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'RESOURCE_OBRIGATORIO', tool: 'hv_locks' };
    const owner = arg.owner || rid;
    const r = LK.renew(arg.resource, owner, arg.ttl_ms);
    TEL.emit('lock_acquire', { resource: arg.resource, owner, action: 'renew', ok: !!r.ok });
    return Object.assign({ ok: !!r.ok, exit: r.ok ? 0 : 3, verdict: r.ok ? 'ok' : 'sem_premissa',
      tool: 'hv_locks', op, error: r.ok ? undefined : r.code }, r);
  }
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'OP_DESCONHECIDA', op };
}

// ---------------------------------------------------------------- v1.60 E1: identidade do alvo
function targetNow() {
  const s = sessFast();
  const t = s && s.target ? s.target : null;
  if (!s || !t) {
    return { ok: false, exit: 3, verdict: 'sem_premissa', tool: 'hv_target', error: 'ERROR_TARGET_AUSENTE',
      target_present: false, target_id: null,
      why: 'nenhuma sessao medida agora (cliente fechado ou hv2ctl sem smap)',
      destrava: 'abrir o cliente (Fishstrap) e medir com hv_smap; sem alvo nao existe target_id' };
  }
  return {
    ok: true, exit: 0, verdict: t.target_present ? 'ok' : 'sem_premissa', tool: 'hv_target',
    target_present: !!t.target_present, target_id: t.target_id || null, target_hash: t.target_hash || null,
    identity_complete: !!t.identity_complete, missing: t.missing || [], why: t.why || null,
    session_id: (t.components || {}).session_id || null,
    components: t.components || {}, canonical: t.canonical || null, schema: TG.SCHEMA,
    evidence: t.evidence || null,
    proof: L.proofOf(s, L.nowMs()),
    nota: 'target_id deriva de machine+boot+pid+base+build+exe_sha256+session_id: qualquer troca de processo/binario/boot muda o id e invalida provas antigas',
  };
}

// ---------------------------------------------------------------- v1.60 E1: manifesto/deploy
// visao de telemetria com teto de tamanho: o MCP devolve < 48 KB inline (acima disso vira spill sem
// events[], o que ja' custou um falso negativo no gate). O arquivo continua completo.
function telemetryView(a) {
  const arg = a || {};
  const t = TEL.tail(arg.tail, arg.kind || null, { full: arg.full === true });
  if (!t.events) return t;
  let evs = t.events;
  while (evs.length > 1 && JSON.stringify(evs).length > 40000) evs = evs.slice(-Math.ceil(evs.length / 2));
  return Object.assign({}, t, { events: evs, n_returned: evs.length, truncated: evs.length < t.n });
}
function manifestOp(a) {
  const dir = a.dir ? path.resolve(a.dir) : path.join(REPO, 'roblox/mcp');
  let r;
  if (a.op === 'write') r = MAN.write(dir);
  else if (a.op === 'deploy') r = MAN.deploy({ dir, to: a.to || __dirname });
  else r = MAN.check({ dir, deployed: a.deployed ? path.resolve(a.deployed) : __dirname });
  const ok = r.ok !== false;
  TEL.emit('manifest_verify', { op: a.op || 'check', ok, n_manifest: (r.checks && r.checks.n_manifest) || r.count || null,
    n_disk: (r.checks && r.checks.n_disk) || null, n_deployed: (r.checks && r.checks.n_deployed) || null,
    errors: (r.errors || []).slice(0, 10).map((e) => e.code + ':' + e.path), dir });
  return Object.assign({ tool: 'hv_manifest', ok, exit: ok ? 0 : 4, verdict: ok ? 'ok' : 'falso_positivo' }, r,
    ok ? {} : { error: (r.errors[0] || {}).code || 'MANIFESTO_FALHOU', n_errors: (r.errors || []).length });
}

// ---------------------------------------------------------------- v1.62 E3: experimento / gate / superficie
async function experimentTool(a) {
  const arg = a || {};
  const op = arg.op || 'status';
  const rid = (TEL.context() && TEL.context().request_id) || null;
  const target = currentTargetCached();
  if (op === 'create') {
    return EXP.create({ name: arg.name, hypothesis: arg.hypothesis, target_id: arg.target_id,
      mode: arg.mode || POL.resolveMode({}).mode, risk: arg.risk, primitive: arg.primitive || arg.tool || null,
      route_id: arg.route_id, max_attempts: arg.max_attempts });
  }
  if (op === 'plan') {
    if (!arg.experiment_id) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_ID_OBRIGATORIO' };
    const exp = EXP.stateOf(arg.experiment_id);
    if (!exp) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: arg.experiment_id };
    const toolName = exp.primitive || (exp.risk === 'inject' ? 'hv_inject' : null);
    if (!toolName) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_PRIMITIVE_OBRIGATORIO',
      motivo: 'risk=' + exp.risk + ' sem primitiva declarada: informe primitive no create' };
    const dec = await POL.decide({ tool: toolName, args: {}, mode: exp.mode, target,
      proof: target ? L.proofOf(target.kind === 'bench' ? benchSessOf(target) : sessFast(), Date.now(), { target }) : null, request_id: rid, simulate: true,
      ctl, tasklist_rows: tasklistRowsCached() });
    POL.audit(dec, { tool: 'hv_experiment', action: 'plan', experiment_id: exp.experiment_id, simulated: true });
    return EXP.plan(exp.experiment_id, dec);
  }
  if (op === 'run') {
    if (!arg.experiment_id) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_ID_OBRIGATORIO' };
    const exp = EXP.stateOf(arg.experiment_id);
    if (!exp) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'EXP_DESCONHECIDO', experiment_id: arg.experiment_id };
    const toolName = arg.tool || exp.primitive;
    if (!toolName) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'EXP_TOOL_OBRIGATORIO' };
    let lh = null;
    try { lh = await SST.listenerHealth(); } catch (e) { lh = null; }
    return EXP.run({ experiment_id: exp.experiment_id, tool: toolName, args: arg.args || {}, gate: arg.gate,
      target, decl: POL.declOf(toolName), listener: lh, rows: tasklistRowsCached(),
      client_ready: !!(target && target.target_present), client_place: null,
      decide: async (o) => {
        const d = await POL.decide({ tool: o.tool, args: o.args || {}, mode: o.mode, request_id: o.request_id, target: o.target,
          proof: o.target ? L.proofOf(o.target.kind === 'bench' ? benchSessOf(o.target) : sessFast(), Date.now(), { target: o.target }) : null, ctl, tasklist_rows: tasklistRowsCached() });
        POL.audit(d, { tool: 'hv_experiment', action: 'run', experiment_id: exp.experiment_id, attempt_id: o.request_id });
        return d;
      } });
  }
  if (op === 'status') {
    if (!arg.experiment_id) return Object.assign({ ok: true, exit: 0, verdict: 'ok', tool: 'hv_experiment' },
      { experiments: EXP.list().map((e) => ({ experiment_id: e.experiment_id, name: e.name, status: e.status, verdict: e.verdict,
        risk: e.risk, mode: e.mode, target_id: e.target_id, n_attempts: e.n_attempts, created_at: e.created_at })), orphans: EXP.orphans().length });
    return EXP.status(arg.experiment_id);
  }
  if (op === 'list') return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_experiment', n: EXP.list().length, experiments: EXP.list() };
  if (op === 'abort') return EXP.abort(arg.experiment_id, arg.reason, { admin: arg.admin === true });
  if (op === 'reap') return EXP.reap();
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'OP_DESCONHECIDA', op };
}

async function benchGateTool(a) {
  const arg = a || {};
  const op = arg.op || 'capture';
  const target = currentTargetCached();
  let lh = null;
  try { lh = await SST.listenerHealth(); } catch (e) { lh = null; }
  const common = { target, listener: lh, rows: tasklistRowsCached(),
    client_ready: !!(target && target.target_present), client_place: null };
  if (op === 'capture') {
    const snap = await BGT.capture(common);
    return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_gate', op: 'capture', captured: snap };
  }
  if (op === 'pre') {
    return Object.assign({ tool: 'hv_bench_gate' }, await BGT.run(Object.assign({ phase: 'pre',
      experiment_id: arg.experiment_id || null, attempt_id: arg.attempt_id || null }, common)));
  }
  if (op === 'post') {
    let pre = null;
    if (arg.pre_gate_id) {
      const rec = BGT.readAll().find((g) => g.gate_id === arg.pre_gate_id);
      pre = rec ? rec.captured : null;
      if (!pre) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'GATE_PRE_DESCONHECIDO', pre_gate_id: arg.pre_gate_id };
    } else if (arg.attempt_id) {
      const rec = BGT.forAttempt(arg.attempt_id).find((g) => g.phase === 'pre');
      pre = rec ? rec.captured : null;
    }
    if (!pre) return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'GATE_PRE_OBRIGATORIO',
      hint: 'informe pre_gate_id ou attempt_id com gate pre registrado' };
    return Object.assign({ tool: 'hv_bench_gate' }, await BGT.run(Object.assign({ phase: 'post', pre,
      experiment_id: arg.experiment_id || null, attempt_id: arg.attempt_id || null }, common)));
  }
  if (op === 'list') {
    const all = BGT.readAll();
    return { ok: true, exit: 0, verdict: 'ok', tool: 'hv_bench_gate', n: all.length,
      gates: all.slice(-40).map((g) => ({ gate_id: g.gate_id, phase: g.phase, experiment_id: g.experiment_id,
        attempt_id: g.attempt_id, verdict: g.verdict, blockers: (g.blockers || []).map((b) => b.code), ts: g.ts })) };
  }
  return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'OP_DESCONHECIDA', op };
}

async function surfaceTool(a) {
  const arg = a || {};
  return SURF.surface({ target: currentTargetEffective(), max_regions: arg.max_regions, filter: arg.filter });
}

// execucao registrada (E3 #6): build/test/experiment que passa pelo MCP aparece em active_runs
async function withRun(resource, command, lockRef, fn) {
  const run = AR.start({ resource, command, lock_ref: lockRef || null, pid: process.pid, parent_pid: process.ppid });
  let rc = null, err = null;
  try { const out = await fn(); rc = out && Number.isFinite(out.exit) ? out.exit : (out && out.ok === false ? 1 : 0); return out; }
  catch (e) { err = String((e && e.message) || e); throw e; }
  finally { AR.finish(run.run_id, { exit_code: rc, status: err ? 'failed' : (rc === 0 ? 'finished' : 'failed') }); }
}

function resolveHandler(name) {
  if (PRIM[name]) return PRIM[name];
  if (NEW[name]) return NEW[name];
  if (ALIAS[name]) return ALIAS[name];
  if (TIDX.has(name)) return callTool;
  return null;
}

function callTool(name, a) { return callToolImpl(name, a); }
callTool.resolve = resolveHandler;
callTool.bindTools = () => { ST.bind(TOOLS, callTool); };

// ---------------------------------------------------------------- v1.61 E2: politica na frente de TUDO
function policySummary(dec) {
  if (!dec) return null;
  return { decision: dec.decision, reason: dec.reason || null, policy_version: dec.policy_version,
    mode: dec.mode, mode_source: dec.mode_source, risk: dec.risk, audit_ref: dec.audit_ref,
    attempt_id: dec.attempt_id || null, required_actions: dec.required_actions || [],
    lock: dec.lock ? dec.lock.resource : null, dry_run: dec.dry_run === true,
    target_kind: dec.target_kind || null, target_touched: dec.target_touched === true };
}

// Falha de politica NUNCA vira excecao generica: volta com codigo nomeado + referencia de auditoria.
function policyFailure(dec) {
  if (!dec || dec.decision === 'allow' || dec.decision === 'dry_run') return null;
  const out = {
    ok: false, exit: dec.denial_code === 'POLICY_TOOL_DESCONHECIDA' ? 5 : 3,
    verdict: dec.decision === 'require_approval' ? 'requer_aprovacao' : 'sem_premissa',
    error: dec.denial_code || 'POLICY_DENIED', denial_code: dec.denial_code || null,
    decision: dec.decision, reason: dec.reason || null, policy_version: dec.policy_version,
    tool: dec.tool, risk: dec.risk, mode: dec.mode, mode_source: dec.mode_source,
    target_id: dec.target_id || null, target_kind: dec.target_kind || null, dry_run: dec.dry_run === true,
    required_actions: dec.required_actions || [], audit_ref: dec.audit_ref, target_touched: false,
  };
  for (const k of ['retry_after_ms', 'limit', 'window_ms', 'used', 'resource', 'holder', 'remaining_ms', 'ttl_ms',
    'since', 'missing', 'irreversible_reason', 'quarantined', 'attempt_id', 'quarantine_ts', 'release_hint', 'modes', 'aceitos',
    'listener', 'detail', 'plan_blockers']) {
    if (dec[k] !== undefined && dec[k] !== null) out[k] = dec[k];
  }
  return out;
}

// plano estatico: descreve o que seria feito, sem executar nada
function staticPlan(name, a, dec, target) {
  const decl = POL.declOf(name);
  return {
    ok: true, exit: 0, verdict: 'ok', tool: name, dry_run: true, applied: false, target_touched: false,
    target_id: dec.target_id || null,
    would_run: { tool: name, risk: dec.risk, args_keys: Object.keys(a || {}).filter((k) => !['mode', 'target_id', 'target_touched'].includes(k)),
      va: a.va || null, hex_bytes: MUT.isHex(a.hex) ? MUT.normHex(a.hex).length / 2 : null,
      script: a.script || null, project: a.project || null, path: a.path || null, url: a.url || null, code_bytes: typeof a.code === 'string' ? a.code.length : null },
    requires: decl ? decl.requires : [], rollback: decl ? decl.rollback : null,
    reversible: decl ? decl.reversible : null,
    steps: ['dry-run: NADA foi executado', 'executar exige dry_run=false' + (dec.mode === 'lab' ? ' e mode=bench' : '')],
    policy: policySummary(dec),
  };
}
// precheck do PLANO: o dry-run nao pode dizer "ok" para artefato/script que nao existe
function planPrecheck(name, a) {
  const fsx = require('node:fs');
  if (name === 'hv_restore') {
    if (!a.file || !fsx.existsSync(String(a.file))) return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_ARTEFATO_AUSENTE', arquivo: a.file || null,
      destrava: 'gerar o snapshot com hv_grab/hv_snap antes de restaurar' };
    return null;
  }
  if (name === 'hv_place_run' || name === 'hv_ui_delta') {
    const rel = name === 'hv_place_run' ? a.script : a.project;
    const p = path.resolve(REPO, String(rel || ''));
    if (!rel || !fsx.existsSync(p)) {
      return { ok: false, exit: 5, verdict: 'instrumento_invalido',
        error: name === 'hv_place_run' ? 'SCRIPT_NAO_ENCONTRADO' : 'PROJECT_NAO_ENCONTRADO', path: p };
    }
    return null;
  }
  return null;
}
function dryRunPlan(name, a, dec, target) {
  const pre = planPrecheck(name, a);
  if (pre) return Object.assign({ tool: name, dry_run: true, applied: false, target_touched: false,
    target_id: dec.target_id || null, policy: policySummary(dec) }, pre);
  if (name === 'hv_mem_write') {
    const p = MUT.planMemoryWrite({ args: a, target, decision: dec });
    p.policy = policySummary(dec);
    return p;
  }
  if (name === 'hv_fs' && a.op === 'write') {
    const p = fsPathOf(a.path);
    const bytes = Buffer.byteLength(a.data === undefined || a.data === null ? '' : String(a.data));
    const allowed = fsAllowed(p);
    return { tool: name, dry_run: true, applied: false, target_touched: false, target_id: dec.target_id || null,
      would_write: { path: p, bytes, mode: 'utf8', allowed, max_bytes: FS_MAX_BYTES, within_allowlist: allowed },
      requires: ['allowlist', 'size<=max_bytes'], rollback: 'hv_fs op=delete (sem lixo fora da allowlist)',
      blockers: allowed && bytes <= FS_MAX_BYTES ? [] : [allowed ? 'POLICY_FS_TAMANHO' : 'POLICY_FS_FORA_DA_ALLOWLIST'],
      steps: ['dry-run: NADA foi escrito', 'executar exige dry_run=false + mode=bench'],
      policy: policySummary(dec) };
  }
  if (name === 'hv_library' && a.op === 'fetch') {
    const h = POL.hostAllowed(a.url);
    return { tool: name, dry_run: true, applied: false, target_touched: false, target_id: dec.target_id || null,
      would_fetch: { url: String(a.url || '').slice(0, 300), host: h.host, allowed: !!h.ok, allowlist: h.allowlist || null,
        max_bytes: 2 * 1024 * 1024, timeout_ms: 15000, dest: path.join(SCRIPTS, 'library') },
      requires: ['host_allowlist', 'size<=2MiB'], blockers: h.ok ? [] : [h.code],
      steps: ['dry-run: NADA foi baixado', 'executar exige dry_run=false + mode=bench'],
      policy: policySummary(dec) };
  }
  return staticPlan(name, a, dec, target);
}

// tasklist com cache de 5 s: o check de suite em voo nao pode custar 100 ms por mutacao
let ROWS_CACHE = { at: 0, rows: [] };
function tasklistRowsCached() {
  if (Date.now() - ROWS_CACHE.at < 5000) return ROWS_CACHE.rows;
  try {
    const out = execFileSync('tasklist', ['/fo', 'csv', '/nh'], { encoding: 'utf8', windowsHide: true, timeout: 15000, maxBuffer: 1 << 24 });
    const rows = [];
    for (const line of String(out).split(/\r?\n/)) {
      const m = /^"([^"]+)","([0-9]+)"/.exec(line.trim());
      if (m) rows.push({ image: m[1].toLowerCase(), pid: Number(m[2]) });
    }
    ROWS_CACHE = { at: Date.now(), rows };
  } catch (e) { ROWS_CACHE = { at: Date.now(), rows: [] }; }
  return ROWS_CACHE.rows;
}
// v1.66 (R1): tasklist so' e' consultado para risco que USA a deteccao de suite/build (mutate/inject/
// release/driver). Em leitura (hv_dm/hv_status/hv_smap) o custo de ~100 ms era pago sem uso.
function tasklistRowsFor(name, args) {
  let risk = null;
  try { risk = POL.riskOf(name, args || {}); } catch (e) { risk = null; }
  if (!risk) { try { const d = POL.declOf(name); risk = d && d.risk; } catch (e) { /* sem declaracao */ } }
  return ['mutate', 'inject', 'release', 'driver'].includes(risk) ? tasklistRowsCached() : null;
}

async function callToolImpl(name, a) {
  a = a || {};
  const bad = validateArgs(name, a);
  if (bad) return bad;
  // v1.60 E1: target_id informado tem de ser o alvo resolvido AGORA (antes de qualquer leitura/escrita)
  if (a.target_id !== undefined && a.target_id !== null && a.target_id !== '') {
    const cur = currentTargetCached();
    if (!cur || !cur.target_id) {
      TEL.emit('target_mismatch', { tool: name, requested: a.target_id, current: null, reason: 'sem alvo' });
      return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_AUSENTE', tool: name,
        requested_target_id: a.target_id, target_present: false, target_touched: false,
        destrava: 'abrir o cliente e medir; target_id de uma sessao morta nao vale para a atual' };
    }
    if (a.target_id !== cur.target_id) {
      TEL.emit('target_mismatch', { tool: name, requested: a.target_id, current: cur.target_id, reason: 'target_id divergente' });
      return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'ERROR_TARGET_MISMATCH', tool: name,
        requested_target_id: a.target_id, target_id: cur.target_id, target_present: true, target_touched: false,
        atual: { pid: (cur.components || {}).pid, base: (cur.components || {}).base, build: (cur.components || {}).build,
          boot_id: (cur.components || {}).boot_id, exe_sha256: (cur.components || {}).exe_sha256 },
        motivo: 'o alvo mudou desde que o target_id foi obtido (pid/boot/binario/sessao): a acao nao roda em outro alvo',
        destrava: 'reobter com hv_target e repetir no alvo atual' };
    }
  }
  // E2: DECISAO DE POLITICA antes de qualquer efeito. allow -> executa; dry_run -> plano; resto -> erro nomeado.
  const rmArg = runModeOf(name, a);
  const dep = rmArg.deprecated ? { arg: 'mode', use: 'run_mode', value: rmArg.value,
    motivo: 'mode= neste tool e o modo de EXECUCAO, nao o de politica; renomeado para run_mode (E3 #8)' } : null;
  if (dep) TEL.emit('deprecation', { tool: name, deprecated_arg: 'mode', use: 'run_mode', value: rmArg.value });
  const benchSel = resolveBenchTarget(name, a);
  const target = benchSel || currentTargetCached();
  if (benchSel) BT.setSelected(benchSel);
  const reqId = (TEL.context() && TEL.context().request_id) || null;
  let dec;
  try {
    dec = await POL.decide({ tool: name, args: a, mode: MODE_ARG_TOOLS.has(name) ? a.mode : undefined, target,
      proof: target ? L.proofOf(target.kind === 'bench' ? benchSessOf(target) : sessFast(), Date.now(), { target }) : null,
      request_id: reqId, ctl, tasklist_rows: tasklistRowsFor(name, a) });
  } catch (e) {
    return { ok: false, exit: 5, verdict: 'instrumento_invalido', error: 'POLICY_ENGINE_ERROR',
      motivo: String((e && e.message) || e).slice(0, 200), tool: name, target_touched: false };
  }
  POL.audit(dec, { tool: name });
  const fail = policyFailure(dec);
  if (fail) { if (dep) fail.deprecation = dep; return fail; }
  if (dec.decision === 'dry_run') {
    const plan = dryRunPlan(name, a, dec, target);
    TEL.emit('dry_run', { tool: name, risk: dec.risk, mode: dec.mode, audit_ref: dec.audit_ref,
      backup_created: plan.backup_created === undefined ? null : plan.backup_created,
      target_touched: false, plan_ok: plan.ok !== false });
    if (dep) plan.deprecation = dep;
    return plan;
  }
  const decl = POL.declOf(name);
  if (dec.attempt_id && decl && decl.exempt !== 'ledger_metadata') {
    MUT.recordAttempt({ tool: name, attempt_id: dec.attempt_id, target_id: dec.target_id, request_id: reqId,
      effect: decl && decl.side_effect, mode: dec.mode });
  }
  try {
    const out = await dispatchTool(name, a, dec);
    // side effect para tool com efeito declarado que nao registrou o proprio (mem_write/undo registram)
    if (decl && decl.side_effect && out && out.ok !== false && out.side_effect_registered !== true) {
      const se = MUT.genericSideEffect({ tool: name, decl, args: a, target, decision: dec, result: out, request_id: reqId });
      if (out && typeof out === 'object') { out.side_effect_ref = (se && se.ref) || null; out.side_effect_registered = true; }
    }
    if (out && typeof out === 'object') out.policy = policySummary(dec);
    if (out && typeof out === 'object' && dep) out.deprecation = dep;
    // E4: chamada roteada para a bancada devolve a PROVA e o target_id da bancada (o envelope do
    // handle nao pode sobrescrever com a producao: a selecao ja' foi limpa quando ele roda)
    if (benchSel && out && typeof out === 'object') {
      out.target_id = out.target_id && out.target_kind === 'bench' ? out.target_id : benchSel.target_id;
      out.target_kind = out.target_kind || 'bench';
      out.proof = L.proofOf(benchSessOf(benchSel), Date.now(), { target: benchSel });
    }
    return out;
  } finally {
    if (benchSel || name === 'hv_bench_run') BT.setSelected(null);
    if (dec.lock && dec.lock.acquired) {
      const rel = LK.release(dec.lock.resource, dec.lock.owner);
      TEL.emit('lock_release', { resource: dec.lock.resource, owner: dec.lock.owner, ok: !!rel.ok,
        held_for_ms: rel.held_for_ms === undefined ? null : rel.held_for_ms });
    }
  }
}

async function dispatchTool(name, a, dec) {
  // v1.61 E2: escrita/undo de memoria passam pelo pipeline (backup+verify+side_effect), nunca pelo primitivo cru
  if (name === 'hv_mem_write') {
    const r = MUT.executeMemoryWrite({ args: a, target: currentTargetEffective(), decision: dec, request_id: dec.request_id });
    r.side_effect_registered = true;
    return r;
  }
  if (name === 'hv_mem_undo') {
    const r = MUT.undoMemoryWrite({ args: a, target: currentTargetEffective(), decision: dec, request_id: dec.request_id });
    r.side_effect_registered = true;
    return r;
  }
  const g = L.preGuard(name, a);
  if (g) return g;
  if (NEW[name]) return NEW[name](a);
  if (ALIAS[name]) return ALIAS[name](a);
  if (PRIM[name]) return PRIM[name](a);
  if (name === 'hv_probes') return runProbe(a || {});
  if (name === 'hv_batch') return batch(a || {});
  switch (name) {
    case 'hv_status': return ui({ cmd: 'status' });
    case 'hv_probe': return ctl(['probe'], 400000);
    case 'hv_read': return PRIM.hv_read_impl(a);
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
      // v1.68 (#0.1): executor offline NAO pode sair com verdict "ok" — falha fechada no topo.
      if (q.ok !== true) return { ok: false, exit: 1, verdict: 'executor_offline', executor_offline: true,
        error: q.error || 'pipe hv2-ctl indisponivel (executor nao esta rodando)',
        destrava: 'subir o executor (C:/hv/mo-rbx-ui.exe) e repetir', queued: q, log: '' };
      return { queued: q, log: ui({ cmd: 'log', n: 60 }).log || '' };
    }
    case 'hv_exec_file': {
      const q = ui({ cmd: 'execfile', path: a.path });
      await sleep(a.wait_ms ?? 1500);
      if (q.ok !== true) return { ok: false, exit: 1, verdict: 'executor_offline', executor_offline: true,
        error: q.error || 'pipe hv2-ctl indisponivel (executor nao esta rodando)', queued: q, log: '' };
      return { queued: q, log: ui({ cmd: 'log', n: 80 }).log || '' };
    }
    case 'hv_exec_url': {
      const q = ui({ cmd: 'execurl', url: a.url });
      await sleep(a.wait_ms ?? 2000);
      if (q.ok !== true) return { ok: false, exit: 1, verdict: 'executor_offline', executor_offline: true,
        error: q.error || 'pipe hv2-ctl indisponivel (executor nao esta rodando)', queued: q, log: '' };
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
    case 'hv_pstate': return require('./state.js').pstate({ pid: a.pid });
    case 'hv_mem_read': return require('./state.js').memRead(a);
    // hv_mem_write / hv_mem_undo sao interceptados no dispatchTool (pipeline com backup/side_effect)
    case 'hv_inject': return require('./state.js').inject(a);
    case 'hv_crash': {
      // v1.60 E1: alem dos arquivos, o resumo PARSEADO dos bugchecks (1001). O detalhe estruturado
      // (bugcheck+!analyze+classification) fica em hv_crash_analyze.
      const ci = require('./state.js').crashInfo();
      const b = await SEC.collectBugchecks(Date.now(), SEC.RECENT_BUGCHECK_MS);
      return Object.assign({}, ci, {
        bugchecks: { ok: b.ok, n_recent: b.n_recent, latest_age_ms: b.latest_age_ms, latest: b.latest,
          events: b.events.slice(0, 5), error: b.error || null },
        analyze_hint: 'hv_crash_analyze {since_min} (ou {dump}) para bugcheck + !analyze estruturado',
      });
    }
    case 'hv_events': return require('./state.js').events(a);
    case 'hv_watch': return require('./state.js').watch(a);
    case 'hv_report': return require('./state.js').report();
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
        if (!fsAllowed(inSandbox)) {
          TEL.emit('policy_decision', { tool: 'hv_fs', decision: 'deny', denial_code: 'POLICY_FS_FORA_DA_ALLOWLIST', path: inSandbox });
          return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_FS_FORA_DA_ALLOWLIST', path: inSandbox,
            allowlist: FS_ALLOW, target_touched: false, destrava: 'escrever dentro de ' + FS_ALLOW.join(' ou ') };
        }
        const bytes = Buffer.byteLength(a.data === undefined || a.data === null ? '' : String(a.data));
        if (bytes > FS_MAX_BYTES) {
          return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_FS_TAMANHO', bytes, max_bytes: FS_MAX_BYTES };
        }
        fs.mkdirSync(path.dirname(inSandbox), { recursive: true });
        fs.writeFileSync(inSandbox, a.data ?? '', 'utf8');
        return { ok: true, path: inSandbox, bytes };
      }
      if (a.op === 'list') {
        const dir = fs.existsSync(inSandbox) ? inSandbox : path.resolve(a.path);
        if (!fs.existsSync(dir)) return { ok: false, error: 'diretorio nao existe: ' + dir };
        return { ok: true, path: dir, entries: fs.readdirSync(dir) };
      }
      if (a.op === 'delete') {
        if (!fsAllowed(inSandbox)) {
          return { ok: false, exit: 3, verdict: 'sem_premissa', error: 'POLICY_FS_FORA_DA_ALLOWLIST', path: inSandbox,
            allowlist: FS_ALLOW, target_touched: false };
        }
        fs.rmSync(inSandbox, { force: true }); return { ok: true, path: inSandbox };
      }
      return { ok: false, error: 'op desconhecida' };
    }
    case 'hv_build': {
      return withRun('build', 'hv_build ' + a.op + ' ' + String(a.input || '').slice(0, 120), 'build', async () => {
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
      });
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
      if (q.ok !== true) return { ok: false, exit: 1, verdict: 'executor_offline', executor_offline: true,
        error: q.error || 'pipe hv2-ctl indisponivel (executor nao esta rodando)', queued: q, new_log: '' };
      await sleep(a.wait_ms ?? 4000);
      const after = ui({ cmd: 'log', n: 400 }).log ?? '';
      const fresh = after.length > before.length ? after.slice(before.length) : after;
      return { ok: q.ok === true, queued: q, new_log: fresh, saw_exec_ok: after.lastIndexOf('[exec] ok') !== -1 };
    }
    default:
      return { ok: false, verdict: 'instrumento_invalido', exit: 2, error: 'ferramenta desconhecida: ' + name };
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
      instructions:
        'Controlador do HV-2 (Roblox via hypervisor HV-1), v1.62 E3. Comece por hv_doctor ou hv_where. ' +
        'POLITICA (E2): TODA chamada passa por policy.decide(). Modos lab|bench|production (arg mode= > sessao ' +
        'C:/hv/hv2mcp-session.json > env HV2_MODE > policy.config.json > lab). Em lab a mutacao e DRY-RUN por padrao; ' +
        'executar exige mode=bench + dry_run=false (+ confirm/irreversible_ack). Falha de politica volta com codigo ' +
        'nomeado + audit_ref. hv_policy op=explain SIMULA e emite decision_token (TTL 30 s) que a execucao revalida ' +
        '(contexto diferente -> POLICY_DECISION_STALE). hv_locks op=list|release|renew (release so do proprio owner). ' +
        'EXPERIMENTOS (E3): hv_experiment op=create {name,hypothesis,target_id,mode,risk,primitive} -> op=plan ' +
        '(plano aprovado pela politica) -> op=run {experiment_id,tool,args} (attempt_id criado ANTES, lock com dono=attempt, ' +
        'bench gate OBRIGATORIO para inject|driver, side_effect, veredito supported|refuted|inconclusive|blocked) -> ' +
        'op=status|abort|reap. hv_bench_gate pre|post|capture compara por DELTA: novo minidump/bugcheck=fail, cliente ' +
        'morto/boot/binario trocado=blocked. hv_surface e READ-ONLY (mitigacoes CFG/ACG/CIG, regioes VirtualQueryEx, ' +
        'modulos, heap). run_mode substitui mode= em hv_place_run/hv_selftest (mode antigo aceito com deprecation). ' +
        'hv_fs write tem allowlist + dry-run; hv_library fetch exige host na allowlist. IDENTIDADE: hv_target -> ' +
        'target_id=tgt_<sha256>; toda tool aceita target_id e devolve target_id/target_present; prova assinada com ' +
        'target_id/boot_id/exe_sha256/session_id. CRASH: hv_crash_analyze; cache com freshness; deploy por hv_manifest; ' +
        'telemetria hv_telemetry com request_id herdado. BANCADA (E4): hv_bench_target (create/start/inspect/stop/cleanup/list) cria alvo DESCARTÁVEL (nunca o cliente); hv_bench_scenario lista 8 cenários; hv_bench_run executa cenário como EXPERIMENTO completo (gate pré/pós, undo verificado, crash_simulado -> crash_suspected+quarentena); hv_bench_report gera relatório por EVIDÊNCIA (passed só com undo verificado). MUTAÇÃO REAL (v1.63 repair): decidida por risk+capability+prova+lock+backup/undo+gate POR CHAMADA, sem bloqueio por target_kind (mode=bench concede memory_write/inject; mode=production concede leitura/observacao). Exit: 0=ok 3=sem_premissa 4=falso_positivo 5=instrumento_invalido.',
    });
    return;
  }
  if (method === 'notifications/initialized' || method === 'initialized') return;
  if (method === 'ping') { reply(id, {}); return; }
  if (method === 'tools/list') { reply(id, { tools: TOOLS }); return; }
  if (method === 'tools/call') {
    const name = params && params.name;
    const args = (params && params.arguments) || {};
    const t0 = Date.now();
    const rid = TEL.newRequestId();
    let out = null;
    let tgK = null;
    let status = 'ok', error_code = null, crash = null;
    tgK = currentTargetEffective();
    try {
      const raw = await TEL.runWithContext({ request_id: rid, tool: name }, () => callTool(name, args));
      out = Object.assign({ tool: name, ms: Date.now() - t0 }, raw || {});
      // v1.65 (#8): idades com NOMES distintos (uptime do processo x idade da medicao em cache)
      if (out.sess && out.sess.age_s !== undefined) { out.sess.age_kind = 'process_uptime_s'; out.session_age_s = out.sess.age_s; }
      // v1.55 D2: todo artefato carrega pid/base/build/mtime/age_ms da medicao desta chamada
      // v1.60 E1: e agora tambem target_id/boot_id/exe_sha256/session_id/signature
      if (!out.proof) out.proof = L.proofOf(tgK && tgK.kind === 'bench' ? benchSessOf(tgK) : sessFast(), t0);
      out.proof.age_ms = Date.now() - (out.proof.ts || t0);
      if (out.exit === undefined) out.exit = out.ok === false ? 1 : 0;
      if (out.verdict === undefined) out.verdict = out.exit === 0 ? 'ok' : 'sem_premissa';
    } catch (e) {
      crash = String((e && e.message) || e);
      out = { tool: name, ok: false, exit: 1, verdict: 'instrumento_invalido', error: crash, ms: Date.now() - t0 };
    }
    // E1: target_id em TODO retorno. Quando o corpo ja' tem prova, a prova manda (foi medida na mesma
    // sessao que a tool usou); senao, o alvo resolvido agora.
    const tg = currentTargetEffective();
    const bound = (out.proof && out.proof.target_id) || out.target_id || (tg && tg.target_id) || null;
    out.target_id = bound || null;
    out.target_present = !!(out.target_present || (tg && tg.target_present) || (out.proof && out.proof.target_present));
    out.request_id = rid;
    status = out.exit === 0 ? 'ok' : (out.exit === 3 ? 'denied' : 'error');
    error_code = out.error ? String(out.error).split(':')[0] : null;
    TEL.emit('tool_invocation', {
      request_id: rid, tool: name, status, duration_ms: Date.now() - t0, error_code,
      target_id: bound, target_present: out.target_present, exit: out.exit, verdict: out.verdict,
      proof: out.proof ? { fresh: !!out.proof.fresh, target_bound: !!out.proof.target_bound,
        boot_bound: !!out.proof.boot_bound, exe_bound: !!out.proof.exe_bound, age_ms: out.proof.age_ms } : null,
      args_keys: Object.keys(args).filter((k) => k !== 'target_id').slice(0, 12),
      crash: crash ? crash.slice(0, 160) : null,
    });
    const body = spill(name, process.pid, out);
    if (body !== out) { body.target_id = out.target_id; body.target_present = out.target_present; body.request_id = rid; }
    text(id, JSON.stringify(body, null, 1), (out.exit !== 0 && out.verdict !== 'sem_premissa' && out.verdict !== 'falso_positivo'));
    return;
  }
  if (id !== undefined) fail(id, -32601, `metodo nao suportado: ${method}`);
}

// v1.55: liga as dependencias (ledger<-hv2ctl, doctor<-ctl, selftest<-TOOLS/callTool) antes do loop
L.seedIfEmpty();
L.bindSession(sessFast);
L.bindTarget(currentTargetCached);   // v1.60 E1: prova e consumidores comparam contra o alvo atual
require('./state.js').bindTarget(currentTargetCached);   // escrita/injecao: pid pedido tem de ser o do alvo
EXP.bindDispatch((tool, args, dec) => dispatchTool(tool, args, dec));   // E3: experimento orquestra a primitiva
DOC.bindCtl(ctl);
require('./state.js').bindTarget(currentTargetEffective);   // E4: bancada selecionada vale como alvo do pid
require('./ledger.js').bindTarget(currentTargetEffective);
callTool.bindTools();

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
  const t0 = Date.now();
  const timer = setInterval(() => {
    if (g_pending === 0 || Date.now() - t0 > 20000) { clearInterval(timer); process.exit(0); }
  }, 50);
});