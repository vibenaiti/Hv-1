# OPERATIONS.md — hv-1 em produção (guia do usuário final)

Versão do documento: v3.5.51 · válido para `hv_dr.exe` / `rcm_selftest.exe` desta árvore.
Todos os números deste guia foram **medidos** (build 0.747.0.377 / hash `4ea8e85481e34f46`,
e a bancada `rcm_selftest.exe`); onde algo depende de alvo vivo, está dito.

---

## 1. Dia 1 — primeira execução (zero configuração)

```
1. Abra o cliente Roblox e entre no jogo (o DataModel só existe dentro de um place).
2. Rode o loader:      hv_dr.exe <pid> --run <script.luau> --module RobloxPlayerBeta.exe \
                               --state <L> --load-rva <R_load> --f-call-rva <R_fcall> --uid <SEU_UID>
3. Leia o JSON de saída (--out <arquivo>): status, signature_source, auto_calibrated,
   player_certified, player_uid_memory, stress_test_result.
```

O que acontece sozinho, na ordem:

| # | Etapa | O que o sistema faz | Onde ver no JSON |
|---|---|---|---|
| 1 | Detecção de build | lê a versão do **recurso do próprio módulo** (não do nome do log) | `RUN sig: build=...` |
| 2 | Mapa de assinaturas | procura a build em `build_signatures.json` | `signature_source` = `map`/`flags` |
| 3 | **Auto-calibração** | build fora do mapa → deriva `throw` → `rawrun` → `f_call` (AOB + xref) | `auto_calibrated`, `auto_calibration` |
| 4 | **Persistência** | grava a entrada nova no `build_signatures.json` (sem flag) | `signature_persisted` |
| 5 | place_id | lê do DM pelo offset do mapa (`+0x388` na 0.747) | `place_id`, `signature_build` |
| 6 | uid | certifica o LocalPlayer e lê o UserId **da memória**; `--uid` é só hint | `player_uid_memory`, `uid_mismatch` |
| 7 | Execução | `luau_load` + `f_call`, com `DENY_NO_PLAYER` se o script depende de jogador e não certificou | `status`, `ret_num` |

Medido (bancada, v3.5.51): auto-calibração que **falha** sai nomeada, não silenciosa —

```
exit=5
RUN auto-calib: build 0.747.0.7471481 nao esta no mapa -> derivacao=FAIL erro=ERROR_DERIVE_INCOMPLETE
RUN auto-calib: throw=0x0(hits=5) rawrun=0x0(hits=0 delta=0) f_call=0x0(aob_hits=0 xref=0) scanned=2.7MB mapa=DIVERGE
RUN=REFUSED ERROR_UNKNOWN_BUILD (build ...: auto-calibracao falhou: ERROR_DERIVE_INCOMPLETE)
```

E a persistência (entrada nova no mapa, reload imediato) —

```
SIGAPPEND r=1 n_antes=3 entrada atualizada/nova (C:/hv/sig_persist.json)
SIGAPPEND n_depois=4 entrada=HIT throw=0x111 rawrun=0x222 f_call=0x333
SIGAPPEND=OK      (JSON revalidado: 4 builds; 0.746 preservada com off_uid/off_parent = null)
```

---

## 2. Triagem de erros (o que significa e o que fazer)

| Código / aviso | Significado | Ação recomendada |
|---|---|---|
| `ERROR_UNKNOWN_BUILD` (exit 5) | a build do cliente não está no mapa **e** a auto-calibração falhou | o cliente foi atualizado: veja `auto_calibration` no JSON (diz qual etapa falhou). Se `hits=0` nas AOBs, os padrões mudaram — atualize as AOBs; se `ERROR_DELTA_MISMATCH`, o rawrun saiu de `throw-0x30`; se `ERROR_FCALL_AMBIGUOUS`, mais de um Pfunc casou no xref |
| `ERROR_INCOMPLETE_SIGNATURE` | a build está no mapa mas o campo necessário é `null` (ex.: 0.746 sem `off_uid`) | meça o campo nessa build (`--dm-va`/`--find-player`) e regrave a entrada |
| `DENY_NO_PLAYER` / `ERROR_NO_PLAYER` (exit 4) | script com `dep≠0` e LocalPlayer **não** certificado | entre no jogo (o LocalPlayer só existe em place), confira `player_vectors_seen`/`player_search_attempts` no JSON, e se o `--uid` está certo (ou deixe a memória corrigir) |
| `WARNING_UID_MISMATCH` | o `--uid` divergiu do UserId lido no LocalPlayer | **nada a fazer**: a memória venceu (`player_uid_memory` é o valor usado). Corrija seu script de chamada se quiser silêncio |
| `ERROR_DELTA_MISMATCH` | o rawrun derivado não está a `-0x30` do throw | build nova com layout diferente: derive e confira antes de confiar; o valor antigo é recusado de propósito |
| `ERROR_FCALL_AMBIGUOUS` | mais de uma função casou como Pfunc do `luaD_rawrunprotected` | não use o RVAs: refine o xref (o de `--derive-vm`) e regrave o mapa |
| `ERROR_PROTECTED_TARGET` (exit 3) | tentou `--run` contra o cliente real (alvo protegido por desenho) | **decisão de 2026-11-17: a guarda é mantida** — o `hv-1` não escreve no cliente; o `test_wave.luau` é validado na bancada (compilação 1822 B, 2 módulos resolvidos, âncora de 30 s) e não em jogo. Mudar isso é decisão explícita do dono do alvo (risco anti-cheat/ToS) |
| `DENY_TIMEOUT` / `ERROR_CENSUS_TIMEOUT` | o censo não provou identidade dentro do orçamento | veja `applied_timeout_ms` (2000 ms com place_id na memória, 5000 ms sem) e `census_attempts` |
| `DENY_LOCALPLAYER_UNVERIFIED` | o censo achou o LocalPlayer mas a identidade estava incompleta | é o degrau abaixo do GO: sem `--no-player-dep` o script não roda |
| `stress_test_result=REBOOT_FAIL` | o cenário de reboot não fechou (PID mudou mas não certificou) | reabra o jogo; se persistir, colete `player_*` do JSON |

---

## 3. Contra-medidas (depurar calibração)

| Flag | Para que serve | Efeito medido |
|---|---|---|
| `--uid-strict` | proíbe a memória de corrigir o `--uid` | volta ao regime antigo: hint errado → `DENY_NO_PLAYER` |
| `--sig-strict-build` | usa a versão detectada mesmo quando ela **não** veio do recurso do módulo (bancada) | permite exercitar `ERROR_UNKNOWN_BUILD`/auto-calibração em alvo de teste |
| `--no-auto-calibrate` | desliga a auto-calibração | build fora do mapa → `ERROR_UNKNOWN_BUILD` imediato, sem varredura de 70 MB |
| `--signatures <path>` | aponta outro mapa | útil para testar sem tocar o mapa de produção |
| `--update-signatures` | força derivar + gravar mesmo com a build já no mapa | atualiza RVAs após um patch do cliente |
| `--derive-vm <pid> <module> <mapa>` (rcm_selftest) | **só diagnostica**: deriva e compara com o mapa | `mapa=IGUAL`/`DIVERGE` sem executar nada |
| `--stress-test <pid_antigo>` | marca a execução como cenário de reboot | grava `stress_test_result` = `REBOOT_OK`/`REBOOT_FAIL` |

Regra de ouro: **`--update-signatures` nunca é obrigatório no Dia 1** — o fluxo normal grava sozinho.
Ele existe para forçar a re-derivação quando você *sabe* que o cliente mudou.

---

## 4. Stress test (medido)

| Cenário | Execução | Resultado |
|---|---|---|
| Reboot (PID muda) | victim `17496` → morto → victim `24092` | `stress_test_result=REBOOT_OK`, `stress_prev_pid=17496`, `player_certified=true`, `place_id=987654321`, `ret_num=42` |
| Alias de build | mapa com `0.747.0.7471481` (nome de log) e `0.747.0.377` (recurso) | os dois resolvem para o mesmo hash `4ea8e85481e34f46`; `signature_hash` vem preenchido |
| Derivação ao vivo | cliente 0.747.0.377 | `throw=0x266A470(hits=1) rawrun=0x266A440(hits=1 delta=-48) f_call=0x268D6F0(aob_hits=3 xref=1) mapa=IGUAL` |

O cenário de reboot prova o essencial: nada do contexto fica preso ao PID antigo — a certificação do
LocalPlayer e a leitura do `place_id` são refeitas no processo novo.

---

## 5. Histórico de operações (últimos 10 JSONs desta máquina)

Gerado automaticamente a partir dos arquivos de saída em `C:/hv/*.json` (mais recentes primeiro):

| arquivo | status | erro | gate | place_id | player_certified | uid_mismatch | stress | auto_cal |
|---|---|---|---|---|---|---|---|---|
| `stress2.json` | SUCCESS | - | DENY_LOCALPLAYER_UNVERIFIED | 987654321 | True | False | REBOOT_OK | False |
| `stress1.json` | SUCCESS | - | DENY_LOCALPLAYER_UNVERIFIED | 987654321 | True | False | REBOOT_OK | False |
| `d1_autocal.json` | REFUSED | ERROR_UNKNOWN_BUILD | DENY_UNKNOWN_BUILD | 0 | - | - | - | - |
| `vmw.json` | SUCCESS | - | DENY_LOCALPLAYER_UNVERIFIED | 987654321 | True | True | - | - |
| `unk.json` | REFUSED | ERROR_UNKNOWN_BUILD | DENY_UNKNOWN_BUILD | 0 | - | - | - | - |

Reproduza com:

```bash
python -c "import json,glob,os;[print(f) for f in sorted(glob.glob('C:/hv/*.json'),key=os.path.getmtime)[-10:]]"
```

---

## 6. Checklist de "Dia 1" (ambiente pronto)

- [ ] Cliente aberto **dentro de um place** (`placeid` > 0 no log mais recente).
- [ ] `build_signatures.json` presente e legível (3 entradas na 0.747: `.377`, alias `.7471481`, `0.746`).
- [ ] `rcm_selftest.exe --builds build_signatures.json` → `n=3` e a entrada da sua build com `throw/rawrun/f_call` preenchidos.
- [ ] `rcm_selftest.exe --derive-vm <pid> RobloxPlayerBeta.exe build_signatures.json` → `DERIVE=OK` e `mapa=IGUAL`.
- [ ] `rcm_selftest.exe --session-uid <pid> <players_va> <uid_do_log>` → `UID=OK` e `mismatch=0`.
- [ ] Suíte: `bash roblox/tool/verify-prod.sh` → 0 `FAIL` (os 4 casos de fingerprint da 0.746 só passam no cliente 0.746).
- [ ] `bash scripts/run_tests.sh` verde (verify-prod + verify-all, exit 0).
- [ ] `--uid` da linha de comando conferido com `player_uid_memory` do JSON (se divergir, a memória vence e isso é normal).

---

## 7. Pontos fracos conhecidos (declarados)

1. Se a build mudar **e** as três AOBs mudarem, a auto-calibração falha e o sistema recusa (`ERROR_UNKNOWN_BUILD`) — é o comportamento seguro, mas significa "sem execução" até alguém medir as AOBs novas.
2. As entradas `null` do mapa (ex.: 0.746) exigem medição nova; o sistema nunca inventa offset.
3. A auto-calibração custa uma varredura de ~70-75 MB (≈10-20 s) por build nova; com o mapa quente, custo zero.
4. O alias `0.747.0.7471481` é um nome de log, não um hash: se o log do cliente mudar de formato, o alias deixa de casar (o recurso do módulo continua sendo a fonte primária).
5. Os 4 casos de *fingerprint* da suíte são da 0.746: no cliente 0.747 eles falham por desenho até serem re-medidos.

---

## 8. Nota de versão (v3.5.53): UserId maior que 2^32

O `po_extract_session_uid` recusava UserIds acima de `0xFFFFFFFF` (sanity check meu, errado). O UserId
real de 2026-11-17 é **4960247074 = 0x1_27A_75D22** — maior que 2^32. Medido no cliente: antes
`1 objetos com Parent, 0 com uid` (UID=FAIL); depois do limite de 40 bits: `uid_mem=4960247074`,
`UID=OK`, e com `--uid 999` → `mismatch=1` + `WARNING_UID_MISMATCH` (memória vence). Se um dia aparecer
`player_certified=false` com `player_vectors_seen=1`, confira primeiro se o objeto do jogador já está
populado (durante o join, com RSS ~2,1 GB, o uid ainda é 0; com o jogo carregado, ~3,0 GB, ele aparece).

---

## 9. Signature Drift (auto-healing de offsets)

O hv-1 **compara o mapa com o cliente vivo por conteúdo** antes de confiar nos offsets: procura o
placeId/nº de filhos no DM e o par (UserId, Parent) no LocalPlayer dentro de uma janela de **±64 B** do
offset do mapa. Se algo mudou, o relatório traz o delta exato e o loader grava um **overlay local**
(`C:/hv/signature_overlay.json`) — o `build_signatures.json` de origem **não é alterado**.

Medido no cliente 0.748.0.10422:

```
# mapa em sincronia
MEASURE drift: sem drift (campos=3 com drift=0 falharam=0 | d_place=0 d_children=0 d_uid=0 d_parent=0 max=0)
DRIFT=NODRIFT

# mapa com +8 B artificial em placeId/uid/parent
MEASURE drift: WARNING_SIGNATURE_DRIFT campos=3 com drift=2 falharam=0 | d_place=-8 d_children=0 d_uid=-8 d_parent=-8 max=8
MEASURE drift: overlay salvo em C:/hv/signature_overlay.json (deltas place=-8 children=0 uid=-8 parent=-8)
MEASURE drift: overlay aplicado para 0.748.0.10422 (place=0x388 uid=0xB8)
DRIFT overlay off_place=0x388 off_uid=0xB8 -> recert=1
DRIFT=CALIBRATED
```

Como ler: `d_* = -8` significa que o campo real está **8 bytes antes** do que o mapa diz. `-999` = o
campo não foi encontrado na janela (o detector **não inventa** delta: reporta falha e não mexe naquele
campo). `drift=2` = dois campos divergiram (place e uid/parent).

O que fazer quando aparecer `WARNING_SIGNATURE_DRIFT`:
1. o overlay já foi aplicado e a certificação refeita — se o JSON de saída mostrar
   `player_certified=true`, **nada a fazer**;
2. se `DRIFT=FAIL`, meça com `--fuzzy-uid <pid> <players_va> <uid> <off_uid> <off_parent> 64` e atualize o
   mapa com `--update-signatures`;
3. nunca edite o mapa "no olho": o detector só grava delta de campo **achado por conteúdo**.

## 10. Manual Acceptance Test (Jitter)

O jitter de frame do cliente **não** é medido pelo loader (isso exigiria escrever no processo do jogo, e o
hv-1 recusa `--run` contra o cliente). Ele é um teste de aceite **manual**, com o FPS que o próprio script
mostra:

1. Abra o Roblox num lugar vazio (Baseplate) e deixe carregar por completo.
2. Registre o **FPS baseline** — o HUD do wave (`FPS: -- | drift: --`) mostra o valor em tempo real; espere
   estabilizar (ex.: 120 FPS).
3. Rode `hv_dr <pid> --run roblox/tool/baits/test_wave_resilient.luau ...` (na bancada autorizada; veja a
   guarda `ERROR_PROTECTED_TARGET` na seção 2).
4. Aperte **Stress: 100 teleports/1s** e observe o HUD.
5. Critério de aceite: o FPS mínimo (`min` no HUD) **não cai abaixo de 90% do baseline** (120 → 108).
6. O HUD também mostra `drift:` (o `_hv1_drift_status` publicado pelo loader) e `corr:` (correções do
   servidor contadas pelo CFrame Lock).

Snippet que já está no Ace (`test_wave_resilient.luau`):

```lua
local frames, fps_t0 = 0, os.clock()
local fps, fps_min = 0, 1e9
local function atualizar_hud()
    hud.Text = string.format("FPS: %d (min %d) | drift: %s | corr: %d",
        fps, (fps_min == 1e9 and fps or fps_min),
        tostring(_G._hv1_drift_status or "sem-drift"), lock.server_correction_count)
end
-- no laço principal:
frames = frames + 1
local dt = os.clock() - fps_t0
if dt >= 1.0 then
    fps = math.floor(frames / dt)
    if fps < fps_min then fps_min = fps end
    frames, fps_t0 = 0, os.clock()
    atualizar_hud()
end
```

Referência medida do lado que **pode** ser medido (escrita alinhada a página, 10 KB na bancada):

```
page-aligned:  chunks=3 head=0    misaligned=0 line_cross=0 faults=3  (1 fault por página nova)
+100 B (head): chunks=3 head=3996 misaligned=0 line_cross=2 faults=0  (borda parcial = 2, o resto alinhado)
```

Interpretação: `faults=3` para 10 KB = exatamente as 3 páginas tocadas (mínimo possível); `line_cross=0`
quando o bloco começa em fronteira de página significa que nenhum chunk começa/termina no meio de uma cache
line de 64 B (sem false sharing nas bordas).

## 11. Primitivas forenses do hv2ctl e tools do MCP (v1.46)

Regra de ouro: **comece por `hv2ctl smap`** e so' publique numero de sessao cujo `sid` confere.

```
hv2ctl smap                                    # base, build, sid, dm, regioes, threads (~30 ms)
hv2ctl dm                                      # DataModel minimo (sem varredura de 199 s)
hv2ctl protmap --free --min-mb 64              # mapa por (State,Type,Protect)
hv2ctl needle <qword|hex|texto> --type qword|hex|str --max 64 [--max-bytes B] [--tick ms]
hv2ctl chain 0xVA +0x18 +0x10 [+0x78:u32]      # hops com protect/type/hex por salto
hv2ctl valid tstring|classname|proto|luatable|lua_state 0xVA --plant
hv2ctl ts 0xVA                                 # = valid tstring (com --plant)
hv2ctl offsets check OFF_TS_PTR,OFF_DM_SCRCTX  # live|dead + evidencia
hv2ctl offsets record OFF_X=0x7FF7...          # grava em C:\hv\hv-offsets.jsonl
hv2ctl threads --max 400 --stack-words 256     # CONTEXT_FULL + contraprova err=998
hv2ctl tick --ms 2000                          # bait de CFrame (cliente em tick)
hv2ctl snap [--file X] [--parts]               # mapa de regioes ou CFrame dos Parts
hv2ctl diff --file X                           # new_rx_regions (0 = criterio D4), gone, protect_changes
hv2ctl restore --file X [--dry]                # confere nome/classe/primitive antes de escrever
hv2ctl canon [--status]                        # canonico detached: pid + log + progresso + suite_exit
```

Exit code nomeado em todas: `0=ok`, `3=sem_premissa` (o dado nao existe *nesta* sessao — e' resposta,
nao falha), `4=falso_positivo` (hit que nao re-le igual), `5=instrumento_invalido` (sem controle positivo).

No MCP as mesmas primitivas sao as tools `hv_smap hv_dm hv_needle hv_chain hv_valid hv_ts hv_offsets
hv_threads hv_protmap hv_tick hv_snap hv_diff hv_restore`, mais `hv_batch` (ate 32 comandos por chamada,
com `budget_ms`), `hv_canon` e `hv_probes` (`aob_info`, `aob_dm`, `aob_scan`, `aob_strings`, `client_ready`,
`d2_l80`, `d4_ext_verify`). Saida acima de 48 KiB nao volta no contexto: vem `{truncated, bytes, log}`.

Verificacao do proprio MCP:

```
node roblox/mcp/mcptest.js              # lista as tools (45)
node roblox/mcp/mcptest.js hv_smap '{}' # uma tool
node roblox/mcp/mcpsuite.js             # bateria de 15 chamadas numa conexao
```
