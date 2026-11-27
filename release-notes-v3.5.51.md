# v3.5.51 — Dia 1 Operacional: auto-calibração, persistência automática, OPERATIONS.md e stress de reboot

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` → **verify-prod 151 pass / 0 fail / 8 skip**
(os 8 skips são checagens que exigem o cliente vivo, fechado nesta rodada) e
**verify-all 15 PASS / 0 FAIL / 3 SKIP**. Seção nova **5u: 8/8 PASS**.

## 1. Auto-calibração (zero configuração manual)

Build detectada **fora do mapa** → o `hv_dr` deriva sozinho (throw → rawrun → f_call), **grava no
`build_signatures.json`** e recarrega o mapa **na mesma execução**. Sem `--update-signatures`.

Medido na bancada (alvo sem as AOBs, ou seja o caminho de falha):

```
RUN auto-calib: build 0.747.0.7471481 nao esta no mapa -> derivacao=FAIL erro=ERROR_DERIVE_INCOMPLETE
RUN auto-calib: throw=0x0(hits=5) rawrun=0x0(hits=0 delta=0) f_call=0x0(aob_hits=0 xref=0) scanned=2.7MB mapa=DIVERGE
RUN=REFUSED ERROR_UNKNOWN_BUILD (build ...: auto-calibracao falhou: ERROR_DERIVE_INCOMPLETE)   [exit 5]
```

Persistência (caminho de sucesso do gravador, com relatório de derivação):

```
SIGAPPEND r=1 n_antes=3 -> n_depois=4 entrada=HIT throw=0x111 rawrun=0x222 f_call=0x333
JSON revalidado: 4 builds; a 0.746 continua com off_uid/off_parent = null (nao inventa offset)
```

Flags: `--no-auto-calibrate` (volta ao fail-closed puro), `--update-signatures` (força re-derivação com
a build já no mapa), `--stress-test <pid_antigo>` (marca a execução como cenário de reboot).

Campos novos no JSON: `auto_calibrated`, `signature_persisted`, `auto_calibration` (o veredito da
derivação), `signature_hash`, `stress_test_result`, `stress_prev_pid`.

## 2. `OPERATIONS.md` (runbook do usuário final)

Arquivo na raiz: fluxo do Dia 1 em 7 etapas, **tabela de triagem** (10 códigos, cada um com a ação),
**contra-medidas** (`--uid-strict`, `--sig-strict-build`, `--no-auto-calibrate`, `--signatures`,
`--update-signatures`, `--derive-vm`, `--stress-test`), **stress test medido**, **histórico de operações**
gerado dos últimos JSONs da máquina e **checklist do Dia 1** (8 itens).

Histórico publicado (lido dos arquivos, não inventado):

```
stress2.json     SUCCESS  -                     REBOOT_OK  place=987654321 player_certified=True
stress1.json     SUCCESS  -                     REBOOT_OK  place=987654321 player_certified=True
d1_autocal.json  REFUSED  ERROR_UNKNOWN_BUILD   -          place=0
vmw.json         SUCCESS  -                     -          place=987654321 uid_mismatch=True
unk.json         REFUSED  ERROR_UNKNOWN_BUILD   -          place=0
```

## 3. Stress test de resiliência (medido)

| Cenário | Medição |
|---|---|
| Reboot (PID muda) | `pid_antes=25088` → morto → `pid_depois=7832`; `stress_test_result=REBOOT_OK`, `stress_prev_pid=25088`, `player_certified=true`, `place_id=987654321`, `ret_num=42` |
| Alias de build | mapa só com `0.747.0.7471481` → `mapa=HIT`, `signature_hash=4ea8e85481e34f46`, `signature_source=map` |
| Derivação ao vivo (v3.5.50, cliente 0.747.0.377) | `throw=0x266A470(hits=1) rawrun=0x266A440(hits=1 delta=-48) f_call=0x268D6F0(aob_hits=3 xref=1) mapa=IGUAL` |

## 4. Checagens novas (seção 5u)

`entrada nova gravada e recarregada (persistencia)` · `mapa apos append: 4 builds, JSON valido, RVAs
derivados dentro` · `auto-calibracao falhou -> exit 5` · `o log nomeia a etapa que falhou` · `AOB do
throw com 5 hits na bancada -> unicidade recusa (fail-closed)` · `alias resolve para o hash do cliente` ·
`reboot: PID novo, LocalPlayer certificado, place_id e retorno 42`.

## Pontos fracos declarados

- A auto-calibração de **sucesso** não pôde ser medida nesta rodada porque exige um alvo com as três
  AOBs (o cliente estava fechado). O que está medido: a derivação ao vivo (v3.5.50 e seção 5t) e o
  gravador do mapa (append + reload, seção 5u). Com o cliente aberto,
  `hv_dr <pid> --run ... --signatures <copia sem a build>` exercita o caminho completo.
- A auto-calibração custa uma varredura de 70-75 MB (≈10-20 s) por build nova; com o mapa quente o custo
  é zero.
- O histórico do `OPERATIONS.md` é um retrato da máquina no momento da geração (5 JSONs com `status`);
  JSONs de outras ferramentas (sem `status`/`error`) são ignorados de propósito.
- Os 4 casos de fingerprint da 0.746 continuam falhando no cliente 0.747 — nenhum deles é desta versão.

## Arquivos

`OPERATIONS.md` (novo), `hv_dr.cpp` (auto-calibração + persistência + `--stress-test` + campos),
`production_optimizer.cpp` (gravador do mapa reescrito: `null` correto em cada campo, append de entrada
nova), `rcm_selftest.cpp` (`--sig-append`), `roblox/tool/verify-prod.sh` (seção 5u).

Binários (`sha256`; fonte: `release-notes-v3.5.51.sha256`):
- `hv_dr.exe`         d3fe0d3260abc1806491a2d79847002ab8e41c9213986aa06621e488c6a50237
- `rcm_selftest.exe`  72ee80776d0f26804f64c10403090c7f587528a074e394759b8e2857bb30a2f5
- `state_scanner.exe` 7ffe6cb71136ba88fb8402cc4d48062ddb4158fbd0fcc79646cb64c0304b422e

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3