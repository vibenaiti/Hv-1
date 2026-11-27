# HV-1 v1.1 — "Wave IDE" (Script Debugger, Mirror, Wave Hub)

Data: 2026-11-17
Base: v1.0 (228/228 em `verify-prod.sh`) — **sem regressão: 228 pass / 0 fail / 0 skip** depois desta versão.

## O que entra

### 1. Script Debugger (Error Interception)
- `pcall`/`xpcall` do ambiente do executor passam a ser interceptados por closures que chamam a função
  original; a semântica (nº de resultados, objeto de erro) é preservada e medida no gate
  (`pcall` multi-retorno `n=4`, erro preservado, `xpcall` com handler).
- Erro de topo de script passa por *message handler* e é registrado com **linha + texto da linha +
  traceback**, no formato `SCRIPT_ERROR: line N: <mensagem>`. O valor devolvido ao chamador continua
  idêntico ao de antes (o `FAIL:` do CI não muda).
- Mapeamento bytecode → linha provado por `hv1.debugger.maptest`: mesmo fonte compilado com
  `debugLevel=1` e `0` devolve `with=3 without=0` — a linha existe só quando o bytecode carrega a
  tabela de linhas.
- API: `hv1.debugger.errors/last/count/clear/verbose/chunk/source_line/maptest/trace`.
- **Erro de SINTAXE também localizado** (o caso que o briefing pede): `--check`/`--run` passam a usar o
  Parser do Luau (`compile_syntax_error`) e devolvem `line 15: <mensagem>`. Medido:
  `SCRIPT_ERROR: line 15: Expected identifier when parsing expression, got '='`.
- Custo medido do hook: 0,23 ms por `pcall` com erro.

### 2. Mirror (o "Server-Side" do briefing)
- **Refutação medida**: `ReplicatedFirst` replica servidor → cliente (e não de volta), e o executor não
  tem canal de execução no servidor. "Injetar um ghost no servidor" a partir do cliente não existe no
  modelo de replicação; não foi implementado como se existisse.
- Entregue `hv1://marketplace/ghost`: leitura do **estado replicado** — todos os jogadores, posição do
  `HumanoidRootPart`, `is_local`, com `source=replicated-client` e `authoritative=false`. Com cliente
  sem DataModel devolve `GHOST_NO_DATAMODEL` (nomeado) em vez de estourar.
- Travessia medida com fixture de 3 jogadores (1 sem personagem): `count=3 with_pos=2 local=true`.

### 3. Wave Hub / Virtual Module System
- `require("hv1://marketplace/<nome>")` com download HTTP (WinHTTP do `mod_http`, sem duplicata),
  verificação sha256 fail-closed, cache em `C:/hv/marketplace/` e carga única por VM.
- Cache-first verificado (2º processo: `net=false cache=true`); auto-heal de cache adulterado; hub
  fora do ar com cache válido continua funcionando; sem cache: `MARKET_FETCH_FAIL`/`MARKET_NO_SHA`.
- Duas correções nascidas do gate: gate de status HTTP 2xx (404 tem corpo e era aceito como blob) e
  sidecar `.sha256` gravado **depois** da verificação (antes, um hub hostil deixava o cache envenenado).

## Números (medidos nesta versão)

| Medida | Valor |
|---|---|
| Gate v1.1 `verify-wave.sh` | **39 pass / 0 fail / 1 skip** (mirror com jogadores: cliente sem DataModel) |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Selftest Luau + encoder | 89 pass / 0 fail |
| Módulo do hub (top_waves.luau) | 1209 B, sha256 `5033a9ad...5fc1a` |
| Primeira carga do módulo (HTTP+sha+compila+roda) | 11,1 ms |
| Hit no cache de VM | 0,0018 ms |
| Ace do v1.1 (blob do encoder do cliente) | 5107 B |

Provas: `C:/hv/v11-wave-gate.log`, `C:/hv/v11-verify-prod.log`, `roblox/docs/WAVE-IDE-v1.1.md`.

## Limites declarados (não maquiados)

1. O mirror **não** é o servidor: lê estado replicado, posições interpoladas no cliente.
2. A medição do mirror com jogadores reais ficou **SKIP** nesta rodada (cliente no menu, sem
   DataModel). O gate detecta e imprime o motivo; destrava entrando num jogo e re-rodando.
3. Erro reescrito por handler de `xpcall` do usuário não é mapeado (`line=0`) — fail-closed.
4. O hub não está publicado: o default de `HV1_MARKETPLACE_URL` falha de propósito; o gate sobe um hub
   local.
5. `mo-client.dll` **não** foi reconstruída: `mo-client.cpp` não mudou nesta versão e o header do
   MinHook não está presente no include path desta bancada (`C1083: MinHook.h`). O binário publicado é
   o mesmo da v1.0.

## Binários

```
mo-rbx-host.exe  4da449e7a81dd0161bfa9fc8d32fc0ea4a407ecb3fb0fbcfabaed3cc59f94c30
mo-rbx-ui.exe    2a4e2252d53d7b7aa3b6f0b184a0b9d6dac2ec9e1da185d77ce2e8bebf71edef
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
```

## Arquivos

```
roblox/src/rbx_debugger.cpp        (novo)  interceptação + mapeamento linha->fonte
roblox/src/rbx_market.cpp          (novo)  require('hv1://') + cache + sha256
roblox/src/rbx_core.cpp                    exec_source com message handler + registro de chunks
roblox/src/rbx_compiler.cpp                compile_source_level (debugLevel explícito) + sha256_hex exportado
roblox/src/rbx_modules.cpp                 manifesto: debugger (wave-ide), marketplace (wave-hub)
roblox/include/rbx_core.h                  declarações + RBX_VERSION 2.9.0
roblox/include/rbx_modules.h               register_debugger / register_market
roblox/build/build-host.bat                + rbx_debugger.cpp + rbx_market.cpp
roblox/build/build-ui.bat                  + rbx_debugger.cpp + rbx_market.cpp
roblox/tests/selftest.luau                 hv_version -> 2.9.0 (contagem 89 inalterada)
roblox/tests/…                            (nada removido)
roblox/tool/hub/marketplace/top_waves.luau (novo) módulo publicado no hub
roblox/tool/hub/marketplace/ghost.luau     (novo) mirror sobre estado replicado
roblox/tool/hub/marketplace/*.sha256       (novos) sidecars publicados
roblox/tool/baits/test_wave_premium.luau   (novo) Ace v1.1
roblox/tool/verify-wave.sh                 (novo) gate do v1.1
roblox/docs/WAVE-IDE-v1.1.md               (novo) laudo + refutação
```

## Upgrade

```
bash roblox/tool/verify-wave.sh      # 39 pass / 0 fail / 1 skip (skip = cliente sem DM)
bash roblox/tool/verify-prod.sh      # 228 pass / 0 fail
```