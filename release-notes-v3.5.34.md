# v3.5.34 — Calibração dinâmica de RVA: âncoras estruturais (cliente vivo 0.746 calibrado em 328 ms)

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **22 pass, 0 fail** (inclui checagem no cliente vivo).

## Escopo

- **Novo `rva_calibrator.{h,cpp}`**: acha `luaD_throw` por **AOB de conteúdo**, `luaD_rawrunprotected`
  por **grafo de chamadas** (alvo com ≥4 `call` cujo 3º argumento é Pfunc constante via
  `lea rdx,[rip+disp32]`) e `f_call` como o **Pfunc único com perfil CallS** (`[rdx]` ponteiro +
  `[rdx+8]` inteiro). Nenhuma RVA fixa participa do cálculo; só da validação.
- **Novo `build_detector.{h,cpp}`**: versão/hash da build viva por três fontes independentes
  (recurso de versão do PE, caminho `Version\version-<hash>\`, nome do log mais recente) + tabela de
  RVAs por build usada **apenas** como fallback re-validado no processo vivo.
- **`production_runner`**: estágios `build_detect` e `rva_calibration`; `resolve_f_call` com quatro
  fontes (explícita → calibrada → tabela → XREF/pfunc opcional) e `ERROR_NO_VALID_RVA` quando
  nenhuma existe. JSON com `build_detection` e `rva_calibration` completos.
- **`state_scanner`**: modos `--calibrate` e `--scan-offsets`.

## Medido no cliente vivo (build que derrubava o pipeline)

| grandeza | 0.747 (referência) | 0.746 (medido) |
|---|---|---|
| `luaD_throw` | 0x266A470 | 0x26360E0 |
| `luaD_rawrunprotected` | 0x266A440 | 0x96DD70 |
| `f_call` | 0x268D6F0 | 0x96D4D0 |
| delta rawrun − throw | −48 | **−30.180.208** |

- calibração: **CALIBRATED**, 3/3 âncoras validadas, **313–328 ms** (< 1 s), 16.203 alvos de `call`
  analisados, 173 alvos com Pfunc constante, **1** Pfunc com perfil CallS (sem ambiguidade).
- `base+0x268D6F0` (RVA da 0.747) nesta build: perfil CallS = 0; AOB literal do Pfunc da 0.747:
  **0 ocorrências** em 106.306.588 B. A RVA antiga está refutada por assinatura, não por suposição.
- `hv_dr --production` no cliente vivo: `build_detection 0.746.0.55699 / version-f0ea5da9412f4e35`,
  `rva_calibration CALIBRATED`, `f_call_source=rva_calibrator`, e para em `ERROR_NO_STATE`,
  `target_alive=true` — **nenhuma chamada feita**.

## Premissa refutada

A diretiva propunha calcular os alvos por offset relativo fixo (`f_call = rawrun + K`). Medido: o
delta entre funções mudou 30 MB de uma build para outra. O que é estável é conteúdo e forma — é isso
que a calibração usa.

## Bloqueio seguinte (medido, não presumido)

`lua_State` da 0.746 não é localizado pelos offsets medidos (tt=9, `gt` em +0x78): 3,36 GB varridos,
619.764 candidatos F1 e 0 confirmados; com tolerância de offset (0x58–0x90) e enums 9–12: 2.901.045
candidatos, 0 confirmados. Só 33,5% da `.text` é legível. Próximo passo é uma âncora de conteúdo para
o `gt` (achar o `TString` da chave `typeof` e reconstruir a tabela a partir dele), não uma tabela de
offsets.

## Pontos fracos

Ver §5 do doc `roblox/docs/P1.10-rva-calibrator-2026-11-15.md`: unicidade do candidato CallS dentro
do que foi lido; perfil CallS é forma e não semântica (nenhum candidato é chamado para verificar);
tabela por build existe como fallback re-validado; calibração e execução foram medidas em alvos
diferentes (o cliente vivo ainda não tem `lua_State` localizável).

## Artefatos

`roblox/tool/probes/rva_calibrator.{h,cpp}`, `build_detector.{h,cpp}`, `production_runner.{h,cpp}`,
`state_scanner.cpp`, `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.10-rva-calibrator-2026-11-15.md`. Hashes em `release-notes-v3.5.34.sha256`.

## Hashes dos binários (mesmo formato exigido por `roblox/tool/verify-all.sh`)

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |
| `C:/hv/hv_dr.exe` | `1216a5c6878f0e6703dcd029e7f8859732eeef36f893c03e9c187239cfd5ea53` |
| `C:/hv/rcm_selftest.exe` | `7798505369b483d2358f4c7242c6308a0033ba3e57bdd6bdf69e9da8f43d9938` |
| `C:/hv/state_scanner.exe` | `53678aaa1d8803a8c10af064b51db76de672c47bbd87bfb95203ea8fe9716406` |
