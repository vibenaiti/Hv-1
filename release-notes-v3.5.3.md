# HV-2 v3.5.3 — verify-all nao confunde precondicao de ambiente com regressao

Escopo: com o cliente FECHADO, as 3 checagens que dependem de cliente vivo passam a imprimir
`SKIP (sem cliente vivo)` em vez de FAIL — ausencia de ambiente nao e' regressao, e o `RESULTADO`
mostra a contagem de SKIP. "Cliente vivo" = cadeia do DataModel legivel (`aob_live.py dm`), sem
exigir `PlaceId != 0`. Sem mudanca de compilacao (so' `roblox/tool/verify-all.sh`); binarios
identicos aos da v3.5.1 (`8877ea20…` / `f2d36fa4…` / `a46c86d1…`). Tag: `v3.5.3`.