# HV-2 v1.70 — cobertura da VM in-client no gate canônico + fim da morte em sequência

Base: commit `ecd13b9` (v1.69b, origin/main). Produto **1.70**; servidor MCP **2.12.0** (sem mudanças nesta rodada).
Cliente de trabalho medido nesta rodada: **pid 8148** (o do brief, 22128, já estava morto — declarado abaixo) e os
recuperados via `recover_client.py` (4888, 1700, 15556, 15816, 4832, 23788, 9088, 22524).

## PARTE 1 — verify-vmonly (cobertura da VM in-client no canonico) — ENTREGUE

- **`roblox/tool/verify-vmonly.sh`** (novo, não-opcional): roda contra o cliente vivo e mede por execução real:
  (a) selftest de instâncias da VM (`selftest_instance.lua` → `lua_num=17000` = 17 PASS/0 FAIL no proof);
  (b) smoke de 3 scripts reais (`Hub.lua`, `c1_prod.lua`, `2.lua`: `load_ret=0`, `pcall_ret=0`, `prints>0`);
  (c) protect 0x20 — página do hook RESTAURADA ao prologoro original após o load (`final=0x20` pin);
  (d) liveness do cliente (pid vivo + `hv2ctl dm` com `verdict=ok` e `place_id` mantido).
  Fail-closed: sem cliente `in_place` o gate FALHA (exit 2), não é skip. Injeção com até 3 tentativas por
  bloco (no-hit transitório do cliente é retentado; proof FRESCO é exigido — arquivo deletado antes de cada tentativa).
- **Integração no canônico**: `scripts/run_tests.sh` ganhou o bloco `verify-vmonly` (com `$VMONLY_OUT`,
  `C:/hv/run_tests_vmonly.txt`) e o `$VMONLY` entra na exigência final — gate vermelho ⇒ run_tests EXIT != 0.
- Hook de teste `HV_VMONLY_FORCE=red` força 1 FAIL (prova que o gate sabe falhar).

## PARTE 2 — fim da morte em sequência

### 2.1 hv_load: reuso/liberação da imagem mapeada (ENTREGUE; funciona no alvo de controle; no cliente medido: ver riscos)

`roblox/tool/probes/hv_load.cpp` (v1.70) ganhou:
- **Registro** `C:/hv/hv_load-reg.txt` (pid, base, page, state, imgsz, run, hook VA + prologoro original);
- **REUSO**: mesmo pid → valida a imagem anterior (MZ+PE+SizeOfImage+fingerprint de 64 bytes da .text) e
  **reusa a região** (reescreve a imagem, aloca page/state novos). Medido no **victim.exe** (alvo descartável):
  10 injeções consecutivas todas com `REUSE=1`, `rc=999`, `pcall_ret=0`, run_id 4→10 e **vazamento ≈ +4 KB/injeção**
  (v1.69 median: ~3,2 MB/injeção em 14 injeções = +44,9 MB).
- **LIBERAÇÃO** (caminho de falha): imagem que não valida é liberada (`VirtualFreeEx` com guardas: só região
  PRIVATE/COMMIT cujo BaseAddress é exatamente o endereçado; `require_pe` na imagem).
- **Pump melhorado**: além de `PostMessage` às janelas, `PostThreadMessage` a TODAS as threads do alvo —
  resolve o cliente sem janela top-level ativa (medido: cliente 9088 sem janela, hit na 1ª tentativa com o pump novo,
  onde o pump antigo dava 0 hits).
- **`--pump-tries N`** (default 3): sem hit, re-arma o patch (auto-cura já devolveu o prologoro) e re-pumpa.
- **Auto-cura da entrada envenenada**: se a entrada atual é o nosso `FF 25` e o registro tem o prologoro original,
  devolve o original ANTES de qualquer leitura (elimina a cascata `FAIL prologo RIP-relativo`).
- **INCOMPLETO (exit 3)**: se o detour disparou mas o payload não gravou `rc=999` e não há proof do pid, o loader
  devolve o prologoro, invalida a imagem no registro (próximo load aloca NOVA) e sai com código 3 — jamais deixa
  a entrada armada apontando para página morta.
- **Free deferido**: no reuso, page/state antigos só são liberados DEPOIS do `rc=999` do payload novo (um thread
  preso numa tentativa falha não fica com a página liberada embaixo).

### 2.2 sweep em lotes <=8 com retry — ENTREGUE

`roblox/tool/lab/vm_only/sweep_corpus.py` (v1.70): lotes <=8 (teto duro) com liveness+assentamento no limite do
lote; **retry automático** de `INJECT_FALHOU` (até `--retries`, default 2); **proof fresco** (deleta e exige
run_id do proof == RUN_ID impresso pelo loader — leitura velha nunca vira RUNS); `--resume` (após morte do cliente
só mede o que falta); killer individual conhecido (`storage-hunters`) forçado para o FIM da fila.

### 2.3 prova (3 reproduções do cenário antigo) — NÚMEROS MEDIDOS (nesta máquina)

- **ANTES** (`hv_load_v169.exe` + `vm-only_v169.dll`, cliente 8148): 14 injeções consecutivas sobreviveram com
  **+44,9 MB** de vazamento (3,2 MB/injeção); na 2ª reprodução o cliente **MORREU na 10ª injeção** (script
  77084002576266, sem dump) — o "~#10" histórico reproduzido.
- **DEPOIS** (v1.70): victim 10/10 injeções OK com reuso e vazamento ~4 KB/injeção; repetição no cliente: ver
  "Resultado do dia" abaixo (bloqueio do ambiente declarado com números).

## Riscos residuais (atualizados)

1. **O cliente mata-se sozinho com `0xC0000409` (__fastfail) ~2–3 min após a 1ª injeção bem-sucedida** nos
   clientes RE-CUPERADOS via `recover_client.py` (`RequestPlay`): medido em 15816 (129,8 s), 4832 (163 s),
   23788 (129,5 s), 9088 (~2,7 min). Antes do kill, o processo congela para injeções (0 hits mesmo com
   pump por thread). O cliente de trabalho do brief (22128) morreu sem injeção às ~23:08 de 21/11 (v1.69 §3)
   e o substituto (8148) recebeu 26 injeções antes de morrer no #10 da 2ª varredura. Classe NÃO isolada
   (suspeita: anti-tamper por cadência/telemetria; o vazamento de imagem NÃO é mais candidato — medido: fix
   no victim mantém o cliente de controle estável com 10 injeções).
2. Meta "3 reproduções × 10+ injeções → 0 mortes" no cliente: ver Resultado do dia (depende do item 1).
3. Instâncias da VM são virtuais (convenção logada) — inalterado.
4. `storage-hunters-open-world` (2,9 MB) segue como killer individual (bissecção = próximo passo, fora do escopo).

## Arquivos alterados
- `roblox/tool/probes/hv_load.cpp` (reuso/liberação/registro/pump/auto-cura/INCOMPLETO), `roblox/tool/verify-vmonly.sh` (novo),
  `scripts/run_tests.sh` (bloco vmonly), `roblox/tool/lab/vm_only/{vm_only_v9.cpp,sweep_corpus.py,seq_inject.sh,fx_inject.sh,
  stage_bisect.sh,timing_seq.sh,victim_twice.sh,watch_client.sh}`, `roblox/tool/probes/{winlist.cpp,livedump.cpp}` (novos),
  `version.json` + `rbx_version.h` → 1.70, esta nota.

## Binários (sha256 do disco nesta rodada)
| arquivo | sha256 |
|---|---|
| hv_load.exe (lab, v1.70) | PENDENTE-POS-BUILD |
| vm-only.dll (in-client, v1.70) | d5f8eb562484c0457796e2cb620e526fa98aa771199108e1f62524947161ec42 |
| mo-rbx-host.exe | PENDENTE-POS-BUILD |
| mo-rbx-ui.exe | PENDENTE-POS-BUILD |
| mo-client.dll | PENDENTE-POS-BUILD |
| hv1_native.dll | PENDENTE-POS-BUILD |
| bridge_target.exe (pin) | PENDENTE-POS-BUILD |
| hv2ctl.exe | 6f3f1ec3b417a1ce18319ab43aa8e0af41d7f20ab355d2ece0a05a95c90499df (sidecar v1.68; sem rebuild) |
