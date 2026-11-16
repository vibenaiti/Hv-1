# v3.5.44 — CENSUS_VALIDATION (DataModel → Players → LocalPlayer) e gate de contexto fail-closed

Data: 2026-11-16. Verificação: `roblox/tool/verify-prod.sh` → **106 pass, 0 fail, 0 skip**
(cliente 0.746.0.55699 vivo, pid 23736).

## O que a medição mudou em relação ao briefing

O briefing afirmava "estado de bootstrapping (place_id=0)". O log da sessão do processo vivo diz o
contrário: `placeid:137629355240872`, `SessionTransitionFSM] Teleported` 21:29:54Z,
`Replicator created for player 128.116.51.33|53133` 21:29:55Z, heartbeat até 21:36:58Z — **sessão de
jogo ativa**. O que falha não é o DataModel: é a NOSSA descoberta da VM.

```
state_scanner      3.499.520.000 B varridos | 29.314 candidatos | strong=0 | STATE=0
hv_dr --production dm_present=false | diagnosis=NO_VM | ERROR_BOOTSTRAP_TIMEOUT (8.672 ms, 1 poll)
state_fingerprint  "typeof" hits=964 valid_tstrings=0 (8 layouts) | "print" hits=1956 valid=1
rva_calibration    FAILED: f_call=0x0 rawrun=0x0 throw=0x26360E0 (1/3 âncoras validadas)
valor placeId      137629355240872 aparece 339x em 2,92 GB privados — dumps mostram "PCDesktopClient"
                   e structs de telemetria, NAO objeto DataModel (presença de valor ≠ âncora)
```

## CENSUS_VALIDATION (production_optimizer.cpp/h)

`po_census_validation(pid, modulo, state, gt, expect_user_id)` caminha **read-only**:
`lua_State` → `gt` → chave `game` (tt=8) → TObject → filho `Players` → filho de classe `Player`.
Publica: classe do DM, nome de Players, classe/nome do LocalPlayer, nº de filhos em cada nível,
**offset do ponteiro de pai e do userId MEDIDOS na sessão**, janela varrida, dump de 64 B, e um
status nomeado por ponto de parada (`NO_STATE`, `NO_GT`, `NO_GAME_TVALUE`, `NO_DATAMODEL`,
`NO_PLAYERS`, `NO_LOCALPLAYER`, `LOCALPLAYER_UNVERIFIED`, `GO`).

Critério de GO (as duas provas de identidade pedidas, sem offset herdado):
1. o endereço de `Players` aparece **exatamente uma vez** na janela de 0x100 B do LocalPlayer;
2. o `userId` da sessão aparece na mesma janela;
3. sem `userId` conhecido o veredito **não** é GO (`LOCALPLAYER_UNVERIFIED`, fail-closed).

`po_census_gate(report, vm_status)` libera só com `GO` ou `vm_status == "VM_COM_ANCORA"`; qualquer
outro caso devolve `DENY_<status>` com motivo. É o gate que `hv_dr --run` consulta.

### Medido — controle POSITIVO (fixture `rcm_selftest`, hierarquia sintética)

```
CENSUS status=GO go=1 dm=0x24B0F8D2000 players=0x24B0F8D2200 lp=0x24B0F8D2400
CENSUS dm_class="DataModel" players_name="Players" lp_class="Player" lp_name="JogadorTeste" kids=1/1
CENSUS parent_off=+0x40 ok=1 unico=1 hits=1 user_off=+0x48 ok=1 hits=1 janela=0x100
CENSUS dump64=00×24 60 27 8D 0F 4B 02 00 00 00 …
CENSUS gate_allow=1 gate_status=ALLOW_GO                     (0 ms)
```

Identidade negativa (userId trocado): `LOCALPLAYER_UNVERIFIED` + `gate_allow=0` — a checagem não é
decorativa.

### Medido — cliente vivo

```
CENSUS status=NO_STATE go=0 … CENSUS gate_allow=0 gate_status=DENY_NO_STATE    (exit 2)
--run no cliente: REFUSED ERROR_PROTECTED_TARGET (exit 3, opened_handle=false)
--run com contexto fechado: REFUSED ERROR_CENSUS_GATE (exit 4, census=NO_GT)
```

## Dois defeitos encontrados pela própria medição (corrigidos)

- **Janela de 0x400 invadia o objeto vizinho**: na fixture apareciam **3** ocorrências do endereço de
  Players (o campo do LP + os dois arrays de filhos logo depois) e o veredito caía em
  `UNVERIFIED` com `unico=0`. A janela passou a ser o cabeçalho de **0x100 B** e é publicada
  (`scan_window`) — "único na janela" só vale dentro da janela declarada.
- **A isenção de contexto era controlável pelo usuário**: `--module rcm_selftest.exe` num pid do
  cliente pulava o gate (exit 1 em vez de 4). Agora a isenção exige que a **imagem real do pid**
  (`QueryFullProcessImageNameA`) seja `rcm_selftest.exe` — o nome digitado em `--module` não basta.

## Pontos fracos declarados

- O censo **nunca rodou contra um DataModel real**: os offsets +0x40 (pai) e +0x48 (userId) são os da
  fixture. O que está provado é o MÉTODO (caminhada + prova de identidade + gate), não os offsets do
  cliente 0.746.
- O único bloqueio real hoje é a descoberta da VM em sessão de jogo (0 strong em 29.314 candidatos).
  Isso contradiz o diagnóstico "bootstrapping" e é o próximo problema a atacar — antes de qualquer
  injeção.
- `hv2ctl` (MCP) segue inoperante; todas as leituras acima vieram de RPM direto/`state_scanner`/
  `po_ids.py`, com os números no texto.

## Arquivos e hashes

`production_optimizer.{h,cpp}`, `rcm_vmlua.cpp`, `rcm_selftest.cpp`, `hv_dr.cpp`, `lua_executor.{h,cpp}`,
`verify-prod.sh`, `baits/wave_test.luau`.

Binários (`sha256`; mudam a cada rebuild por timestamp do PE — a fonte é
`release-notes-v3.5.44.sha256`, regenerado no mesmo commit):
- `hv_dr.exe`         65bb76a200d92aacadc8104f5af572558cf40a5765acc3b39e4afe1a0a289e31
- `rcm_selftest.exe`  f98541d31b51345701dff9463e133a9ed29cbd9bc4b7218d471aa4bc36ff54e8
- `state_scanner.exe` dd687ab539e97de71b03d16ec717d217c92d24ef201883e6960bf5789ce0f73f

Artefatos do produto (inalterados; exigidos pelo `verify-all.sh`):
- `mo-rbx-host.exe`  6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f
- `mo-rbx-ui.exe`    07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3