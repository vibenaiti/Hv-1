# hv2mcp-basics — orientação para qualquer desenvolvimento hv-1 / hv2mcp

<!-- HV2MCP-BASICS v1.67 · carregada pelo hook pre_llm_call quando a mensagem tem gatilho hv-1 -->

## QUANDO ATIVAR

Ative esta skill quando a tarefa envolver **qualquer** um destes:

- Roblox, cliente `RobloxPlayerBeta`, place/`place_id`, `DataModel`/`DM`, gamelib, Fishstrap;
- `hv-1`, `hv1`, `hv2mcp`, `hv_*`, MCP do HV-2, `hv_client`, `hv_where`, `hv_needle`, `hv_chain`;
- memória do alvo (`hv_mem_*`, `hv_read`, `hv_write`, offsets, prova/target_id, backup/undo);
- crash/bugcheck/minidump do cliente ou do executor;
- selftest/verify-mcp/verify-all/run_tests/manifesto/deploy do hv-1.

Não ative para tarefas sem alvo Roblox/HV (ex.: git genérico, documentação de outro projeto).
O hook `hv1_skill.py` faz a detecção; esta skill é a referência canônica do que fazer.

## ORDEM CANÔNICA (estado → leitura → plano → escrita → validação)

1. **ESTADO antes de qualquer ação**: `hv_client {op:"status"}` e `hv_where`.
   `status` diz `closed | gamelib_or_loading | in_place`, pid(s), place_id, DataModel, `auth_403`.
   `hv_where` traz sessão (pid/base/build/sid/dm), idades e offsets vivos.
2. **IDENTIDADE e PROVA**: `hv_target`/`hv_smap`; use `target_id` e a prova fresca.
   Nunca invente pid/base/build; `sid` diferente = número de outra sessão.
3. **LEITURA**: `hv_read` (CR3-walk + fallback RPM/page-in), `hv_needle` (use `--oracle` e
   `--start/--end`; pagine com `--page/--cursor`), `hv_chain`, `hv_players`, `hv_threads`.
4. **PLANO**: `hv_mem_write` com `dry_run:true` (default em lab); `hv_policy op=explain` para ver a
   decisão; confira `target_id`, `lock`, `required_actions` e `audit_ref`.
5. **ESCRITA REAL**: exige `mode=bench` + `dry_run:false` + `confirm:true`; o pipeline faz backup,
   escrita, readback e `undo_token`. **Nunca escreva em `va:dm`** (DataModel). Em dúvida, não escreva.
6. **CRASH**: `hv_crash` → `hv_crash_analyze` → `hv_doctor`; não toque no alvo durante a forense.
7. **VALIDAÇÃO**: `hv_selftest` → `verify-mcp` → `verify-all` → `scripts/run_tests.sh`; depois nota,
   versão e hashes. Um gate vermelho não se declara concluído.
8. **CICLO DE VIDA**: `hv_client start|status|wait_ready|restart|stop`; o **join** no gamelib é manual
   (deep link Fishstrap sem `gameinfo` = 403). `wait_ready` detecta o join.

## SEGURANÇA (regras duras)

- `dry_run` **não escreve** — medido em processo descartável (`before=5050…`, `after=5050…`).
  Não presuma que “o dry-run pode ter escrito”; verifique com `hv_mem_read`.
- `va:dm` é o **DataModel**. Escrever ali derruba o cliente (null deref em
  `RobloxPlayerBeta_exe+0x1c436bb`, `cmp [r8+10h],64h`). Use um endereço de dado, nunca o DM.
- Toda escrita real precisa de: alvo vinculado (`target_id`), prova fresca, lock, backup, undo_token
  e readback pós-escrita. Sem qualquer um, a operação é `sem_premissa`/`falso_positivo`.
- Não rode dois gates/selftests/bancadas concorrentes: locks `build`/`listener`/`target` colidem.
- Não troque uma ferramenta pedida por outra sem autorização; não invente saída.

## DIAGNÓSTICO (códigos que separam causas)

- `ERROR_DM_CACHE` = havia âncora e ela foi rejeitada (build/sessão/pid/conteúdo/dhash).
  `ERROR_CHAIN_DEAD` = sem âncora e a cadeia fixa está morta. Use `hv_dm refresh=true` ou `hv_probe`.
- `ERROR_READ_FISICA` + `fallback_tried=true`: CR3 e ReadProcessMemory falharam; não é zero.
- `ORACLE_TRUNCATED`: o oráculo parou em `oracle_max`; restrinja com `--start/--end` ou aumente.
- `POLICY_*`: leia `error`, `denial_code`, `audit_ref` e `destrava`; não contorne a política.
- Cliente: `state=gamelib_or_loading` = processo vivo sem DataModel; `auth_403=true` = sessão inválida;
  `last_crash_log` aponta o Crashpad. `hv_client restart` recupera o processo.
- **Idades**: `session_age_s` = uptime do processo; `cache_age_ms` = idade da âncora;
  `cache.mem_age_ms` = cópia no processo do MCP. Nunca compare as três como se fossem a mesma.

## CACHE E LATÊNCIA

- **Âncora do DM** (`C:/hv/hv2mcp-dm-anchor.txt`): revalidada por pid+sid+build+place_id+dhash;
  idade máxima 5 s (revalida por log+hash e renova sem varredura). `refresh=true` força leitura nova;
  `validate_only=true` valida e rejeita **sem** o rescan de ~1,8 GB (24 ms vs 213 ms).
- **Prova de sessão** (`C:/hv/hv2mcp-session-proof.json`): pid/sid/build/exe(path,size,mtime), TTL 120 s.
  Primeira chamada de processo novo: ~30 ms (era ~433 ms sem cache).
- `tasklist` só é consultado para risco mutate/inject/release/driver; leitura não paga ~100 ms.
- Telemetria: o leitor consulta `.1` + corrente; o arquivo rotaciona em 8 MB.
- `hv_dm` é compacto por default; `verbose:true` devolve `dm_cache`, `age_kind`, `anchor` e exe completo.

## PADRÕES COMUNS

**Ler estado e localizar um objeto**
`hv_client status` → `hv_where` → `hv_dm` (refresh se âncora velha) → `hv_needle` com `--oracle`
(1 chamada no lugar de N leituras) → `hv_read` no VA resolvido.

**Escrever com segurança**
`hv_target` → `hv_mem_write {dry_run:true}` (plano) → `hv_policy op=explain` →
`hv_mem_write {mode:"bench", dry_run:false, confirm:true}` → ler readback → `hv_mem_undo {id}`.

**Lote**
`hv_batch` com `dry_run_all:true` (default) para N planos; execução real exige
`dry_run_all:false` + `allow_confirm:true` + `confirm:true` por item. O preflight roda a política
simulada **antes** de qualquer item; item negado não executa.

**Crash**
`hv_crash` (resumo de bugchecks) → `hv_crash_analyze {dump|since_min}` (kd, classificação; `analysis_status`)
→ `hv_doctor` (veredito de 4 estados). Não escreva no alvo para “testar” a hipótese.

**Ciclo de vida**
`hv_client status` → `start` (gamelib) → o operador entra no place → `wait_ready {timeout_ms}` →
`in_place`; `stop`/`restart` para recuperar. `join` sem ticket devolve `MANUAL_JOIN_REQUIRED`.

## ARMADILHAS (o que NÃO fazer)

- **Não mandar mutação real em teste/selftest no cliente** (`dry_run:false` em `va:dm`): em `bench`
  a política permite e o `0x00` no DataModel derruba o cliente. Teste política com `target_id`
  divergente (`POLICY_TARGET_MISMATCH`) ou em processo descartável.
- Não usar `va:dm` para “ver se escreve”; use `base+0x1000` ou um alvo de bancada.
- Não confundir `dry_run` com “pode ter escrito”: o plano é read-only; confirme com `hv_mem_read`.
- Não confundir `cache.hit` (âncora) com `mem_hit` (cópia do processo) nem `session_age_s` com
  `cache_age_ms`.
- Não usar deep link `roblox-player:` sem `gameinfo`: Fishstrap responde 403; o join é manual no gamelib.
- Não rodar `hv_needle` sem `--start/--end` quando o padrão é comum; `ORACLE_TRUNCATED` é explícito.
- Não adulterar a âncora e chamar `hv_dm` sem `validate_only` em teste: dispara rescan de ~1,8 GB.
- Não rodar gates em paralelo; não iniciar `node` em background direto (use script bash).
- Não afirmar hash/versão antes do build; a nota é conferida contra o disco.

## EXEMPLO DE FLUXO (completo)

1. `hv_client {op:"status"}` → `in_place`, pid 22128, place 70436455086277, DM `0x19D6…`.
2. `hv_where` → build `pe-…`, sid, dm, offsets vivos; `hv_target` → `tgt_…`.
3. `hv_dm {refresh:true}` se `cache.age_ms` > 5 s ou `stale_reason` ≠ `anchor`.
4. `hv_read {va:dm, n:8}` → vftable; `hv_needle {pattern:vf, type:"hex", max:8, mem:"private",
   oracle:"place_id", oracle_hop:"+0x1a0", start:dm, end:dm+0x1000}` → VA do DM (1 chamada).
5. `hv_mem_write {va:<endereço de dado>, hex:"00", dry_run:true}` → plano válido; `hv_policy explain`.
6. `hv_mem_write {…, mode:"bench", dry_run:false, confirm:true}` → readback + undo_token.
7. `hv_mem_read` no mesmo VA → confere; `hv_mem_undo {id}` → restored/verified.
8. `hv_selftest` → `verify-mcp` → `verify-all` → `run_tests`; atualize nota/versão/hashes.

## CRITÉRIO DE SUCESSO (a skill foi seguida?)

- `hv_client status`/`hv_where` foi a **primeira** leitura; nenhum número veio de memória.
- Toda escrita teve dry-run, `target_id`/prova, backup, undo e readback; `va` ≠ `dm`.
- Nenhum gate concorrente; `hv_selftest` ≥ 18/18 stage5, `verify-mcp` 0 FAIL, `verify-all` 0 FAIL,
  `run_tests` EXIT=0.
- Códigos de erro foram lidos pelo nome (`ERROR_DM_CACHE`, `ERROR_CHAIN_DEAD`, `ERROR_READ_FISICA`,
  `ORACLE_TRUNCATED`, `POLICY_*`), sem leitura de fonte para adivinhar causa.
- Idades separadas (`session_age_s` vs `cache_age_ms`), `hv_dm` compacto/verbose escolhido.
- Nota/versão/hashes conferidos contra o disco; cliente vivo ou bloqueio externo declarado com erro exato.