# HV-1 v1.6 — "Wave Platform" (Auto-Update, Wave Debugger, Wave Docs)

Data: 2026-11-17
Base: v1.5 (228/39/30/35/32/36 + 15). **Sem regressão:** as seis suítes anteriores seguem verdes;
gate novo `verify-harden.sh` **40 pass / 0 fail / 0 skip**.

## O que entra

### 1. Auto-Update (delta por chunk + integrity swap)
- Protocolo próprio, formato de linhas (`update/manifest.txt`): `version`, `sha256` do binário inteiro,
  `size`, `chunk=4096` e um hash por chunk; os chunks são servidos em `update/chunk/<i>`.
- O updater compara o binário local chunk a chunk e baixa **só o que diverge** — é o delta. Medido:
  patch de 1 byte (literal `1.6` -> `1.7`) em um binário de 525.312 B → **1 chunk de 129 = 4.096 B**.
- **Integrity swap:** o arquivo montado só é gravado se o sha256 do TODO bater com o manifesto; um chunk
  corrompido no caminho aborta com `SECURITY_VIOLATION: UPDATE_INTEGRITY_FAILED` e **nada é escrito**.
- O binário em execução não pode ser substituído (imagem mapeada): grava `<exe>.new` e o swap acontece
  **no próximo start** (`UPDATE_APPLY: swap concluido`), com rollback se o segundo rename falhar.
- Medido ponta a ponta: `hv_dr 1.6` → `--check-update` → `UPDATE_OK: -> 1.7, delta=4KB, integrity=OK`
  → próximo start aplica → `hv_dr 1.7` e sha idêntico ao candidato.
- `--check-update --dry-run` verifica e **não** escreve (um "check" não pode deixar um `.new` que troca
  o binário no start seguinte).

### 2. Wave Debugger (breakpoint por node)
- O Core Runtime gerado consulta `hv1.wavedbg.hit(kind, estado)` **antes** de cada primitiva; com
  breakpoint armado, o node **não executa** e o controle volta com o estado congelado.
- Medido: `DEBUGGER: paused at node 'teleport', state={x=0, y=100, z=0, lock=true}`; a telemetria prova
  que o node pausado não rodou (`teleport=0`) e que `resume()` executa (`teleport=1`).
- Semântica declarada: breakpoint **one-shot** (arma → para uma vez → desarma); `rearm()` rearma. Num
  laço cooperativo sem stepping real, "parar sempre" significaria parar a cada tick.

### 3. Wave Documentation (help contextual)
- Fonte única (`rbx_docs.cpp`) lida pelo painel (tooltip do node selecionado), pela CLI (`hv_dr --docs`)
  e pela API (`hv1.docs.for_node/all/tooltip`).
- `DOCS_OK: afk primitive, params={interval, action}, example={"kind":"afk","interval":5,"action":"jump"}`
  — linha exata do contrato, verificada no gate em três caminhos (CLI, API, painel).
- O painel desenha o tooltip do node selecionado e loga a mesma linha quando a seleção muda.

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.6 `verify-harden.sh` | **40 pass / 0 fail / 0 skip** |
| Gate v1.5 `verify-integ.sh` | **38 pass / 0 fail** (36 + 2 do fluxo do marketplace) |
| Gate v1.4 `verify-dist.sh` | 32 pass / 0 fail |
| Gate v1.3 `verify-secure.sh` | 35 pass / 0 fail |
| Gate v1.2 `verify-composer.sh` | 30 pass / 0 fail |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Delta do update | 4.096 B de 525.312 B (1 chunk de 129) |
| Swap | 1.6 -> 1.7 com sha idêntico ao candidato, em 2 starts |
| Pausa do debugger | node teleport, `state={x=0, y=100, z=0, lock=true}`, 0 execuções |
| Docs | 3 primitivas, linha + tooltip multi-linha (170 B) |
| Ace v1.6 | 20 PASS / 0 FAIL (blob 4485 B) |

## Correções nascidas da medição

1. **Patch de 1 byte virava 27% de delta** porque o candidato tinha um byte A MAIS (slice de 3 bytes
   substituído por 4): o "delta" medido era deslocamento, não mudança. Corrigido e o número real
   (1 chunk) passou a ser reportado.
2. **`--check-update` escrevia `.new`** — um comando de verificação deixava o binário para trocar no
   start seguinte (perigoso quando o manifesto é de outra build). Agora há `--dry-run`.
3. **`--version` consumia o update pendente** no meio do teste; a checagem de "antes do swap" passou a
   ser por hash.
4. **Chunk adulterado no teste era o chunk 0**, que não seria baixado (igual ao local) → o teste não
   media nada; agora ele corrompe o chunk que o updater realmente transfere (calculado).

5. **`publish("my_wave","1.0")` sem fonte falhava** (`MARKETPLACE_NO_BLOB`): o call do briefing só
   funciona depois de compor — agora o composer registra a última fonte composta por nome e o publish
   cai nela. Medido: `MARKETPLACE_OK: my_wave@1.0 published to global hub (4768 B)`.
6. **`require("hv1://marketplace/<nome>@<versao>")` era recusado** (`MARKET_BAD_SPEC`, `@` fora do
   alfabeto) e o caminho versionado era o plano. Corrigido: o nome aceita `@` e a resolução vai para
   `waves/<nome>@<versao>.luau` (o mesmo caminho que o publish usa). Medido:
   `MARKET_RESOLVED: marketplace/my_wave@1.1 -> 4.7KB blob`, sha do cache == publicado.

## Limites declarados

1. **Delta é por chunk fixo de 4 KB**, não diff semântico: uma mudança espalhada custa muitos chunks.
2. **Sem assinatura do manifesto**: o sha protege o transporte, não a origem — quem controla o origin
   controla a versão servida. Assinatura (chave pública) ficaria para uma PKI, que este repo não tem.
3. **Sem rollback automático** se o binário novo se recusar a rodar (o `.old` fica no disco para troca
   manual; o Integrity Verifier recusaria um binário que não confere com o baseline).
4. **Debugger é cooperativo e por node** (não há stepping por instrução nem inspeção de upvalues).
5. **Docs são estáticas** (tabela compilada), não geradas do código.
6. **`hv_dr.exe` não é bit-reprodutível** (sem `/Brepro`): hash informativo.

## Binários

```
mo-rbx-host.exe  aa9a27bff95a2f9bc79aac76153ee5e54bb3c886f296259464d7c2021c004f16
mo-rbx-ui.exe    c3d8ce826e80748c635eca2087b8f7c378ca8792967514eb4ed5b2ea183b9678
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        b9c752612383a30119ea8a41dd362d4f65005f148076185a2b631176cee373cd   (informativo)
```

## Arquivos

```
roblox/src/rbx_update.cpp       (novo)  manifesto por chunk, delta, integrity swap, dry-run
roblox/include/rbx_update.h     (novo)
roblox/src/rbx_wavedbg.cpp      (novo)  breakpoint por node, pausa, estado, resume (one-shot)
roblox/src/rbx_docs.cpp         (novo)  help contextual - fonte unica (painel/CLI/API)
roblox/include/rbx_docs.h       (novo)
roblox/src/rbx_composer.cpp             runtime chama wavedbg.hit + state_of(node)
roblox/src/rbx_platform_lua.cpp         hv1.update.* e hv1.docs.*
roblox/src/mo-rbx-host.cpp              --version + aplica update pendente no start
roblox/tool/probes/hv_dr.cpp            --check-update/--dry-run/--apply-update/--version/--docs + startup
roblox/tool/gen_update_origin.py (novo) gera origin de update (manifesto + chunks) para a bancada
roblox/tool/verify-harden.sh     (novo) gate v1.6
roblox/tool/baits/test_wave_hardening_v16.luau (novo) Ace v1.6
scripts/run_tests.sh                     roda as 8 suítes
roblox/docs/WAVE-HARDENING-v1.6.md (novo) laudo
```

## Upgrade

```
bash roblox/tool/verify-harden.sh     # 40/0/0
bash roblox/tool/verify-integ.sh      # 36/0/0
bash roblox/tool/verify-dist.sh       # 32/0/0
bash roblox/tool/verify-secure.sh     # 35/0/0
bash roblox/tool/verify-composer.sh   # 30/0/0
bash roblox/tool/verify-wave.sh       # 39/0/1
bash roblox/tool/verify-prod.sh       # 228/0/0
```
