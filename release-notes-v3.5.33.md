# v3.5.33 — ProductionRunner: ABI por sonda + execução numa passada (18/18 no controle; cliente vivo é outra build)

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **18 pass, 0 fail**.

## Escopo

- **Novo `production_runner.{h,cpp}`**: um fluxo só — abrir processo → validar `lua_State`/VM
  (`state_calibrator`) → resolver `f_call` (`pfunc_resolver`) → isolar a ABI por falha real →
  executar o snippet via `f_call` → JSON com `production_run`, `abi_derivation`,
  `callinfo_layout`, `lua_exec_status`, `test_output`, `execution_ms` e `partial_state`.
- **`abi_fault_isolator` v2**: `afi_isolate()` sonda a struct **semeada** (um qword envenenado por
  vez, restaurado sempre), atribui o offset por **janela de RIP** ou **proveniência** (o endereço
  inacessível é o veneno), confere o decode contra `ExceptionInformation[1]`, trata SIB
  `base+index*scale`, distingue leitura/escrita pelo opcode e detecta **morte do alvo** preservando
  o laudo parcial.
- **`lua_executor`**: `lx_execute_abi()` isola na **mesma CallS** da execução; aborta se `L->top`
  mudar ou se o alvo morrer.
- **`hv_dr`**: `--production` (e `--lua-exec --exec-armed --derive-abi`) roteiam para o runner;
  caminho antigo (XREF/TObject/candidatos) fica para diagnóstico.
- **`state_scanner.exe`**: acha `lua_State` **sem RVA desta build** (F1 tt=9 + F3 `gt` tabela +
  F4 `top`, confirmado pela chave `"typeof"` no `gt`), e conta a AOB do Pfunc de `f_call`.

## Números medidos (alvo de controle, VM sintética)

| medida | valor |
|---|---|
| checagens da verificação | 18 pass / 0 fail |
| isolamento da ABI (1 sonda) | 78 ms (diretiva: < 500 ms) |
| passada completa (isolar + executar) | 172 ms |
| derivação cega (regressão P1.8) | 3 iterações, fills 0x18→0x28, 141–172 ms |
| `L->top` antes/depois das sondas | idêntico (`stack_intact=true`) |
| alvo após a passada | vivo |
| morte na 1ª sonda | `target_dead=1`, `partial_state.inflight=true`, 0 offsets inventados |
| sem Pfunc | `ERROR_NO_PFUNC`, alvo vivo, JSON escrito |

Bug pego pelo teste (e corrigido): proveniência repetia o primeiro offset com o mesmo veneno →
`fills=5 em 0x18, derived=0, 266 ms`. Agora pula offset já preenchido → `fills=2, 3 iterações`.

## Cliente vivo: bloqueio medido, não presumido

Cliente estava vivo (pid 22996, 1,2 GB, `sc_count 7`), mas **não é a build calibrada**:

- canal no log `0.746.0.7461267`; instalada `version-f0ea5da9412f4e35`; o `findstate.py` espera
  `version-4ea8e85481e34f46` / `0.747.0.7471481`.
- `base+0x268D6F0` (RVA de `f_call` calibrada) tem `F5 48 C1 E7 04 49 03 FD …` → `score=0`,
  `verdict="desconhecido"`.
- `base+0x266A470` (AOB de `luaD_throw`) ilegível; AOB do Pfunc CallS `48 8B 32 8B 5A 08`:
  **0 ocorrências** em 106.306.588 B de `.text`.
- varredura estrutural: 2,0 GB lidos, 374.617 candidatos F1, 9.515 com F1+F3, **0 confirmados**
  pela chave `"typeof"`.

Resultado no cliente vivo: `status=FAILED`, `error=ERROR_NO_STATE`, `target_alive=true` —
**nada foi chamado**. Destrava: recalibrar as RVAs para a build viva, ou instalar a build calibrada
e abrir um lugar.

## Desvios declarados

- **Capstone não usado**: `hde64` já dá base/índice/escala/disp (7/7 no `--afi-unit`); o que faltava
  era semântica do acesso (leitura vs escrita) e conferência do decode contra
  `ExceptionInformation[1]` — implementados e testados. Não há Capstone na máquina.
- **Sem `LoadLibrary`**: a chamada tem de rodar na thread de mensagem; o vetor validado é o detour
  em `user32!PeekMessageW`.
- **`nresults` (+0x08) não é envenenado**: um `int` venenoso faria a VM escrever além da pilha.
  Entra no JSON como `source: "static"`, nunca como “derivado por falha”.

## Artefatos

`roblox/tool/probes/production_runner.{h,cpp}`, `abi_fault_isolator.{h,cpp}`,
`lua_executor.{h,cpp}`, `hv_dr.cpp`, `rcm_selftest.cpp` (`--afi-unit`, `--afi-death`, `--prod-drive`),
`state_scanner.cpp`, `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.9-production-runner-2026-11-15.md`.

Hashes dos binários em `v3.5.33.sha256`. Pontos fracos detalhados na §6 do doc P1.9.