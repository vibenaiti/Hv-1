# v3.5.36 — Resiliência ao bootstrapping: espera do DM (60 s), escopo restrito e fingerprint de estado

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **32 pass, 0 fail** (com cliente vivo).

## Escopo

- **Novo `bootstrap_waiter.{h,cpp}`**: espera o DataModel com duas vias — cadeia do `gt` com a chave
  `game` tt=8 (sinal primário) e varredura de TObject **validada por vtable na imagem** (secundária);
  teto configurável, `ERROR_BOOTSTRAP_TIMEOUT`.
- **Novo `state_fingerprinter.{h,cpp}`**: `needle_hits`, contagem por layout (8), `valid_tstrings`,
  segunda âncora e veredito `OK / NO_VM / GT_LAYOUT / RECONSTRUCTION_ERROR`.
- **`gt_reconstructor`**: escopo **RESTRICTED** (±4 MB em volta da âncora, recortado pela região) com
  queda automática para **GLOBAL**, tempos separados (`ms_anchor` / `ms_nav`) e método no JSON.
- **`production_runner`**: estágios `bootstrap_wait` → `gt_reconstruction` → `state_fingerprint`;
  erros `ERROR_BOOTSTRAP_TIMEOUT` / `ERROR_NO_DM` / `ERROR_GT_LAYOUT`; JSON com `bootstrap_wait`,
  `gt_reconstruction.method`, `state_fingerprint`. Flags novas no `hv_dr`:
  `--dm-timeout`, `--dm-poll`, `--dm-budget`.

## Medido — alvo de controle (fluxo completo, `state=0`)

```
bw: poll 1 dm=1 via=gt_chain_game_tt8 (15 ms)
gt: method=RESTRICTED ancoragem=15 ms navegacao=0 ms (janela usada)
run: SUCCESS exec=SUCCESS out="chunk retornou numero 1" total=204-219 ms alive=1
```

## Medido — cliente vivo 0.746 em bootstrapping

```
teto 60 s (default): 6 polls, wait=60.234 ms -> ERROR_BOOTSTRAP_TIMEOUT, alvo vivo
fingerprint: diagnosis=NO_VM  hits=965  valid_tstrings=0  needle2="print" 2018/0  ms=6094
```

## Premissas refutadas (com número)

1. **Heurística de TObject da diretiva tem falso positivo.** Implementada literalmente: 93.010
   candidatos, 1 aceito em 313 ms → `dm=1 via=tobject_DataModel` no cliente SEM DataModel. Com
   validação de vtable na imagem: 687.638–690.401 candidatos, **27 casamentos por nome, 0 validados**
   (~6,0 s por passada) → DM corretamente ausente.
2. **"Escopo restrito reduz 16 ms para <5 ms".** Medido com tempos separados: `ms_nav = 0 ms`,
   `ms_anchor = 15–16 ms`. Os 16 ms sempre estiveram na busca da âncora (25,7 MB no controle,
   3,88 GB no cliente), não na navegação. Limitar a navegação a ±4 MB zera a navegação e não muda o
   total; para <5 ms no total seria preciso limitar a busca da âncora (cache por pid+região), não
   implementado por risco de staleness.

## Pontos fracos

Ver §5 do doc `roblox/docs/P1.12-bootstrap-resilience-2026-11-15.md`: a via de TObject nunca teve
caso positivo; cada poll custa ~8 s num cliente grande (6 verificações em 60 s); `ERROR_NO_DM` é
praticamente inalcançável porque o teto e o "sem VM" coincidem (o JSON publica os dois fatos);
`GT_LAYOUT` depende da via fraca; o teto de 60 s é política; e o snippet não executou no cliente vivo
(sem `lua_State`), só no alvo de controle.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em
`release-notes-v3.5.36.sha256`.

## Artefatos

`roblox/tool/probes/bootstrap_waiter.{h,cpp}`, `state_fingerprinter.{h,cpp}`,
`gt_reconstructor.{h,cpp}`, `production_runner.{h,cpp}`, `state_scanner.cpp`, `hv_dr.cpp`,
`roblox/tool/verify-prod.sh`, `roblox/docs/P1.12-bootstrap-resilience-2026-11-15.md`.