# v3.5.38 — O veredito do fingerprint decide o pipeline (`VM_SEM_ANCORA` → `ERROR_NO_ANCORA`)

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **35 pass, 0 fail** (3 SKIP: sem cliente vivo no teste).

## Escopo

- **`state_fingerprinter`**: o veredito passa a ter ação (`abort`), com um caso novo medido,
  `VM_COM_ANCORA` (estado válido **e** âncora presente → segue). Ordem:
  `OK → VM_COM_ANCORA → VM_SEM_ANCORA → NO_VM → GT_LAYOUT → RECONSTRUCTION_ERROR`.
- **`production_runner`**: mapeamento veredito → erro e aborto **antes** de abrir o motor de chamada —
  `VM_SEM_ANCORA`→`ERROR_NO_ANCORA`, `NO_VM`→`ERROR_NO_DM`, `GT_LAYOUT`→`ERROR_GT_LAYOUT`,
  senão `ERROR_NO_VALID_GT`. Âncora primária do fingerprint configurável (`ProdOpts.fp_needle`).
- **Aborto seguro** (do P1.13, mantido): isolamento que não valida a CallS aborta a execução
  (`exec_aborted=true`, `test_output=""`, alvo vivo).

## Medido — alvo de controle

```
normal:      sf: needle="typeof" hits=18 valid_tstrings=1 -> VM_COM_ANCORA abort=0
             PRODUCTION status=SUCCESS exec="SUCCESS" out="chunk retornou numero 1" total=187-188 ms
VM_SEM_ANCORA: sf: needle="zzz_nao_existe_xyz" hits=0 valid=0 state_valido=1 -> VM_SEM_ANCORA abort=1
             PRODUCTION status=FAILED error=ERROR_NO_ANCORA exec="" out="" alive=1
             (nenhuma linha de lx: o motor de chamada nem foi aberto)
aborto CallS: MEASURE lx: ABORTA - isolamento nao validou a CallS; exec_aborted=true test_output=""
```

## Defeito do próprio teste, corrigido

A checagem do aborto de segurança usava a RVA fixa `0x35E0` do candidato que sempre falha; depois de
recompilar o alvo ela virou `0x35F0` e a checagem falhou por motivo errado. O script agora lê
`fault=0x…` do log do alvo.

## Pontos fracos

Ver §4 do doc `roblox/docs/P1.14-fingerprint-decide-2026-11-15.md`: "âncora ausente" também é o
sintoma de layout de `TString` fora das 8 hipóteses (o JSON traz `layout_counts`/`needle_hits` para
separar à mão, o `error` não separa); a distinção depende do estado ter sido validado por leitura; o
caso `VM_SEM_ANCORA` foi exercitado com âncora artificial (`HV_FP_NEEDLE`), não no cliente vivo (o
0.747 que produziu o caso real não está mais rodando); sem cliente, 3 checagens ficam SKIP; e o par
`ERROR_NO_DM`/`ERROR_BOOTSTRAP_TIMEOUT` continua sendo dois fatos com um erro terminal.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em `release-notes-v3.5.38.sha256`.

## Artefatos

`roblox/tool/probes/state_fingerprinter.{h,cpp}`, `production_runner.{h,cpp}`,
`rcm_selftest.cpp` (`HV_FP_NEEDLE`), `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.14-fingerprint-decide-2026-11-15.md`.