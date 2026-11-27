# CHANGELOG — HV-2 (executor nativo para o cliente Roblox)



















Formato: versao, escopo, hashes medidos. Cada tag e' anotada; as notas longas vivem em









`release-notes-vX.Y.Z.md`. Hashes: `mo-rbx-host.exe` / `mo-rbx-ui.exe` / `mo-client.dll`.



















## v1.46 - 2026-11-20 - "Primitivas forenses no MCP" (needle/chain/valid/offsets/threads/protmap/tick/diff + 16 tools)

- `roblox/src/hv2ctl_ops.cpp` (novo): `needle` (chunk de 1 MiB, 470-524 MB/s, coverage + reread por hit),
  `chain` (hops declarativos com protect/type por salto), `valid` (tstring/classname/proto/luatable/lua_state
  + `--plant` com controle positivo E negativo), `offsets` (registro live|dead com a evidencia),
  `threads` (CONTEXT_FULL, contraprova err=998, RIP por modulo, frame_mode pdata|rx_scan),
  `protmap`, `tick` (bait de CFrame), `snap`/`diff`/`restore`, `smap`, `dm`, `ts`, `canon` (detached).
- Envelope de sessao `{base, build, sid, dm, ts, exe}` em toda resposta; exit code nomeado
  0=ok 3=sem_premissa 4=falso_positivo 5=instrumento_invalido; saida > 48 KiB vai para arquivo.
- `rbx_core`: `datamodel_cached()` (leitura sem disparar a varredura ancorada de ~199 s).
- `roblox/mcp/server.js` v2.4 (canonical; deploy em `C:\hv\hv2mcp\server.js`): 45 tools, `hv_batch`
  (ate 32 comandos numa chamada), `hv_canon`, `hv_probes` (7 instrumentos promovidos), exit code propagado,
  spill de saida grande para `C:\hv\hv2out`.
- Achado: o Hyperion zera `DataDirectory[3]` (ExceptionTable) na imagem mapeada **e** no arquivo —
  `.pdata` indisponivel por cabeca PE neste build; stack scan declara `frame_mode`.
- Defeito corrigido: `canon` herdava o pipe de stdout do chamador e travava o comando ate' o fim da suite
  (agora `STARTUPINFOEX` + `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`).
- Medido nesta sessao (`sid=1DD78A64366A643`, cliente em menu): `protmap` 46 ms; `needle` 573 MB em 1219 ms
  (0.951 de cobertura, 123 hits); `threads` 121 threads em 31 ms com `unaligned_err=998`; `snap` 5897 regioes
  em 85 ms; `diff` 0 paginas RX novas / 0 protect_changes; MCP: 45 tools, bateria de 15 chamadas em 2,3 s.

## v1.11 - 2026-11-18 - "Wave Platform" (cloud delta sync, analytics dashboard, marketplace versionado)

- Numeracao: pedido rotulado v2.0 pela terceira vez; a v2.0 do repo ja' existe (linha M/O 2.0) e o

  version.json resolve as notas pelo numero -> esta entrega e' a v1.11. O "Ace v2.0" pedido tambem nao

  pode reusar o nome: test_wave_distributed.luau e' o Ace da v1.4, pinado pelo verify-dist.sh -> o Ace

  desta release e' test_wave_platform.luau.

- MEDIDO antes de mexer: cloud (delta sync + manifesto sha256), analytics (dashboard por URL) e

  marketplace (publish/versions/install com sha) JA' existiam desde a v1.4/v1.5 e ja' estavam gateados

  (verify-dist §4/§5, verify-integ §6). O pedido re-descreve comportamento existente.

- O que faltava e foi entregue: (a) hv1.marketplace.update(nome) NAO existia; (b) token integrity=OK no

  CLOUD_SYNC (o log dizia manifest_ok=1); (c) metricas users_online/active_waves no JSON/HTML do

  dashboard; (d) hv_dr --version preso no literal "1.8" -> rbx_version.h (versao unica host+driver).

- CAUSA RAIZ corrigida: http_fetch_ex alocava malloc(n) SEM terminador e os parsers de .index

  escreviam buf[len]=0 -> overflow de 1 byte no heap, rc=127 intermitente dentro de marketplace.update.

  Conserto: malloc(n+1) + copy[n]=0 e index_next_line() lendo para buffer local (usado tambem pelo

  versions, que tinha o mesmo defeito latente desde o v1.5).

- MEDIDO: CLOUD_SYNC 2 uploaded / 2 downloaded / integrity=OK / 2a passada unchanged=2; ANALYTICS_OK

  3 users, 3 waves, avg_cpu=0.01ms/frame com dashboard 200 na URL; MARKETPLACE_OK 1.0 installed, sha=

  e MARKETPLACE_UPDATE 1.0 -> 1.1 com o sha do publish conferido.

- Novos: tool/baits/test_wave_platform.luau (Ace, 21 checagens), tool/verify-platform.sh (37 sem build),

  docs/PLATFORM.md, include/rbx_version.h. run_tests.sh roda o gate novo.



## v1.10 - 2026-11-18 - "The Wave Master" (adaptive pumping, parent cache reconciler, wave orchestrator)

- Numeracao: o pedido veio rotulado v2.0, mas a v2.0 do repo ja' existe (linha M/O 2.0) e o version.json

  resolve o arquivo de notas pelo numero -> esta entrega e' a v1.10 (mesmo caso da v1.8).

- Adaptive Pumping: hv1.bridge.pump_adaptive(ms) com alvo de 1 ms (ativo) / 20 ms (inativo) classificado

  pela taxa de chamadas de API (janela de 1 s) e medido com QPC. MEDIDO: ativo 1,91-2,11 ms (requisito

  < 5 ms) e inativo 19,05-20,33 ms. Sem timeBeginPeriod(1) o Sleep(1) do Windows dorme ~15,6 ms.

- Parent Cache Reconciler: cache de filhos por pai (ate' 64, lazy, marca de sujo), gancho de GC via

  lua_newuserdatadtor (o Luau nao tem callback de GC nem collectgarbage; hv1.bridge.gc_collect usa

  lua_gc) e hv1.bridge.reconcile(). MEDIDO: removed=50, active=50, leak=0 e 150 proxies coletados.

- Memoria: lista livre de slots. MEDIDO em 1000 ciclos: reciclados=1000, slots_used 50->50,

  high_water 100->100, working set delta 128 KB.

- Wave Orchestrator (src/rbx_waves.cpp): hv1.waves.run/tick/pause/resume/stop/list/logs/isolation com

  lua_State PROPRIO por wave (setfenv/_ENV nao existem neste Luau) + hv1.msg (bus entre estados, payload

  por copia de valor). MEDIDO: 3 waves ativos, namespace_isolation=ok, bus 14/14 entregues, dropped=0.

- CAUSA RAIZ medida: o corpo do wave roda em co-rotina; assinar dentro dele registrava o handler na

  thread suspensa e a entrega travava (host->wave parou). owner_state() registra/entrega no estado dono.

- Novos: tool/baits/test_wave_master.luau (Ace, 32 checagens), tool/verify-master.sh (25 sem build),

  docs/ORCHESTRATOR.md. build-{host,ui}.bat passam a compilar rbx_waves.cpp e linkar winmm.lib.



## v1.9 - 2026-11-18 - Ponte de Execucao In-Process (factory, service router, cframe bridge, event bus)

- Novo src/rbx_bridge.cpp (+ include/rbx_bridge.h): as quatro arestas do pedido. Factory com slot no

  heap do hospedeiro (remote_ref real, created == slots asserido), Service Router com cache no DataModel

  do alvo, CFrame Bridge com 12 floats + readback float a float, Event Bus com handler Luau.

- Instance.new NAO foi sequestrado por padrao: a porta de falha do v1.8 e' contrato asserido pelo gate

  antigo. O sequestro e' opt-in em hv1.bridge.install_factory(); as duas coisas coexistem.

- MEDIDO: o pedido falava em 16 floats de CFrame; o primitivo do engine guarda 12 (9 rot em OFF_PRIM_ROT

  + 3 pos em OFF_PRIM_POS). Escrever 16 sobrescreve o campo vizinho -> corrigido e asserido no gate.

- MEDIDO: "458 checks" nao era o baseline. Antes de mexer: 502 (prod 228 + wave 39 + composer 30 +

  secure 35 + dist 38 + integ 49 + harden 43 + compat 25 + all 15). Com o gate novo (37 com build): 539.

- MEDIDO (refutacao de premissa): injecao de codigo no RobloxPlayerBeta segue bloqueada (LoadLibrary,

  shellcode sRDI e syscall direta devolvem todos 0xC000071C; PE-sieve acusa 416.455 bytes divergentes).

  Por isso o lado cliente da Ponte e' provado sobre um ALVO DE BANCADA com a mesma tabela de offsets

  (tool/probes/bridge_target.cpp): canal UM real, outro processo, prova independente no log do alvo.

- rbx_task.cpp: add_tick_hook (2o slot). Com um slot so', registrar a Ponte apagava o instance_pump.

- Versao: RBX_EXECUTOR_VERSION/RBX_CLI_VERSION 1.8 -> 1.9 (o gate do harden assere `--version` contra o

  version.json, e o candidato do Auto-Update e' derivado do literal DENTRO do binario).

- Novos: roblox/tool/baits/test_wave_inprocess.luau (Ace, 24 checagens), roblox/tool/verify-bridge.sh

  (33 pass / 0 fail), roblox/docs/BRIDGE.md. run_tests.sh passa a rodar o gate novo.

## v1.8 - 2026-11-17 - Wave Adapter Universal (pre-processador AST, interceptor, modo parcial)

- Novo src/rbx_adapter.cpp: o Parser do Luau localiza as chamadas e o rewriter troca por SPLICE de

  offset - loadstring->hv1.load (devolve chunk), require->hv1.modules.resolve, game:GetService->

  hv1.services_at (cache). Nao casa API em comentario/literal; sintaxe quebrada = fail-closed.

- Interceptor: injeta feature por CONTEUDO do script (.CFrame -> CFrame Lock; Instance.new/ScreenGui

  -> Telemetry HUD). Script neutro nao recebe nada. HUD sem heap de instancias fica 'ativo em console'.

- Partial mode: hv1.run(script, {cframe_lock=false, telemetry=true}) - flag vence a deteccao.

- Bugs proprios corrigidos: elsebody NULL -> segfault no analyze; hv1.modules ausente no preludio;

  loadstring->hv1.run quebrava semantica (tabela chamada); marketplace poluindo caminho de arquivo.

- verify-compat.sh (novo, 23 checks) ; run_tests.sh roda as 9 suites ; 228/39/30/35/38/46/43 sem regressao.


- v1.8b (pos-entrega): install() passa a gravar o sidecar .sha256 (sem ele, o require de um wave


  INSTALADO ia para a rede e dava MARKET_FETCH_FAIL com o hub fora); versao do produto 1.6 -> 1.8


  (batia com version.json) e o gate do update deriva as versoes do binario em vez de digitar literais.


  Copias de teste pre-fix removidas de C:\hv (upd/, v16_upd/, v16_host_candidate.exe).

- Hash: c203d62a94948be0fa4473e7d016fcbea391b9cc9d052b849cf82754be089c22 /

        ebac55c32d0eb97cef6e006a5525308e471d1d6f18be577ffca1d162745d748a /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.7 - 2026-11-17 - Marketplace global, Analytics na URL e Editor com clique de execucao

- Marketplace: publish(name,version) SEM fonte passa a usar a ultima fonte composta na sessao e

  require('hv1://marketplace/<nome>@<versao>') resolve no caminho versionado (waves/<nome>@<versao>.luau).

  Medido: 1.0 e 1.1 publicados, install de outra conta pelo hub, modulo baixado executa.

- Analytics: `hv_dr --analytics` publica o dashboard por padrao (porta 8795; --once para one-shot).

  Medido: URL 200 com HTML (1392 B) e /analytics.json com users/waves/avg_cpu/primitives.

- Editor: botao [Executar wave] no painel - salva e roda o wave (PANEL_RUN + telemetria 1/1/1).

  Primeira versao chamava a VM dentro do WndProc -> exit 3; separado em sinal + execucao fora do handler.

- verify-integ 43 checks / verify-dist 35 checks ; run_tests.sh roda as 8 suites ; 228/39/30/35 sem regressao.

- Hash: e4fa31f195284d78fc440ba74ae9499d0f064512408622c7736125495c4016c0 /

        084b34e9b7085ec7e8146864af2153ac1af10f9314f36a7b72276458a1a9b4dc /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.6 - 2026-11-17 - Auto-Update (delta por chunk), Wave Debugger (breakpoint por node) e Wave Docs

- Novo src/rbx_update.cpp: manifesto por chunk (4096 B), delta (baixa so' o divergente), integrity do

  arquivo montado antes de gravar e swap no proximo start. Medido: patch de 1 byte -> 1 chunk de 129

  (4096 B); 1.6 -> 1.7 com sha identico ao candidato; chunk adulterado = SECURITY_VIOLATION.

- Novo src/rbx_wavedbg.cpp: breakpoint por node consultado ANTES da primitiva; pausa com estado

  ('node teleport, state={x=0,y=100,z=0,lock=true}'), 0 execucoes enquanto pausado, resume() executa.

- Novo src/rbx_docs.cpp: help contextual (params/example/ajuda) - mesma fonte no painel, na CLI e na API.

- Bugs proprios corrigidos: patch que inseria byte (delta falso de 27%); --check-update que escrevia .new

  (agora --dry-run); chunk adulterado no teste era um chunk nao transferido.

- Marketplace: publish(name, version) SEM fonte passa a usar a ultima fonte composta na sessao (era


  MARKETPLACE_NO_BLOB) e require('hv1://marketplace/<nome>@<versao>') passa a resolver no caminho


  versionado (waves/<nome>@<versao>.luau) - antes o '@' era recusado como nome invalido.


- verify-harden.sh (novo, 40 checks) ; verify-integ 38 checks ; run_tests.sh roda as 8 suites.

- Hash: aa9a27bff95a2f9bc79aac76153ee5e54bb3c886f296259464d7c2021c004f16 /

        c3d8ce826e80748c635eca2087b8f7c378ca8792967514eb4ed5b2ea183b9678 /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.5 - 2026-11-17 - Native UI (painel GDI), Wave API assincrona e Marketplace versionado

- Novo src/rbx_panel.cpp + hv_dr --panel: janela nativa com nodes desenhados, arrasto, dialogo de

  parametro, salvar e captura BMP. Medido: 3 nodes, 2 arestas, drag dx=140, edit 5->2.5. Premissa

  REFUTADA: ImGui nao existe no repo/bancada (0 arquivos imgui*) - a funcao pedida foi entregue em

  GDI nativo, sem fingir a biblioteca.

- Wave API: hv1.cloud.sync_async em thread propria (1128 voltas de VM durante a transferencia);

  hv1.panel.script(); hv1.env(name).

- Marketplace publico com versao: publish/versions/install (sha conferido antes de gravar). Medido:

  1.0 e 1.1 publicados, install de outra conta pelo hub.

- Bugs proprios corrigidos: out-params de http_fetch dereferenciados (exit 139 no publish); JSON do

  painel com backslash cru; dialogo modal travando o roteiro; --seconds/--demo fora do pre-scan.

- verify-integ.sh (novo, 33 checks) ; run_tests.sh roda as 7 suites ; 228/39/30/35/32 sem regressao.

- Hash: 192fc6f0a3f2725ac2a49fcb596d91f9d39d79d6e626277b2a1932b8faacc1ac /

        e1f7cbee803fe9e3be7dc417666bc6c0271d858b9d89069f40b4fd3cda7b8228 /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.4 - 2026-11-17 - Wave Editor (nodes), Wave Cloud (delta sync) e Wave Analytics (dashboard)

- Novo src/rbx_editor.cpp + hv1.editor.*: grafo de nodes com validacao nomeada (E_CYCLE/E_UNKNOWN_KIND/

  E_NO_PARAM/E_DUP_ID/E_DANGLING_EDGE) e DUAS exportacoes (documento do editor e JSON do composer).

  Medido: 3 nodes -> 378 B JSON; wave do editor executa (4 nodes no Ace).

- Novo src/rbx_cloud.cpp: delta sync por manifesto sha256 contra origin HTTP (GET/PUT). Medido: 2 up ->

  0 up (unchanged) -> 2 down na 2a maquina -> 1 up ao alterar uma wave. Download verifica sha antes

  de gravar.

- Novo src/rbx_analytics.cpp + hv1.telemetry.publish: agregacao de 1 evento por instancia e dashboard

  HTTP proprio. Medido: 3 users, 3 waves, avg_cpu=0.01ms/frame, dashboard 200 em /

- Bug proprio corrigido: memset sobre AnAgg (std::map) -> exit 139; parser de primitivas cortava na

  primeira virgula; os.getenv inexistente no Luau -> hv1.env(name).

- verify-dist.sh (novo, 29 checks) ; run_tests.sh roda as 6 suites ; 228/39/30/35 sem regressao.

- Hash: 57f92a03a811e7a28b0ad906f0af3ac1747e224952b215dcd24f9dfa82cef95f /

        c137f865f7ba5670ccf8ace22b98a2bfda9b78456070eddf4595b5cd5608c548 /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.3 - 2026-11-17 - Integrity Verifier, Wave Sandbox e Wave Telemetry

- Novo src/rbx_integrity.cpp: SHA256 do proprio binario x baseline da build (JSON-lines, uma entrada

  por binario: CLI e painel). Gate roda ANTES do canal/luaL_newstate; adulterado recusa com

  SECURITY_VIOLATION: INTEGRITY_CHECK_FAILED (baseline mismatch). Medido: 1 byte no offset 780800 ->

  exit 9 e script nao executa; binario sem entrada -> INTEGRITY_NO_BASELINE (fail-closed).

- Novo src/rbx_sandbox.cpp: wave em lua_State separado, ambiente por lista de permissao (36 globais

  negados). os.execute/writefile/getfenv -> SANDBOX_VIOLATION nomeada. Teto duro por PROCESSO

  (run_guarded mata o filho): laco infinito morto em 843 ms com orcamento de 150 ms.

  Limitacao medida: callbacks->interrupt nao dispara em back-edge de laco nesta build do Luau.

- Novo src/rbx_telemetry.cpp: uso por primitiva no PONTO DE EXECUCAO. Medido 50/20 ->

  'TELEMETRY: teleport=50, afk=20, mirror=0'; top-3 e HUD do compositor atualizados.

- verify-secure.sh (novo, 32 checks) ; run_tests.sh roda as 5 suites ; verify-prod 228 / wave 39 /

  composer 30 sem regressao.

- Ace v1.3 = test_wave_resilient_v13.luau (o nome test_wave_resilient.luau e' o Ace da v1.0, pinado

  pelo verify-prod).

- Hash: 047d97374f73df642bc3eb74ca4816cfb21a2242e8440afb5002909be47532fe /

        b3ab536293c87ab0684a4cb140f62a682f25946cb8eb575ebb7527ba6dacaaae /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.2 - 2026-11-17 - Wave Composer (JSON->Luau), Performance Profiler e Community Hub

- Novo src/rbx_composer.cpp (nucleo puro, linkado no hv_dr e no host) + rbx_composer_lua.cpp:

  JSON -> Luau autocontido (Core Runtime inlined). Primitivas teleport/afk/mirror com validacao de

  campo; kind desconhecido e JSON truncado = COMPOSE_FAIL sem gravar script. Medido: 3 primitivas ->

  3577 B de fonte, 3656 B no encoder do cliente.

- hv_dr --compose resolvido ANTES do PID (compor nao toca no alvo).

- Novo src/rbx_profiler.cpp: QPC por hook (pcall/xpcall/require/heartbeat), HV_CPU = cpu_ms/frame.

  Medido no stress: 0.080 ms/frame (criterio < 2 ms). Bug de contagem dupla (112,70% do frame)

  corrigido com guarda de profundidade + regressao no gate.

- rbx_market: namespace hv1://community/<autor>/<wave>, cache por autor, log MARKET_RESOLVED (2512 B).

- verify-composer.sh (novo, 30 checks) ; run_tests.sh roda as 4 suites ; verify-prod 228 / verify-wave

  39 sem regressao.

- Hash: 3e525f0afd7400e3931aa2591a221fdcd8b9ddc28d28a998549a1f34206748d3 /

        def5a5ac11efd8696d734630b4ff3eebbb224f264551717cb8fc1dcdf31281d4 /

        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3



## v1.1 - 2026-11-17 - Wave IDE: Script Debugger, Mirror e Wave Hub
- Novo src/rbx_debugger.cpp: pcall/xpcall interceptados sem mudar semantica (multi-retorno n=4,
  objeto de erro preservado) + mapeamento bytecode->linha (chunk compilado com debugLevel=1;
  maptest prova 3 vs 0) + traceback; formato SCRIPT_ERROR: line N: <msg>. Custo 0,23 ms por pcall.
- Novo src/rbx_market.cpp: require('hv1://marketplace/<nome>') com cache-first verificado por sha256
  (fail-closed), auto-heal de cache adulterado e carga unica por VM; hub fora do ar nao derruba a
  carga cacheada. Medido: 1209 B, 11,1 ms na 1a carga, 0,0018 ms no hit de VM.
- Premissa REFUTADA por medicao: 'ghost no servidor via ReplicatedFirst' - o servico replica
  servidor->cliente e o executor nao tem canal no servidor. Entregue mirror sobre o estado replicado
  (hub/marketplace/ghost.luau, authoritative=false) + GHOST_NO_DATAMODEL nomeado sem DataModel.
- verify-wave.sh (novo, 39 checks: 39 pass / 0 fail / 1 skip) ; verify-prod.sh 228 pass / 0 fail.
- Hash: 4da449e7a81dd0161bfa9fc8d32fc0ea4a407ecb3fb0fbcfabaed3cc59f94c30 /
        2a4e2252d53d7b7aa3b6f0b184a0b9d6dac2ec9e1da185d77ce2e8bebf71edef /
        a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3

## v3.5.41 — 2026-11-15 — Bait de aquecimento, validacao sintetica offline (blob real) e rede como ambiente
- Novos: hv_compile.cpp + build-compile.bat (texto Luau -> bytecode do CLIENTE via rbx_compiler),
  luau_load_bridge.{h,cpp} (shim de 5 argumentos + pipeline load/execute/assert com disciplina de
  pilha), luau_bait.{h,cpp} + baits/vm_warm.lua (aquecimento por cobertura de caminhos + medida de
  .text legivel antes/depois), fixtures no rcm_vmlua (load5 que exige env==0 e versao 0x0D; chunk 42).
- Medido: hv_compile emite blob de 41 B (0D0300000122010000010200038C0000) para 'return 42';
  bridge PASS com luau_load rax=0, tt_funcao=7, f_call -> tt=3 valor=42, pilha restaurada, 62 ms.
- Medido (premissa refutada): 3 calibracoes no MESMO processo -> .text legivel 27.185.152 -> 26.923.008 B
  e o candidato CallS DESAPARECE; aquecimento nao garante estabilidade, o bait sempre mede antes/depois.
- Rede: scenario UNSTABLE_NETWORK + waiter com teto; a prova de semantica migrou para offline (nao
  depende de rede/lugar/DataModel). Analise de MITM (.rbxl) e de fabricar DataModel na memoria no
  doc P1.17 com tabela de risco (TLS pinning NAO medido; factory de instancias do engine).
- verify-prod.sh: 60 checagens, 0 falhas.

## v3.5.40 — 2026-11-15 — Cache de layout da ABI (94 ms quente), cache de RVA em build real e resolvedor de luau_load

- production_optimizer: cache do layout da ABI (abi_cache.json) com VALIDACAO POR CLASSE medida no save

  (1 = ponteiro mapeado, 2 = inteiro pequeno, 3 = igualdade) - comparar valor nunca funciona porque

  CallS.func e' endereco de pilha por execucao; cache de RVA ganha build_version/base_address/

  luau_load_rva e regras de prologo+base; resolvedor de luau_load (loadstring -> CClosure -> call rel32).

- lua_executor: lx_execute_abi_cached (sonda dispensada quando o layout valida na struct viva).

- production_runner: blocos JSON luau_load_resolution, rva_cache_validation, abi_cache_validation.

- Medido no alvo de controle: frio abi_ms=78-94 e total=203 ms; quente abi_ms=0 e total=94 ms

  (< 100 ms pedido), com out='chunk retornou numero 1'.

- Medido na build 0.746 viva: cache de RVA GERADO numa calibracao real (297 ms, throw=0x26360E0,

  rawrun=0xC6F0, f_call=0x46D1E60) e REJEITADO na execucao seguinte (anchor=1 perfil=0 prologo=0):

  a calibracao estrutural NAO e' estavel entre execucoes (0x96D4D0/0x96DD70 vs 0x46D1E60/0xC6F0)

  porque o .text e' decifrado por pagina sob demanda (23,8-26,2% legivel).

- luau_load: resolvedor implementado; nao resolve sem gt (cliente em bootstrapping) e recusa quando o

  global loadstring e' closure Lua (nao CClosure). bytecode_available segue false ate validacao por

  execucao (exige VM viva com loadstring).

- verify-prod.sh: 56 checagens, 0 falhas.



## v3.5.39 — 2026-11-15 — Otimizador (cache de RVA/estado), cenarios de producao e telemetria



- Novos: production_optimizer.{h,cpp} (rva_cache.json + gt_cache.json re-validados por leitura),



  scenario_handler.{h,cpp} (DM_PRESENT/DM_ABSENT/UNKNOWN_BUILD/UNSTABLE_NETWORK + sonda de rede no log



  do cliente), telemetry_collector.{h,cpp} (performance/confiabilidade/diagnostico).



- production_runner: estagios rva_cache, state_cache, network_probe, network_wait; JSON com



  production_optimizer, scenario_handler e telemetry; exec_aborted.



- Medido (alvo de controle, mesmo processo): cache de estado -> gt_reconstruction_ms 16 -> 0,



  polls 1 -> 0, total 188 -> 157 ms (-16,5%) com a mesma saida do chunk; cache de outro processo



  rejeitado (pid 25184 vs 18048).



- Medido (fixtures do alvo): cache de RVA validado por AOB+perfil -> calibracao dispensada



  (calibration_ms=0, f_call_source=rva_cache); cache adulterado rejeitado (anchor=0, perfil=0).



- Medido: cenario DM_PRESENT / DM_ABSENT / UNKNOWN_BUILD; sonda de rede le o log real (432 linhas,



  0 erros na janela de 60 s -> estavel; 11 HttpTraceError no total, fora da janela).



- Pre-compilacao de snippets NAO implementada com motivo no JSON (falta a RVA de luau_load; 0x2691BD0



  refutado por dump) - digest da fonte publicado, bytecode_available=false.



- verify-prod.sh: 45 pass, 0 fail (3 SKIP sem cliente vivo).







## v3.5.38 — 2026-11-15 — Veredito do fingerprint decide o pipeline (VM_SEM_ANCORA -> ERROR_NO_ANCORA)




- state_fingerprinter: veredito ganha acao (abort) e um caso novo medido, VM_COM_ANCORA (estado valido




  E ancora presente -> segue); ordem OK -> VM_COM_ANCORA -> VM_SEM_ANCORA -> NO_VM -> GT_LAYOUT ->




  RECONSTRUCTION_ERROR.




- production_runner: mapeamento veredito -> erro e aborto ANTES de abrir o motor de chamada




  (VM_SEM_ANCORA -> ERROR_NO_ANCORA, NO_VM -> ERROR_NO_DM, GT_LAYOUT -> ERROR_GT_LAYOUT, senao




  ERROR_NO_VALID_GT); ancora primaria do fingerprint configuravel (fp_needle).




- Medido no alvo de controle: normal -> VM_COM_ANCORA abort=0 e SUCCESS com out='chunk retornou




  numero 1' (187-188 ms); com ancora sem TString -> VM_SEM_ANCORA abort=1, ERROR_NO_ANCORA,




  exec vazio, alvo vivo, nenhuma linha de lx (motor nem aberto).




- Corrigido no proprio teste: a checagem do aborto de seguranca usava RVA fixa (0x35E0) do candidato




  que sempre falha; agora le fault=0x... do log do alvo.




- verify-prod.sh: 35 pass, 0 fail (3 SKIP sem cliente vivo).









## v3.5.37 — 2026-11-15 — Cliente 0.747 vivo: VM no bootstrapping, tabela casando, aborto de segurança





- Medido no cliente vivo (Fishstrap version-4ea8e85481e34f46): findstate OK (lua_state=0x27B8A1D40D0,





  gt=0x27B87E70070, sc_validate lua_state=1 gt=1) -> a VM Lua existe SEM DataModel; a ancora de





  conteudo nao (977 bytes de "typeof", 8 layouts, 0 TStrings validos em 3,93 GB).





- Novo veredito de fingerprint VM_SEM_ANCORA (estado valido + sem ancora), ordem





  OK -> VM_SEM_ANCORA -> NO_VM -> GT_LAYOUT -> RECONSTRUCTION_ERROR.





- Corrigido: hash do caminho guardava o prefixo "version-" (tabela nunca casava; agora casa:





  tabela=0, fallback f_call=0x7FF7E2FDD6F0 com perfil CallS re-conferido e AOB de luaD_throw em





  0x266A470 casando = mesmo binario).





- Corrigido: atribuicao falsa de build (sem recurso de versao eu usava o nome do log do Roblox e o





  alvo de controle casava a tabela da 0.747). Agora version_trusted: versao so do modulo, hash so do





  caminho.





- Corrigido (seguranca): isolamento da ABI que nao valida a CallS aborta a chamada. Medido:





  exec_aborted=true, test_output vazio, alvo vivo (antes o executor chamava f_call mesmo assim).





- .text legivel: 27.897.856 B de 106.306.588 B (26,2%) nesta build; 35,6 MB na 0.746 -> a calibracao





  estrutural nao fecha e o pipeline usa a tabela (herdada e conferida, nao derivada).





- verify-prod.sh: 30 pass, 0 fail (3 SKIP: sem cliente vivo no momento do teste).











## v3.5.36 — 2026-11-15 — Resiliência ao bootstrapping: espera do DM, escopo restrito e fingerprint






- Novos: bootstrap_waiter.{h,cpp} (DM por cadeia do gt com chave game tt=8 + varredura de TObject






  validada por vtable na imagem; teto e ERROR_BOOTSTRAP_TIMEOUT) e state_fingerprinter.{h,cpp}






  (needle_hits, contagem por layout, valid_tstrings, segunda âncora; OK/NO_VM/GT_LAYOUT/






  RECONSTRUCTION_ERROR).






- gt_reconstructor: escopo RESTRICTED (±4 MB da âncora) com queda para GLOBAL; ms_anchor/ms_nav.






- production_runner: estágios bootstrap_wait -> gt_reconstruction -> state_fingerprint, erros






  ERROR_BOOTSTRAP_TIMEOUT/ERROR_NO_DM/ERROR_GT_LAYOUT, JSON com method/tempos/fingerprint.






- hv_dr: --dm-timeout, --dm-poll, --dm-budget.






- Medido no controle: bw poll 1 dm=1 via gt_chain_game_tt8 (15 ms), gt RESTRICTED 15 ms






  (anchor 15 / nav 0), run SUCCESS out='chunk retornou numero 1' 204-219 ms.






- Medido no cliente vivo em bootstrapping: 6 polls em 60.234 ms -> ERROR_BOOTSTRAP_TIMEOUT; fingerprint






  NO_VM (hits=965, valid_tstrings=0, 'print' 2018/0); alvo vivo, nada chamado.






- Refutado: heurística de TObject literal dava falso positivo (93.010 candidatos, 1 aceito,






  dm=1 num cliente SEM DataModel); com vtable na imagem: 27 casamentos, 0 validados. E escopo






  restrito não muda o teto de tempo: os 16 ms são da busca da âncora (nav = 0 ms).






- verify-prod.sh: 32 checagens, 0 falhas.













## v3.5.35 — 2026-11-15 — gt por âncora de conteúdo ("typeof"): cadeia medida; cliente sem DataModel falha fechado







- Novos: content_anchor_scanner.{h,cpp} (mede o layout do TString em 8 combinações em vez de assumir),







  gt_reconstructor.{h,cpp} (TString -> TValue de chave -> vetor de nós -> tabela global -> campo do







  lua_State), modos --gt/--resolve-state/--dump-str/--count-str no state_scanner.







- production_runner: estágio gt_reconstruction antes de lua_state, ERROR_NO_VALID_GT e JSON com







  gt_reconstruction + state_scanner; escapes de JSON corrigidos nos campos de texto.







- Medido no alvo de controle: TString "typeof" (layout data+0x18 len+0x14, medido) -> gt







  0x1BDBD040000 (node+0x28, lsizenode=2) -> lua_State 0x1BDBD041800 (gt em +0x78) em 16 ms e







  25.706.496 B varridos; prod-drive com state=0 termina SUCCESS com test_output do snippet.







- Cliente vivo 0.746: 994 ocorrências dos bytes "typeof", 8 layouts testados, 0 TStrings válidos,







  3.881.310.976 B varridos -> gt_reconstruction FAILED / ERROR_NO_VALID_GT. Causa no log do próprio







  cliente: "stepDataModelJob: No DM yet" (sem DataModel; rede bloqueada para o patch).







- Premissa refutada: varredura estrutural do gt como método principal dá 0 confirmações no cliente







  vivo (2.901.045 candidatos) e 19 no alvo de controle, onde o reconstrutor acha a tabela em 16 ms.







- verify-prod.sh: 27 checagens, 0 falhas.















## v3.5.34 — 2026-11-15 — Calibração dinâmica de RVA: âncoras estruturais (0.746 calibrada em 328 ms)








- Novos: rva_calibrator.{h,cpp} (luaD_throw por AOB de conteúdo; luaD_rawrunprotected por grafo de








  call com Pfunc constante; f_call como Pfunc único de perfil CallS), build_detector.{h,cpp}








  (versão/hash da build viva por recurso PE, caminho e log + tabela por build como fallback),








  modos --calibrate/--scan-offsets no state_scanner.








- production_runner: estágios build_detect e rva_calibration; resolve_f_call com 4 fontes








  (explícita -> calibrada -> tabela re-validada -> XREF/pfunc) e ERROR_NO_VALID_RVA; JSON com








  build_detection e rva_calibration completos.








- Medido no cliente vivo 0.746.0.55699 (version-f0ea5da9412f4e35): CALIBRATED, 3/3 âncoras,








  f_call=0x96D4D0, rawrun=0x96DD70, throw=0x26360E0, 313-328 ms; 16203 alvos de call analisados,








  173 com Pfunc constante, 1 com perfil CallS (sem ambiguidade).








- Premissa refutada com número: delta rawrun-throw = -30180208 na 0.746 contra -48 na 0.747; a RVA








  0x268D6F0 da 0.747 tem perfil CallS=0 nesta build e a AOB literal do Pfunc tem 0 ocorrências.








- Bloqueio seguinte medido: lua_State da 0.746 não é achado (3,36 GB varridos, 619764 candidatos








  F1 e 0 confirmados; com tolerância de offset 2901045 candidatos, 0 confirmados). Só 33,5% da








  .text é legível. Pipeline para em ERROR_NO_STATE com target_alive=true, sem chamar nada.








- verify-prod.sh: 22 checagens, 0 falhas (inclui a calibração no cliente vivo quando ele existe).

















## v3.5.33 — 2026-11-15 — ProductionRunner: ABI por sonda + execução numa passada (18/18 no controle)









- Novos: `production_runner.{h,cpp}` (abrir → validar VM → resolver f_call → isolar ABI → executar









  → JSON com estado parcial), `state_scanner.cpp` (lua_State sem RVA por build + AOB do Pfunc),









  `roblox/tool/verify-prod.sh` (18 checagens).









- `abi_fault_isolator` v2: `afi_isolate()` envenena/restaura um qword por vez na struct **semeada**,









  atribui offset por janela de RIP ou proveniência, confere o decode contra









  `ExceptionInformation[1]`, trata SIB e leitura/escrita, e marca `target_dead` preservando o laudo.









- Medido no controle: isolamento 78 ms (1 sonda, 1 offset), passada completa 172 ms, `L->top`









  idêntico, alvo vivo; derivação cega (regressão) 3 iterações / fills 0x18→0x28 / 141–172 ms;









  morte na 1ª sonda → `ERROR_TARGET_DIED` com `partial_state` e 0 offsets inventados.









- Bug pego pelo teste: proveniência repetia o primeiro offset com o mesmo veneno (fills=5 em 0x18,









  266 ms); corrigido pulando offset já preenchido.









- Cliente vivo (pid 22996) **não é a build calibrada** (0.746.0.7461267 / `version-f0ea5da9…`):









  RVA 0x268D6F0 desta build não classifica como f_call (`score=0`), AOB `48 8B 32 8B 5A 08` = 0









  ocorrências em 106.306.588 B, varredura estrutural 0 confirmados → `ERROR_NO_STATE` sem chamar nada.









- Desvios declarados: sem Capstone (hde64 + conferência por `info[1]`), sem `LoadLibrary`









  (detour em `PeekMessageW`), `nresults` nunca envenenado (entraria como `source: static`).



















## v3.5.16 — 2026-11-15 — DR interceptor (VEH in-process): controle PASS, cliente bloqueado por LoadLibraryA









- Novos: `dr_interceptor.cpp` (DLL+VEH, export `DrHandlerInitAt`), `dr_manager.cpp/.h` (arm/disarm









  por SetThreadContext), `hv_dr.cpp` (controlador), `drvictim.cpp` (controle), `build-hvdr.bat`,









  `build-dri2.bat`.









- Controle: `DR=PASS` — `rcx=0xA1A1A1A1`, `r8=0xC3C3`, `r9=0xD4D4`, `rdx`=buffer com `5A…`, alvo vivo,









  4/4 DRs desarmados, hit em 0 ms.









- Premissa refutada: `EXCEPTION_SINGLE_STEP` chega com `NumberParameters=0` — o DR vem de









  `ContextRecord->Dr6`, não de `ExceptionInformation`.









- Cliente: `LoadLibraryA` devolve NULL (`hmodule=0x0`) → sem VEH in-process; próximo passo é handler









  em código cru na página própria.



















## v3.5.15 — 2026-11-15 — hv_snoop: JSON válido (shm_name escapado) e `--abs` para VA absoluto









- `hv_snoop` escrevia `"shm_name": "Global\hv1_snoop"` com barra crua → JSON inválido (`Invalid









  \escape`), pego pela verificação ad-hoc. Agora escapa como o `hv_b1`.









- `--abs`: `--sites` passa a aceitar VA absoluto (permite espionar export de DLL de sistema sem









  rebase pelo módulo do alvo). Medido: `user32!PeekMessageW` = **7.936–11.324 hits/3 s**;









  `kernel32!GetTickCount64` recusado com 87 (página não protegivível).



















## v3.5.14 — 2026-11-15 — snoop: instrumento validado (1796 capturas) e hook inline no cliente refutado por proteção de página









- `callee_abi.py` v2: corrige leitura em `image_base+rva` (todo `head16` saía vazio) e passa a emitir









  RVA, VA, hexdump+ASCII dos 16 primeiros bytes, marcas de ABI por padrão de bytes e deref por arg.









- `hv_snoop.exe` (novo): hook espião pass-through (detour 103 B, trampolim com bytes roubados),









  captura rcx/rdx/r8/r9/rax/ret em seção compartilhada; self-test em `user32!PeekMessageW` = **1796









  capturas em 3 s**, alvo vivo, unhook 1/1.









- Medido nos 6 alvos do cliente (0x2664200/0x2665690/0x26A0350/0x43752B0/0x5FED7F0/0x26A9DB8):









  `VirtualProtectEx(RWX)` → **87**, `WriteProcessMemory` → **998** — código do cliente não é gravável









  nem protegivível de fora.









- `SetThreadContext` OK em **6/6** threads: caminho viável é breakpoint de hardware (`DR0..DR3`).



















## v3.5.13 — 2026-11-15 — LIVE-FLASH no cliente: primitiva validada com numero PREVISTO (load segue aberto)









- `hv_b1 --inject-flash --expect-arith`: alvo de aritmetica conhecida (`0x26904E0` = `lea rax,[rdx+rcx]`)









  com esperado calculado em runtime; cliente pid 25540 respondeu `0x1BAEA110` == esperado









  (`PREDICT_EQ`, cenario A, `FLASH=PASS`, exit 0, poll 15 ms, alvo vivo).









- `callee_abi.py`: censo de ABI dos callees de uma funcao viva (quais de rcx/rdx/r8/r9 sao









  derreferenciados) — usado para recusar chamada de assinatura desconhecida. Leitura alinhada a









  pagina: uma faixa que cruza pagina ilegivel voltava VAZIA inteira (medido: 0 B em `--len 0x600`).









- 16 xrefs a `OpcodeLookupTable` medidas; site de decode troca so' o byte baixo da palavra de 32 bits.



















## v3.5.12 — 2026-11-15 — correcao de JSON no flash (`null`, nao `null_0`) achada pela verificacao ad-hoc









- `hv_b1 --inject-flash` emitia `"eax_value": null_0` no caminho `have==0` (cenario C) — JSON









  invalido, so' visivel quando o resultado NAO chegava. Corrigido para `null`.









- Verificacao ad-hoc fora do repo: **21 PASS / 0 FAIL** (build dos 2 artefatos, `py_compile` das 3









  sondas, `bash -n` do runner, controle positivo/negativo, caminho `have==0`, `--poll-fast` ausente).



















## v3.5.11 — 2026-11-15 — P1.2b flash: instrumento calibrado + premissa de RVA refutada por dump (sem recomilar host/ui/dll)









- `hv_b1 --inject-flash` (detour unico em `user32!PeekMessageW`, 5 argumentos na ordem da ABI x64,









  EAX publicado em secao compartilhada `Global\hv1_result` via `NtMapViewOfSection`) e `--poll-fast`.









- Controle `flashvictim.exe`: 4/4 PASS (`eax=0`, `L=0xC0FFEE size=3514 env=0`), negativo `eax=0xFFFFFFFF`.









- Cliente pid 24856: **cenario C com causa medida** — detour entrou (`entry=0xDEADBEEF`), nao voltou,









  alvo morreu em 2750 ms; dump do crashpad: `0xC0000005` em RVA `0x2691C19`, `movzx r15d,[rdi]` com









  `rdi=[rdx+0x38]=0` -> `0x2691BD0` **nao** e' `luau_load` (le o 2o argumento como struct).









- `.text` em disco com entropia 8,0 (cifrado): analise estatica so' sobre a imagem viva.



















## v3.5.10 — 2026-11-15 — B1 fechado no cliente + mecanismo da morte do alvo (sem recomilar host/ui/dll)









- `hv_b1`: carimbo de entrada `0xDEADBEEF` (data+0x30) antes de qualquer logica, contador de









  dispatch (data+0x38), carimbo de saida `0xFEEDFACE` (data+0x40), monitor de vida/exit_code de 3 s









  e modo `--unhook <pid> --target <VA>`.









- Cliente pid 17856: **B1=PASS** — `wpm 16/16`, patch readback `sim`, `dispatch=3635` em 3 s,









  `sum=0x3333`, `ret=0x600D`, `magic=0xB1B1B1B1B1`, `alvo_vivo_apos_3000ms=sim`.









- Morte do alvo: pid 17856 morreu ~30-60 s DEPOIS, com os dois carimbos escritos e `busy=0` ->









  deteccao externa com latencia, nao falha no dispatch (tabela comparativa nas notas).









- B2 sem hook: `hv_exec` + `loadstring('return 1+1')` -> `ok=true val=2` (bytecode cru aceito no









  estado que o executor usa; qual `lua_State` segue nao medido).









- Build: host `6c1f33e8…43486f` / ui `07295a7e…c18af` / dll `a46c86d1…63bb3` (inalterados).



















## v3.5.9 — 2026-11-15 — B1: prova de escrita/execucao in-process (probe novo, sem recompilar os 3 binarios)









- `roblox/tool/probes/hv_b1.cpp` + build em `build-probe.bat`: sonda pagina-a-pagina, WPM/RPM









  16 B com readback, stub que SOMA operandos (`0x1111+0x2222`, retorno `0x600D`) e retirada de









  patch com contador de reentrancia.









- Medido: controle `victim.exe` **B1=PASS** (soma `0x3333`, ret `0x600D`, magic `0xB1B1B1B1B1`);









  cliente pid 19588 **escrita PASS** (`wpm err=0 16/16`, readback `sim`, 4/4 paginas legiveis) e









  **execucao FAIL** (magic `0x0`) — o cliente morreu nessa corrida (pid novo `17856`).









- `hv_status` ficou obsoleto (`pid=19588`); executor nao re-resolve pid.









- Build: host `6c1f33e8…43486f` / ui `07295a7e…c18af` / dll `a46c86d1…63bb3` (inalterados).









- Evidencia: `roblox/docs/B1-EVIDENCIA-2026-11-15.md`.



















## v3.5.8 — 2026-11-15 — P1.2b: canario de escopo de AUX + A/B de encoder (host recompilado)









- `rbx_compiler.cpp`: `compile_source_variant()` com 4 variantes (raw / W palavra inteira / O so









  opcode / a so AUX = controle negativo) e censo `inst_words`/`aux_words` por `Luau::getOpLength`.









- CLI do host: `--emit-bytecode <f> --enc raw|w|o|a --out <dst>` e `--run-bc <f>`.









- `roblox/tool/canary/canary_aux.luau` + `roblox/tool/gen_canary.py`: 14 checagens; medido 3514 B,









  286 palavras de instrucao, 21 AUX, W altera 307 bytes (286+21), 0 sem inverso, `decode(W)==raw`;









  sombra `cru -> CANARY_OK`, `a -> CANARY_DIFF` (AUX corrompido **nao** falha no load), `W cru ->









  0x80000003`.









- `roblox/tool/probes/probe_aux_scope.py`: leitura pagina-a-pagina do loader com codigo de erro









  (medido 1024/1024 B em `luaVM_load` e `loadsafe`, 0 paginas com erro).









- `verify-all`: novo check do canario; total 17 -> **18**.









- Refutado: "ret != 0 discrimina escopo" (o `luau_load` nao valida AUX) e "LOADK carrega AUX"









  (`getOpLength(LOADK) == 1`).









- Build: host `6c1f33e8…43486f` / ui `07295a7e…c18af` (hash identico ao binario em uso) /









  mo-client.dll `a46c86d1…63bb3` (inalterado).









- Risco aberto: o escopo de AUX **do cliente** segue nao medido; instrumento e predicao prontos









  (`roblox/docs/TASKSPEC-003-P1.2b.md`, §B1/B2). `compile_source_client()` sem chamador.



















## v3.5.7 — 2026-11-15 — P1.2a: lei de encoding materializada no caminho de compilacao









- `rbx_bytecode_enc.h` (gerado por `gen_bytecode_enc.py`): tabelas `kOpLookup`/`kOpDecode` (sha256









  do par `7ff2d7f1…c4b70`) + `RBX_ENC_WORD`.









- `rbx_compiler.cpp`: `RbxEncoder : Luau::BytecodeEncoder` e `compile_source_client()` (blob









  codificado) separado de `compile_source()` (blob cru da nossa VM); `__declspec(noinline)` na lei.









- `--selftest`: 88 pass / 0 fail (83 Luau + 5 encoder: lei 256/256, round-trip com AUX, tamanho,









  identidade materializada, mutacao k=1).









- Build: host `e76e1fae…b7ab` / ui `07295a7e…18af` / mo-client.dll `a46c86d1…6bb3`.









- Risco aberto: assimetria AUX (o teste decodifica todas as palavras; se o decoder do cliente tocar









  so' posicoes de instrucao, AUX corrompe) — MUST-MEASURE em P1.2b.



















## v3.5.6 — recover_client so' lanca o cliente com `--launch` explicito (sem compilacao)









## v3.5.5 — recover_client.py + RECOVER-CLIENT.md versionados, guarda de 1 instancia (sem compilacao)









## v3.5.4 — gate do verify-all reentrante (temp por pid), lock de .obj/.exe vira SKIP (sem compilacao)









## v3.5.3 — verify-all distingue precondicao de ambiente (SKIP) de regressao (FAIL) (sem compilacao)









## v3.5.2 — findstate elege a lua_State pelas globais do engine, nao so' pelo threadCount (sem compilacao)









## v3.5.1 — correcao: lei de encoding derivada e provada (`D[L[(op*227)&0xFF]]==op`, 227 unico k)









## v3.5.0 — P1.1: lua_State do cliente por leitura, 5/5 testes independentes



















Todas as versoes v3.5.2..v3.5.6 tem binarios identicos aos da v3.5.1









(`8877ea20…c210` / `f2d36fa4…0a94` / `a46c86d1…6bb3`).

## v1.23 — 2026-11-18

- **Premissa refutada**: o "Rip truncado" do v1.18..v1.21 nao era monitor de integridade — era
  CONTEXT malformado (CONTEXT_CONTROL com Rsp/SegCs/SegSs/EFlags zerados). Com CONTEXT integral o
  Rip de 64 bits entra e volta exato no cliente (medido: 0x7FFDB9C91084, match=1, cliente vivo).
- **Win32k (spec A)**: NtUserMessageCall por syscall direto (ssn 0x1007, win32u.dll) implementado e
  medido — 5/5 STATUS_SUCCESS, 0/5 entregas, 0/5 execucoes, com controle positivo SendMessage 1/1.
- **Resolver de exports (spec B)**: PEB_LDR walk + .edata, validado contra GetProcAddress
  (eq=1 dobrado). Present NAO e' export de d3d11/dxgi (metodo de vtable): controle positivo
  D3D11CreateDevice resolve no mesmo binario.
- **Execucao remota**: stub de 56 B por CONTEXT integral executou no cliente (tid 20416).
- **Bloqueio real medido**: LoadLibrary de DLL sem assinatura = ERROR_INVALID_IMAGE_HASH (577);
  DLL assinada carrega e aparece no PEB (113 -> 115). Proximo passo: mapeamento manual do PE.
- **Gate**: nova bancada v123_bench.sh (19 checks) no verify-compat (55 pass / 0 fail); Event Forcer
  deterministico; QPC de emissao corrigido (delta_ms 0.000 -> 0.070).
