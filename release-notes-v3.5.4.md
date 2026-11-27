# HV-2 v3.5.4 — gate reentrante: temp unico por execucao, lock de build vira SKIP

Escopo: a UI do `verify-all.sh` passa a compilar para `mo-rbx-ui-vfy-$$.exe` (pid do shell), fim do
nome fixo compartilhado que torna o gate nao-reentrante; lock de `.obj`/`.exe` (`C1083`,
`LNK1104`, `LNK1168`) passa a SKIP, nao FAIL. Erro de fonte continua FAIL. Sem mudanca de
compilacao (so' `roblox/tool/verify-all.sh`); binarios identicos aos da v3.5.1. Tag: `v3.5.4`.