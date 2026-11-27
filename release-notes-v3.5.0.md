# HV-2 v3.5.0 — P1.1 fechado: o `lua_State` do cliente, medido e validado

Data: 2026-11-15 · cliente 0.747.0.7471481 / `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1`

Release **sem mudanca de compilacao** (nenhum .c/.cpp/.h do painel/CLI foi tocado): entrega
instrumento + offsets medidos + especificacao da cadeia. Os tres binarios sao os mesmos da v3.4.2 —
os hashes abaixo foram reconferidos depois desta release pelo `verify-all.sh` (build roda, imprime o
proprio SHA-256, e ele bate com o binario em uso).

## O que esta release entrega

1. **P1.1 (o marco que faltava) fechado**: o `lua_State` do cliente e' obtido por leitura, sem
   injecao, e passa em **5/5 testes independentes**, reproduzido em 3 execucoes.
2. Instrumento novo `roblox/tool/probes/findstate.py` (out-of-process, read-only, JSON unico).
3. `roblox/docs/VM-P1-lua_state.md` — a cadeia de struct medida, a proveniencia de cada RVA, a
   bateria de aceitacao com as contagens por etapa, e o **negativo medido** do encoder.
4. `roblox/include/rbx_offsets_luau.h` — os deslocamentos de `lua_State`/`global_State`/
   `RobloxExtraSpace`/`LuaTable` desta build, para o modulo in-process de P1.3/P1.4 consumir.
5. `verify-all.sh` compila tambem os 4 scripts de sonda (antes so 2) e para de afirmar "corpus 28
   scripts" (contava `.lua` e ignorava `.luau`; agora conta arquivos com as duas extensoes e diz
   que o numero de scripts e' o do ledger). A checagem do CLI deixou de ter o place id **constante**
   no script (o cliente fica na tela inicial com `PlaceId=0` parte do tempo, e isso derrubava a
   verificacao sem que nada tivesse regredido): agora exige `W=Workspace C=1` e que o `game.PlaceId`
   que o CLI le seja **igual ao da sonda independente** (`aob_live.py dm`) no mesmo pid. Esperado:
   **17 PASS / 0 FAIL**.

## Reprodutibilidade em processo novo

Depois desta release o cliente reiniciou (pid 20520, base `0x7FF6A8AE0000` reutilizada, `PlaceId=0`).
O mesmo `findstate.py` fechou **5/5 outra vez** em 2,56 s (2,32 GiB de heap, 4 VMs encontradas, mesma
estrutura) — confirma o que a regra de offsets exige: **RVA e' por build, ponteiro e' por processo**.

## Numeros medidos (pid 13664, base `0x7FF6A8AE0000`)

```
escopo varrido            MEM_PRIVATE: 1109 regioes / 2.845.442.048 B (2,65 GiB) em 3,6-3,7 s
T1 byte tt == "thread" (calibrado em luaT_typenames, valor 9)          260.841 candidatos
T2 *(*(L+0x60)+0x1E0) == L   (global_State.mainthread volta para L)               4
T3 *(L+0x78) e' LuaTable(tt=6) e resolve game/workspace/Instance/task/...          4
T4 ExtraSpace->Shared->scriptContext == ScriptContext do WHSJ (job+0x1C0)         4
T5 global - L == 0x90 (assinatura de LG{lua_State;global_State})                   4
=> 5/5 PASS, 3 execucoes, mesmo state_va/global/gt, chaves de gt identicas
```

`gt` do estado escolhido resolveu: `game, workspace, Instance, task, script, Enum, CFrame, Vector3,
Color3, require, typeof, print` (256 nos).

## Duas descobertas que corrigem o plano do handoff v4

1. **O heap do Luau nao esta na imagem do modulo.** Varrer `[base, base+size)` devolve 0 candidatos
   legitimos. Sem escopo `MEM_PRIVATE` no espaco de endereco inteiro, P1.1 nao fecha. Isto invalida
   a rota "varrer ScriptContext+0..0x1000" como *unico* caminho.
2. ~~A lei de encoding `finalOpcode = lookup[opcode*227]` nao descreve esta build.~~ **ERRADO — ver
   v3.5.1.** A lei FOI derivada e provada em `opcodes_verify.py`: `encoded = L[(op*227) & 0xFF]`,
   `op = D[encoded]`, com unicidade de k=227 sobre todos os multiplicadores impares. O "negativo"
   desta release veio de testar as duas formas ingenuas (`L[i]==(i*227)&0xFF`, `D[L[i]]==i`), que
   dao falso porque a multiplicacao esta' no indice de L. Corrigido na v3.5.1, com o instrumento
   que decide a questao.

## Dados de P1.3 ja medidos (deixa de ser chute)

Lista intrusiva de ExtraSpaces do estado do jogo, 64/64 membros amostrados:

```
identity.type == 3                       (64/64)
capabilities == 0x303FFFFFFFFFFF0B       (64/64)
container: campo de contagem == 5187 == Shared.threadCount
```

Os valores-alvo de P1.3 sao esses, medidos no proprio cliente — nao um `u32 em {3,6,7,8}` chutado.

## Ponto fraco declarado

Existem **duas** `lua_State` legitimas ligadas ao ScriptContext do jogo (threadCount 5187 e 2239
nesta sessao) e o instrumento nao decide qual o engine resume. Em P1.4 a escolha deve ser do engine
(hook em `whjs_step` RVA `0x43B00A0`), nao uma aposta. Tambem `loadsafe` (RVA `0x2691BD0`) e
`GetLuaStateForInstance` (RVA `0x148E350`) caem em pagina NAO legivel nesta sessao: **nao medidos**.

## Known issues (inalterados)

1. `FUNCIONA` = 0/38. `Instance.new` continua sendo o bloqueio unico do projeto do dono e do ESP.
2. `BrickColor.Color` sintetico; `CFrame` sem rotacao; `Enum` sintetico.
3. `CollectionService` so ve tags criadas por nos.

## Hashes (emitidos pelas proprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `8877ea20aa4f0cadb2bc446163e7641c71ecbf44d7f87596f06f6933501cc210` |
| `C:\hv\mo-rbx-ui.exe` | `f2d36fa4dba4478948b17c2a2d07bcd86902055cf069d052a2e1095eb8ae0a94` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificacao: `NOTES=release-notes-v3.5.0.md bash roblox/tool/verify-all.sh`.
