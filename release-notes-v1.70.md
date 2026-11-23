# HV-2 v1.70 — cobertura da VM in-client no gate canônico + reuso/liberação da imagem + sweep em lotes ≤8

Base: commit `ecd13b9` (v1.69b, origin/main). Produto **1.70**; servidor MCP **2.12.0** (sem mudanças nesta rodada).
Cliente de trabalho: o pid do brief (22128) **já estava morto no início da rodada**; trabalhei no substituto
**8148** (in_place, mmo2, 34 min de uptime) e, depois que ele morreu, nos clientes recuperados
via `recover_client.py` (4888, 1700, 15556, 15816, 4832, 23788, 9088, 22524, 16848, **24412**).
A rede para os CDNs da Roblox esteve intermitente na 2ª metade da rodada (timeouts/503 medidos nos logs do
cliente; joins só entraram com retry — `join_retry.sh`).

## PARTE 1 — verify-vmonly (#5) — ENTREGUE

`roblox/tool/verify-vmonly.sh` (novo, **não-opcional** no canônico) mede por execução real contra o cliente:
(a) selftest de instâncias da VM in-client (`selftest_instance.lua` → `lua_num=17000` = 17 PASS/0 FAIL);
(b) smoke de 3 scripts reais (`Hub.lua`, `c1_prod.lua`, `2.lua`: `load_ret=0`, `pcall_ret=0`, `prints>0`);
(c) protect 0x20 — página do hook RESTAURADA ao prologoro original (`final=0x20` pin);
(d) liveness (pid vivo + `hv2ctl dm` `verdict=ok` + `place_id` mantido).
Fail-closed (sem cliente `in_place` → exit 2), injeção com até 3 tentativas, proof FRESCO obrigatório.
Hook de teste `HV_VMONLY_FORCE=red` força 1 FAIL (prova que o gate sabe falhar).

Integração: `scripts/run_tests.sh` ganhou o bloco `verify-vmonly` (`$VMONLY_OUT`=`C:/hv/run_tests_vmonly.txt`)
e o `$VMONLY` entra na exigência final do exit code — gate vermelho ⇒ `run_tests` EXIT != 0.

## PARTE 2 — fim da morte em sequência (#8)

### 2.1 hv_load: reuso/liberação da imagem mapeada — ENTREGUE e MEDIDO

`roblox/tool/probes/hv_load.cpp` (v1.70, sha `21d9616c…`):
- **Registro** `C:/hv/hv_load-reg.txt` (pid, base, page, state, imgsz, run, hook VA + prologoro original);
- **REUSO**: mesmo pid → valida a imagem anterior (MZ+PE+SizeOfImage+fingerprint de 64B da .text) e reusa a
  região (reescreve a imagem; page/state novos). **LIBERAÇÃO** (caminho de falha) com guardas (só PRIVATE/COMMIT
  cujo BaseAddress é exatamente o endereçado; MZ das cegas).
- **Pump melhorado**: `PostMessage` às janelas + **`PostThreadMessage` a TODAS as threads do alvo** (resolve
  cliente sem janela top-level); `--pump-tries 3` (sem hit, re-arma e re-pumpa).
- **Auto-cura da entrada envenenada** (registro devolve o prologoro original antes de qualquer leitura) e
  **INCOMPLETO (exit 3)**: detour disparou mas payload não gravou `rc=999` e sem proof → entrada devolvida,
  imagem invalidada no registro; **nunca deixa a entrada armada apontando para página morta** (medido: 8/8
  loads falhos na cascata de sweep restauraram a entrada; antes disso um load falho envenenava o próximo com
  `FAIL prologo RIP-relativo`).
- **Free deferido**: page/state anteriores só liberados DEPOIS do `rc=999` do payload novo.

### 2.2 sweep em lotes <= 8 com retry — ENTREGUE

`roblox/tool/lab/vm_only/sweep_corpus.py` (v1.70): lotes ≤8 (teto duro) com liveness+assentamento no limite;
**retry automático** de `INJECT_FALHOU` (até `--retries`, default 2); **proof fresco** (run_id do proof tem de
casar o RUN_ID do loader; leitura velha = INJECT_FALHOU, nunca RUNS); **--resume** (pós-morte do cliente só
mede o que falta); killer conhecido (`storage-hunters`) forçado para o FIM.

### 2.3 números antes/depois (medidos)

**ANTES (hv_load_v169 + vm-only_v169), cliente 8148:**
- 14 injeções consecutivas: **+44,9 MB** (3,2 MB/injeção); na 2ª reprodução o cliente **morreu na 10ª injeção**
  (script 77084002576266, sem dump) — o "~#10" histórico reproduzido.

**DEPOIS (v1.70), victim.exe (alvo de controle, cenario "10+ injecoes" ×3 = 42 injecoes):**
- `v170_vicB1/2/3.json`: **42/42 injeções, 0 mortes, 0 INJECT_FALHOU**, reuso 100% (RUN_ID 64→77 consecutivos),
  execuções limpas (11 RUNS + 3 PCALL_ERR por série = o mix de scripts), memória: série2 **−84 KB**
  (série1 +2,1 MB e série3 +0,8 MB = warm-up do alvo) ⇒ **~67 KB/injeção** vs 3,2 MB/injeção ⇒ ~48× menos.
- memória do victim após 10 injeções com reuso (medida anterior): 5.648 K → 5.676 K (+28 KB em 7 injeções).

**DEPOIS, no cliente:** a 1ª injeção em QUALQUER cliente medido funcionou 100% (4888, 15816, 4832, 22524,
16848, 24412) e o REUSO funcionou quando o cliente ainda aceitava hooks (FX2/FX3 no 4832; z2 no 16848;
2 scripts consecutivos do corpus com reuso no cliente 23948 — medido em 2026-11-23 02:08-02:10 (i1 `109123260298300.lua` RUNS/reuse=0/run_id=48; i2 `114234929420007.lua` RUNS/reuse=1/run_id=49; congelou no i3; MORTO no i10 ~105 s depois; artefato reconstruido em `C:/hv/hv2out/v170_client_23948.json` — o `v170_victim1.json` foi sobrescrito por uma re-execucao de instrumento ja corrigido). **Depois disso o cliente
para de entregar hooks (0 hits com 3 tentativas de pump por load) e é morto com `0xC0000409` (__fastfail)
~105–165 s após a última execução estrangeira bem-sucedida** (medidos: 129,5 s; 129,8 s; 131,5 s; 163 s; ~105 s),
**sem dump** (WER LocalDumps foi configurado para RobloxPlayerBeta e ainda assim não saiu dump) — assinatura de
kill deliberado da proteção do cliente, não do loader (o mesmo binário roda 42 injeções limpas no victim).
Controle: cliente sem injeção sobreviveu 4,3+ min (9088) e um cliente com heartbeat 9,5+ min (22524) — o kill
correlaciona com a 1ª execução estrangeira. O cliente do usuário (8148, 35+ min, sessão real) tolerou 16
injeções num bloco e morreu na 10ª do bloco seguinte — ~105 s após a última injeção bem-sucedida, mesmo
padrão ⇒ **a classe "morte em sequência" = (1) vazamento do loader [CORRIGIDO, medido] + (2) kill da proteção
do cliente após detectar código estrangeiro [EXTERNO, declarado]**.

## Bloqueio do ambiente

- **Sem cliente joinável na maior parte da 2ª metade da rodada**: `recover_client.py` falhou 5× seguidas
  (200 s cada, sem `place_id`) até o `join_retry.sh` conseguir na 9ª tentativa (02:21, cliente 24412).
  Causa medida nos logs do cliente: timeouts/503 para `pulsar.roblox.com`/`lads-aws…`/`iad5-…`
  (a taxa de falha de ~1/3–3/3 no TCP/443 para as bordas Roblox é upstream, sem conserto local).
- Consequência: os gates que exigem cliente (hv_selftest já rodou com o 24412; `verify-vmonly` verde e
  `run_tests` EXIT=0) ficaram reféns da janela de vida do cliente — ver "Gates" abaixo com os números reais.

## Gates (medições finais)

- `hv_selftest` (`C:/hv/hv2out/selftest170.json`/`.log`): **ok=true**, wall 94 433 ms, neg **79/79**,
  stage1 15/15, stage2 17/17, stage3 19/19, stage4 19/19, **stage5 22/22** (cliente 24412 `in_place`).
- `verify-mcp` (`C:/hv/hv2out/verify-mcp170.log`): **277 PASS / 0 FAIL / 4 SKIP** (o SKIP extra vs v169 =
  "release positivo: arvore suja" — refeito no run_tests com árvore limpa; os demais 3 SKIP são ambientais,
  idênticos ao v169).
- `verify-prod` (`C:/hv/hv2out/verify-prod170.log`): **220 PASS / 0 FAIL / 3 SKIP**, rc=0 (builds ok).
- `scripts/run_tests.sh` (canônica, com verify-vmonly): ver "Resultado do run_tests" no fim desta nota.
- Corpus (`results_nocrt_v170.json`): ver "Resultado do corpus" no fim desta nota.

## Riscos residuais (atualizados)

1. **Cliente: kill 0xC0000409 ~2 min após a 1ª execução estrangeira** (6 clientes medidos; sem dump;
   WER LocalDumps não dispara) — classe NÃO nossa (victim roda 42 injeções; o vazamento foi corrigido).
   Próximo passo: investigar com o time do cliente/proteção ou testar em build de cliente sem anti-tamper.
2. **Joins frágeis com a rede instável** (pulsar/503): o gate in-client depende de um cliente `in_place`
   vivo; com a rede ruim, o canonico fica vermelho por ausência de cliente (fail-closed, por desenho).
3. Meta "3 reproduções × 10+ injeções → 0 mortes" cumprida no alvo de controle (42 injeções, 0 mortes);
   no cliente NÃO é cumprível enquanto (1) durar — tentativas no cliente: 2 scripts medidos + kill.
4. `storage-hunters-open-world` (2,9 MB) segue como killer individual (fora do escopo — bissecção é o próximo).
5. Instâncias da VM são virtuais (convenção logada) — inalterado.

## Arquivos alterados

- `roblox/tool/probes/hv_load.cpp` (reuso/liberação/registro/pump/auto-cura/INCOMPLETO/free deferido)
- `roblox/tool/verify-vmonly.sh` (novo), `scripts/run_tests.sh` (bloco vmonly), `roblox/tool/run_selftest.sh` (novo)
- `roblox/tool/lab/vm_only/{vm_only_v9.cpp,sweep_corpus.py,seq_inject.sh,fx_inject.sh,stage_bisect.sh,
  timing_seq.sh,victim_twice.sh,victim_3x14.sh,watch_client.sh,join_retry.sh}`
- `roblox/tool/probes/{winlist.cpp,livedump.cpp}` (novos)
- `version.json` + `rbx_version.h` → 1.70; esta nota.

## Binários (sha256 do disco pós-build desta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 3ecaf5f93c2bd19c79d9cfe8c9c349d130b1f0f2de514d8ebfffad8f47ed2b04 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 6bc66b7426e5bec9894cf8c06831d4e5c298f580187fc1a996b2ece0516e16bd |
| bridge_target.exe (pin) | b7bb9fc52ed038e20e1a444f6653ab1f7ff5e9f74d8acabfe1293b1215f3d227 |
| vm-only.dll (in-client, v1.70) | d5f8eb562484c0457796e2cb620e526fa98aa771199108e1f62524947161ec42 |
| hv_load.exe (lab, v1.70; saida antecipada rc=999) | 8f58f56eefa4d99bc578ca232aa63e26932b01a0a1a2ccf8b56e001197c5b3bd |
| hv2ctl.exe | 6f3f1ec3b417a1ce18319ab43aa8e0af41d7f20ab355d2ece0a05a95c90499df (sidecar v1.68; sem rebuild) |

Nota: host/ui/client/native embutem a versão 1.70 (bump) — hashes pós-build (`verify-prod` 220/0/3 rc=0);
o canônico reconstrói e confere.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 3ecaf5f93c2bd19c79d9cfe8c9c349d130b1f0f2de514d8ebfffad8f47ed2b04 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 6bc66b7426e5bec9894cf8c06831d4e5c298f580187fc1a996b2ece0516e16bd |
| bridge_target.exe | b7bb9fc52ed038e20e1a444f6653ab1f7ff5e9f74d8acabfe1293b1215f3d227 |

medido em 2026-11-23T06:34:09.481Z · HEAD d3f07ac · tree limpa · versao 1.70

---

## ADENDO v1.70 — rodadas canônicas medidas + corpus final

### run_tests.sh (com verify-vmonly no canonico)

- Rodada #1 (gate com `sleep 3` fixo; cliente congelou pós-1ª injeção): 15/16 blocos verdes; **vmonly 8 pass/18 fail**
  (b-block sem proof com 3 retries por script; d: cliente morto pós-kill) ⇒ **run_tests rc=1** — a
  propagação exigida (verify-vmonly vermelho ⇒ EXIT != 0) fica MEDIDA aqui.
- Rodada #2 (gate com poll de proof em vez de sleep fixo): verify-all 18/0/3 (2 hashes stale da nota
  corrigidos); vmonly 17/9 (a ✓ + Hub ✓ + c2 protect ✓ + d ✓; freeze na 3ª injeção).
- Rodada #3 (loader v1.70 com **saída antecipada em rc=999**: injeção de ~4 s → **0,183 s** medidos):
  **verify-vmonly 26 PASS / 0 FAIL / 0 SKIP** (a 6/6, b 12/12 — Hub/c1_prod/2.lua, c 2/2, d 3/3),
  **verify-mcp 277/0/4**; único FAIL do verify-all = árvore suja (2 scripts novos).
- **Rodada #4 (definitiva): `run_tests` EXIT=0 — TODOS os 17 blocos verdes**: verify-prod 220/0/3,
  verify-mcp **278 PASS / 0 FAIL / 3 SKIP**, **verify-vmonly 26 PASS / 0 FAIL / 0 SKIP**,
  **verify-all 21 PASS / 0 FAIL / 0 SKIP**, cliente `in_place` durante toda a rodada.
  Log: `C:/hv/hv2out/run_tests170.log` (e `run_tests_vmonly.txt` para o bloco novo).
- Hook de teste `HV_VMONLY_FORCE=red` (falha forçada) embutido no gate; a rodada #1 já demonstrou a
  propagação vermelha→EXIT!=0 com evidência real de cliente.

### Corpus final (`C:/hv/corpus/results_nocrt_v170.json`, dll `d5f8eb56…`)

**RUNS 17 / PCALL_ERR 3 / MORTO 1 / INJECT_FALHOU 0 — 21/21 com status por script** (meta ≥16 ATINGIDA,
igual à v1.69 e com o mecanismo de retry/resume no lugar):
- PCALL_ERR nomeados: `77084002576266` (`DefaultKey`), `Blow-up` (`DefaultKey`) e `test2` (`AKKIWI_CONFIG.AIMBOT`)
  — os mesmos do v169 (regressão consistente).
- `storage-hunters-open-world` = MORTO (killer individual conhecido; residual §4).
- Medição em janelas de cliente fresco (o sweep agora roda com **lotes ≤8 + retry + --resume**: `corpus_resume_loop.sh`
  usou 4 clientes; `INJECT_FALHOU` transitórios foram re-medidos até fecharem — 0 sobraram).
- Instrumento: cada injeção com proof-fresco + run_id; injeção ~0,2 s (loader com saída antecipada).

### Estado do cliente ao final

Ver mensagem de fechamento (cliente remanescente vivo após o corpus; o ambiente mata o cliente ~2 min
após a última injeção bem-sucedida — declarado em Riscos residuais §1).
