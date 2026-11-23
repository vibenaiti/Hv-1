# HV-2 v1.68 — contrato de execução íntegro + higiene do hook + surface de jogo na VM in-client

Base: v1.67 / commit `b34eb6c`. Produto **1.68**; servidor MCP **2.12.0** (manifesto 32 módulos; deploy ok).
Cliente medido: pid 22128, place 70436455086277 (mmo2), build `pe-4F25C703-154566656`, sem painel.

## Parte 0 — contrato de execução (harness stdio contra o servidor DEPLOYADO)

| # | antes (medido) | depois (medido) |
|---|---|---|
| 0.1 executor offline | `hv_exec` topo `verdict:"ok", exit:0`; falha escondida em `queued.ok=false` (ms=2947) | **`ok:false / exit:1 / verdict:"executor_offline"`** no topo, com erro nomeado + `destrava`; `hv_status` consistente (`ok:false`) |
| 0.2 va não-hex | `'dm'` virava `0xD` silencioso → `ERROR_READ_FISICA` | **`VA_INVALIDO`** com `va_token` + motivo (hv2ctl, hv_mem, hv_read); leitura real segue ok (`dm=0x19D636F7AC0`, hex `304BAE46F77F0000`, cr3_walk) |
| 0.3 allowlist do lote | só descoberta pelo erro | allowlist no **schema** do hv_batch + erro com `permitidas:28 / proibidas:9` no corpo |
| 0.4 skill | v1.67 defasada (18/18, sem exec, mem_* "visível") | skill **v1.68** (exec/executor/executor_offline, VA_INVALIDO, 22/22, allowlist, mem_* verbose-only); `release-notes-v1.67.md` criada |
| 0.5 gatilho do hook | `'roblox'` solto → FULL 8 493 chars | `'roblox'` solto → **0 chars**; mensagem hv → 8 493 chars (log `hv1_skill_hook.jsonl`) |

## Parte 1 — higiene/estabilidade in-client

- **1.1** `hv_load --prot-after`: restaura a proteção da página do hook com **pin 0x20 (PAGE_EXECUTE_READ)** —
  medido `protect anterior=0x40 -> final=0x20 (pin 0x20)`; **vq_probe independente: protect=0x20**.
  Sem a flag, o comportamento histórico (página gravável para o regime MinHook) fica intacto.
- **1.2** estabilidade sem painel: **5/5 corridas** `rc=0 / load_ret=0 / pcall_ret=0 / lua_num=7` (8,8 s cada);
  janela de **300 s**: vivo, **0 dump** (antes/depois), entry restaurado. Log `C:/hv/hv2out/v168_window.log`.

## Parte 2 — surface de jogo na VM in-client (vm-only)

Implementado em `vm_only_v9.cpp` (+ `shims.cpp` reconstruído e `build_vm_only.sh`; build reprodutível):

- `game`: `HttpGet/HttpGetAsync` **real via WinINet** resolvido lazy (`GetModuleHandle+GetProcAddress`;
  sem import estático e sem LoadLibrary — alvo sem wininet devolve `""` + `[gap]`, fail-closed);
  `GameId/PlaceId/JobId` **sintéticos, logados** (VM standalone, sem canal para o jogo).
- `game:GetService/FindService` + `workspace` = stub por serviço com `[gap]` logado (ghost encadeável);
  `task` mínimo; **`loadstring`/`load`** (luau_compile→luau_load, convenção `nil, err`);
  Color3/Vector2/Vector3/UDim/UDim2 sintéticos.
- Prova no cliente: `[HttpGet] status=200 bytes=13 "Hello World!"` (rede real DE DENTRO do cliente).
- **Corpus 21 scripts: 12 → 14 RUNS / 7 PCALL_ERR / 0 MORTO / 0 INJECT_FALHOU** (fix16: 12/9).
  Flips: `Hub.lua` (GameId) e `c1_prod.lua`. Os 4 hubs de HttpGet + `grow-a-chicken` + `storage-hunters`
  avançaram de **"linha 1: index nil"** para **"loadstring:756: index nil 'Parent'"** — a parede agora é a
  infraestrutura de instância/UI (`Instance.new`/CoreGui), **declarada e NÃO implementada** nesta rodada.
- **Meta ≥16/21 NÃO atingida: 14/21 (honesto).** Surface = convenção local mínima; NÃO é a VM do
  cliente (rota P do PLANO-V4 segue o norte para compat total).

## Gates

- `hv_selftest` (selftest168.json/log): **ok=true**, wall 80 868 ms, negativos **79/79**;
  stage1 15/15, stage2 17/17, stage3 19/19, stage4 19/19, **stage5 22/22**
  (19 + `va_invalido_nao_coage`, `exec_offline_fail_closed`, `batch_allowlist_listada` — todos OK;
  caso da skill agora reporta `miss_art_roblox=0c`).
- `verify-mcp` / `verify-all` / `scripts/run_tests.sh`: rodada canônica final —
  log `C:/hv/hv2out/run_tests168.log` (números replicados na nota após o run, como na v1.66).

## Binários (sha256 do disco depois do build desta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 46a4cf2c08f299de7d50426191d07f035ce2de3350989def24a1b410244da066 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 59cd4a1b0fd49e1aa6df2c93123aafe398e4e1a570ec4be17575d949cdd76629 |
| bridge_target.exe (pin) | 00036d5a06fae76fbf7fc21444bdb22f391c88a381e0e6dafb75c1b674fdfc51 |
| hv_load.exe (lab) | c13f3f1b449071cf287a0ae9ca3aaac836cfecf2d22e0249ed2381c7ec7253fb |
| hv_mem.exe (lab) | 6b71089372edfc7fd75f5b148cb9d67bad7153279235f65c6f8924b3f6a94067 |
| vm-only.dll (in-client) | d7a57f96402f962c20bcaee6ea4b6cd77fe4e4e6d23b7e93114abfc1b289662c |


Nota pós-build (rodada canônica): `mo-rbx-host.exe` e `hv1_native.dll` embutem `RBX_EXECUTOR_VERSION`
(1.68) — o bump muda o hash deles; ambos os rebuilds são determinísticos (`/Brepro`, reconferido com
build-host/build-native). O pin do `bridge_target.exe` é pós-run (não determinístico por desenho).

`hv2ctl.exe` desta entrega: `C:/hv/hv2out/hv2ctl-v1.68.sha256` (6f3f1ec3…).

## Arquivos alterados (principais)
- `roblox/mcp/server.js` — exec family fail-closed; allowlist do lote no schema+erro (2.12.0).
- `roblox/mcp/selftest.js` — 3 casos stage5 novos + caso da skill com `roblox` solto = 0.
- `roblox/mcp/skills/hv2mcp-basics.md` (v1.68), `hv1_skill_hook.py` (gatilho).
- `roblox/src/hv2ctl.cpp`, `roblox/tool/probes/hv_mem.cpp` — guarda `VA_INVALIDO`.
- `roblox/tool/probes/hv_load.cpp` — `--prot-after` (pin 0x20, verify por readback).
- `roblox/tool/lab/vm_only/` — `vm_only_v9.cpp` (surface), `shims.cpp` (novo), `build_vm_only.sh` (novo),
  `sweep_corpus.py` (novo), `stability_window.py` (novo), `ucrt_extra.def` (completo).
- `version.json`/`rbx_version.h` → 1.68; `release-notes-v1.67.md` + esta nota.

## Riscos residuais (atualizados)
1. Corpus 14/21; a parede dos 7 restantes é o grafo de instâncias/UI (in-process por natureza).
2. Surface sintética (GetService/GameId) é convenção local logada — NÃO a VM do cliente.
3. vm-only exige `wininet.dll` no alvo para HttpGet real (cliente tem; outro alvo → gap fail-closed).
4. Subagentes não executam `pre_llm_call` (hook da skill) — segue de pé.
5. `hv_client` join manual (403 sem ticket) — segue de pé.
6. verify-mcp/verify-all dependem do cliente vivo na rodada final.
