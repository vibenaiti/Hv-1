# HV-2 v1.64 — Etapa 5: CIRCUITO NO CLIENTE REAL (roundtrip de propriedade, runtime nocrt, instrumento de dm)

Base: v1.63 / commit 963940f (lab vm-only: runtime Luau nocrt executando no cliente).

## Numeros desta release (medidos no cliente pid 11256, place 70436455086277)

- **Propriedade `name` = roundtrip COMPLETO pela API do DataModel**: probe le Massachusetz_pt -> hv_mem_write
  (4D->4E em 0x23B850A0880, verified, backup `11256-23B850A0880-93075078`) -> **probe le Nassachusetz_pt**
  -> hv_mem_undo (restored+verified) -> **probe volta a Massachusetz_pt**.
- **CFrame/posicao**: HRP->prim->OFF_PRIM_POS lido e conferido (X=0x42CC13C6=102.0388, Y=6.9583, Z=-7.9872);
  write de X+2 = **ERROR_POS_WRITE_MISMATCH nomeado** (o fisico do jogo reescreve o CFrame em sub-ms; o
  instrumento recusa falso-positivo e devolve undo_token). `snap --parts` = **4 parts** com pos/rot corretas.
- Layout validado no vivo: char+0x60 = parent (= Workspace 0x23BA43C90D0), char+0x68 = std::string do Name.
  Offsets registrados: OFF_INST_NAME=0x68, OFF_INST_PARENT=0x60, OFF_PRIM_POS=0xD4, OFF_PART_PRIM=0x178,
  OFF_HUM_WALKSPEED=0x1C8, OFF_PLAYERS_LOCAL=0x118. Ledger: F5_NAME_BUF_PLAYER=0x23B850A0880 (live).
- Runtime nocrt (lab, fix16): corpus 21 scripts -> **12 RUNS / 9 PCALL_ERR / 0 morto / 0 INJECT_FALHOU**
  (baseline host-VM v1.58 da mesma lista: 11/22 RUNS). No cliente: script de 17 KB ex-MORREU roda inteiro
  (pcall_ret=0, prints=24), cliente vivo, 0 dump.
- needle: 2,59 GB @ 476 MB/s, 281 copias do nome (reread_ok); telemetria 20 474 eventos; 140 backups no ledger.

## Correcoes de instrumento (causa medida, nao suposta)

1. `hv2ctl dm_cheap()` (hv2ctl_ops.cpp): fallback `rbx::datamodel()` (cache -> cadeia fixa -> ancorado com prova
   de conteudo). Cada tool roda em um processo novo: o cache in-process nascia vazio e `hv_snap --parts`,
   `hv_players` e `hv_dm` respondiam vazio com cliente vivo. `hv_dm` agora responde em ~650 ms.
2. `cmd_snap --parts`: "Players" e' filho do DATAMODEL (services), nao do Workspace — o snap voltou a 4 parts.
3. Documentado: `hv_read` (CR3-walk) falha em pagina paged-out; probe/snap/restore (ReadProcessMemory) alcancam.
4. `hv_batch` recusa `hv_mem_write` ("tool nao permitida em lote") — mutacao sempre por chamada propria.

## Proximo passo (nomeado)

- PROPRIEDADES restantes (size/text/visible) com o mesmo metodo (tabela do fonte + validacao no vivo + oraculo).
- Runtime: corpus sem PCALL_ERR de ambiente (bridge do jogo) e release do executor no cliente.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | d2580e853ee281ad91766766291098beff28b12fa95b07854b5ac1f88ff5ec78 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | aa7636ad19cbee67be42734333ab188926c753af75b2dc4a972e87a9e312e135 |
| bridge_target.exe | e0d117377602066721f3149922b3124142dea2ba9b6e59a88307a951a90a0e58 |

medido em 2026-11-22T17:37:46.171Z · HEAD aed5c9c · tree limpa · versao 1.64
