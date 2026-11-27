# HV-2 v1.67 — skill hv2mcp-basics + ciclo de vida do cliente (nota retroativa)

Nota retroativa: a iteracao v1.67 nao teve bump proprio do `version.json` (o produto ficou em 1.66);
o que ela entregou esta descrito em `release-notes-v1.66.md` e nos commits `661e7a7..8a87194`:

- `hv_client` (status/start/stop/restart/wait_ready/join) — causa raiz do crash do cliente
  encontrada e corrigida (`POLICY_TARGET_MISMATCH`: o gate nao pode mandar mutacao real em `va:dm`).
- skill `hv2mcp-basics` acoplada via hook `pre_llm_call`
  (`roblox/mcp/skills/hv1_skill_hook.py`, instalado em `$HERMES_HOME/agent-hooks/hv1_skill.py`).
  A/B em sessao Hermes one-shot: **9/12 -> 11/12** com a skill; sem ganho de tempo (n=1, ruido).
- `hv_selftest` stage5 **19/19** (v1.65 tinha 12/12); `verify-mcp` 279/0/2; `verify-all` 21/0/0.
- Medido em `C:/hv/hv2out/hv1_skill_bench.json` (6/6 hv injetados, 6/6 nao-hv pulados, full 8 493 chars).

Ponto fraco declarado na epoca (segue valido): subagentes nao executam `pre_llm_call` — o A/B valido
e' o de sessao one-shot. A v1.68 passa a numerar as notas alinhadas ao `version.json` (previous=1.67).
