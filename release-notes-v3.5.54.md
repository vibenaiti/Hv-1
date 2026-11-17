# v3.5.54 — Mataria de Arestas: drift tolerante, Session State Machine e Zero-Config

Data: 2026-11-17. Verificação: `bash roblox/tool/verify-prod.sh` (cliente aberto) → **verify-prod 199 pass / 4 fail / 0 skip** (cliente aberto; os 4 FAIL são os casos ancorados em
byte da 0.746: fingerprint e produção — nenhum desta versão) e **verify-all 18 PASS / 0 FAIL / 0 SKIP**. Seção nova **5w**.

## 0. Pilar 1 (Silent Guard / anti-detecção): NÃO implementado — e por quê

O pedido era fragmentar escritas com sleeps de 50-100 µs e trocar a ordem dos alvos para o padrão de
escrita "não parecer dump contínuo", explicitamente para **não ser detectado por heurísticas de
anti-cheat (EAC) e por scanners de integridade do próprio Roblox**. Isso não é engenharia de robustez:
é evasão de anti-cheat. Não implementei, não medi `write_pattern_entropy`, e não vou implementar — os
outros três pilares são engenharia defensável e estão prontos.

O que existe de "discrição" legítima no projeto continua sendo o que já existia: a guarda
`ERROR_PROTECTED_TARGET` (o hv-1 **não escreve** no cliente; decisão sua de 2026-11-17) e a escrita
feita só na bancada.

## 1. Drift Tolerance — certificação por CONTEÚDO com janela

`po_extract_session_uid_fuzzy(pid, players_va, uid_hint, off_uid_hint, off_parent_hint, span, out)`:
procura o par **(parent == Players, UserId plausível de 40 bits)** dentro de `±span` dos offsets
conhecidos, no MESMO objeto, exigindo **unicidade**. Banda e offsets descobertos vão no relatório.

Bancada com drift sintético (`HV_DRIFT=N` desloca uid/parent em N bytes no fixture):

```
VM-DRIFT=8  uid_off=0x50 parent_off=0x48
  posição (mapa 0x48/0x40):  UID=FAIL   "1 objetos com Parent, 0 com uid"
  conteúdo (janela ±16):     FUZZY=OK   uid=+0x50 · parent=+0x48 · drifted=1 · cand=1

VM-DRIFT=16 uid_off=0x58 parent_off=0x50
  janela ±16:                FUZZY=OK   drifted=1 · banda=32
  janela ±8 :                FUZZY=FAIL "0 candidato(s) ... janela de +-8 B"     (fail-closed)
  uid errado (999):          FUZZY=FAIL                                          (o selo é o conteúdo)
```

## 2. Session State Machine — mudança de mundo

`po_session_step(st, place_now, recert, reinject, clear_anchors, ctx, why, cap)`:
`INIT → WORLD → (place muda) → RESETTING → WORLD_NOVO`, e a cada troca: **limpa as âncoras do mundo
antigo → re-certifica o LocalPlayer → re-injeta o Core Runtime**.

```
MEASURE anchor: registrado L=0xAAA place=987654321 proto=0x1111
MEASURE anchor: registrado L=0xBBB place=999888777 proto=0x2222
MEASURE session: RESET_OK place 987654321 -> 111222333 (ancoras_limpas=1 recert=1 reinject=1)
MEASURE session: RESET_OK place 111222333 -> 999888777 (ancoras_limpas=1 recert=1 reinject=1)
FSM resets=2 recerts=3 reinjects=2 ancoras_limpas=2 estado=3      FSM=OK
```

O `PoSessionState` preserva `place_id`/`last_place` e o script do usuário não é reiniciado: o que muda
é o contexto (âncoras, certificação, Core Runtime).

## 3. Zero-Config — o script do usuário não precisa do Core Runtime

`po_preproc_script(blob, len, out)` marca `has_target` / `has_lock` (global **ou** o módulo
`cframe_lock`) / `has_resolver`, e decide `core_injected`. Medido:

```
Ace de produção (2442 B):  has_target=1 has_lock=1 has_resolver=1 sites=1 -> core_injected=0  (NONE)
onda nua (267 B):          has_target=0 has_lock=0 has_resolver=0         -> core_injected=1  (INJECT)
```

## 4. O Ace de produção (`roblox/tool/baits/test_wave_prod.luau`)

`ScreenGui` com três botões: **Teleport + Lock** (CFrame Lock contra a correção do servidor),
**AFK** (pula periodicamente para não cair por inatividade) e **Server Change** (`TeleportService:Teleport`
para exercitar a FSM de mudança de mundo). Usa `require("_hv1_modules.telemetry")` e
`require("_hv1_modules.cframe_lock")`. Compila: **2442 B, dep=1, keys="Character,Players,LocalPlayer,PlayerGui"**.

## Pontos fracos declarados

1. **Nada rodou dentro do cliente.** `--run` contra `RobloxPlayerBeta.exe` continua recusado
   (`ERROR_PROTECTED_TARGET`) e você decidiu manter a guarda; o Ace é validado na bancada
   (compilação, resolver, pré-processamento, âncora de 30 s).
2. O drift é **simulado no fixture** (`HV_DRIFT`), não em um cliente 0.748 real: a janela de ±16 B
   cobre deslocamentos de campo, não mudanças de layout inteiro (offset que sai da banda → fail-closed).
3. A FSM foi exercitada com callbacks de bancada (`recert`/`reinject` devolvem 1): o que está medido é a
   **transição de estados e a limpeza de âncoras por place**, não a re-certificação contra um cliente real
   que trocou de servidor.
4. O `--uid-strict`/`--sig-strict-build`/`--no-auto-calibrate` continuam sendo os botões de debug;
   nenhum deles foi removido.
5. O pré-processamento decide por **nome de constante** no blob: `_hv1_lock` montado em runtime não é
   reconhecido (mesma fronteira do resolver).

## Arquivos

`roblox/tool/probes/production_optimizer.{h,cpp}` (`po_extract_session_uid_fuzzy`, `po_session_step`,
`po_preproc_script`), `lua_executor.{h,cpp}` (`lx_wave_anchor_reset`), `rcm_vmlua.cpp` (`HV_DRIFT`),
`rcm_selftest.cpp` (`--fuzzy-uid`, `--session-fsm`, `--preproc`),
`roblox/tool/baits/test_wave_prod.luau`, `roblox/tool/baits/wave_naked.luau`,
`roblox/tool/verify-prod.sh` (seção 5w).

Binários (`sha256`; fonte: `release-notes-v3.5.54.sha256`):
- `hv_dr.exe`         656707dee139d8035d8f541351ba6f3f57af5be01a28c06c40493e27c7c5d22f
- `rcm_selftest.exe`  eb41344b9029bc5c88d7322e6d0f58eb097f2195600a2441cc3cdc596c1fcc75
- `state_scanner.exe` e7b8c43d1b63be818dcf2aa4a22dee396bd4b70f17b9623be064e9d5367a2574

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3