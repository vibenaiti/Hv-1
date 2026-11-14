# PLANO v4 — executar scripts do Wave de forma nativa, no menor número de sessões

> Escrito 2026-11-14, após pesquisa de 4 frentes (cores open source, offsets/signatures, Wave+sUNC,
> rotas sem VM) e de 8 medições na bancada contra o cliente **vivo em jogo** (pid 21980,
> PlaceId `137629355240872`, GameId `10768652372`).
> Substitui o plano dos §4/§4.1 do `ESTIMATIVA-ENTREGA.md`. O handoff `HV-2-RESUME-v3.md` continua
> válido para tudo o que **não** é a rota de execução.

---

## 0. A decisão, em uma frase

**Matar o fork "VM Luau própria dentro do processo" (blocos B e C do plano antigo) e passar a rodar
na VM do próprio cliente** — exatamente o que os 4 geradores do RbxStu, o RobloxExecutor e o
TaaprWareV3 fazem. Nenhum executor auditado escreve VM própria, e a razão é estrutural: `getgc`,
`hookfunction`, `getconnections` e `debug.*` só têm semântica sobre o **GC e as closures do jogo**.
Uma VM nossa nunca chega a 100% por construção, porque os objetos que os scripts esperam não estão nela.

Isso muda o cronograma, não a meta: **99% UNC deixa de ser 24-34 sessões e passa a 8-14** (§3).

---

## 1. Evidência da mudança (o que foi lido em código, não em opinião)

7 repositórios auditados por clone + grep, não por README:

| repo | licença | último commit | estado | como pega o `lua_State` |
|---|---|---|---|---|
| RbxStu V1 | MIT | 2024-09-06 | arquivado | detour em função do Luau (`pseudo2addr`), rouba `L` do 1º call |
| RbxStu-V2 | — | 2024-12-05 | arquivado | `L->userdata->sharedExtraSpace->scriptContext` |
| RbxStu-V3 | Unlicense | 2025-01-31 | arquivado | `ScriptContext::getGlobalState(ctx,&id,&script)` por AOB |
| RbxStu-V4 | — | 2025-10-15 | arquivado | `WaitingHybridScriptsJob+0x1F8`; `DataModel=*(SC+0x50)` |
| RobloxExecutor | restritiva | 2026-10-17 | vivo | brute-force do campo cifrado em `ScriptContext+0..0x1000`, 4 operações |
| Xeno | Apache-2.0 | 2025-04-24 | vivo | não injeta: troca bytecode de corescript |
| TaaprWareV3 | Unlicense | 2024-09-15 | arquivado | `TaskScheduler->jobs->WaitingHybridScriptsJob->datamodel` |

O padrão de execução é **idêntico nos seis que executam**:

```
lua_newthread(L) -> [luaL_sandboxthread] -> SetThreadSecurity(nL, caps, identity)
-> luau_load(nL, chunkname, bytecode, size, 0) -> elevar caps do Proto/userdata
-> task_defer(nL)          // NÃO lua_pcall: task_defer dá permissão de thread
```

Dois fatos que o plano antigo não tinha e que sozinhos valiam a pesquisa:

1. **O bytecode tem de passar pelo encoder do cliente.** `BytecodeEncoder` remapeia opcode
   (`FinalOpcode = LookupTable[Opcode*227]` no RobloxExecutor; `*227` no TaaprWareV3). Bytecode
   saído de `Luau::compile` cru **não roda** — é a causa clássica de "o script carrega e não faz nada".
2. **Identity não vive no Proto.** Vive em `lua_State->userdata` (`RBX::ExtraSpace`):
   `contextInformation.identity` (u32) + `capabilities` (u64), e o Proto do closure recebe o ponteiro
   de caps. Sem isso o script roda com identidade 2 e falha em tudo que importa.

---

## 2. O que foi medido nesta sessão (números novos, com instrumento em repo)

Instrumento novo e reproduzível: **`roblox/tool/probes/aob_live.py`** (ctypes, sem dependência;
`info|dm|scan|strings`, saída JSON de uma linha). Todas as linhas abaixo saem dele ou de
`hv_probe`/MCP `hv2`.

**Binário em disco está cifrado — AOB estática é inútil.**

```
RobloxPlayerBeta.exe  145.312.208 B   .text vs=0x66167dc  entropia = 8.00
seções presentes: .byfron, tempest, CPADinfo
AOB "luaD_throw" no arquivo: 0 hits   AOB "getGlobalState": 0 hits
```

**Memória viva: layout fragmentado pelo Hyperion; leitura tem de ser por região.**

```
range do módulo: 3.525 regiões comprometidas | 1.801 legíveis = 79.241.216 B de 155.983.872 (50,8 %)
ReadProcessMemory de 1 MiB -> ok=0, n=114.688, err=299 (ERROR_PARTIAL_COPY)
=> varrer em chunks <= 1 MiB por região, nunca um buffer único
```

**Âncoras de VM localizadas na memória viva (0.747):**

| âncora | RVA medido | como |
|---|---|---|
| `luaD_throw` (Luau) | **0x266A470** (1 hit) | AOB do RbxStu-V2 (Unlicense), 41 bytes |
| `"bytecode version mismatch"` | **0x7419604** | busca de string em .rdata vivo |
| `"attempt to %s a %s value"` | 0x7419958 | idem |
| `"stack overflow"` | 0x7418E80 | idem |
| `"RSB1"` (container de bytecode do engine) | **0x68CD6B4** (estável: 3 leituras idênticas) | busca de string em memória viva |
| `getGlobalState` (AOB do RbxStu V3/V4) | **0 hits** | padrão é de Studio, não do cliente |

**Cadeia de jobs funciona e o offset do RbxStu V4 está morto:**

```
TaskScheduler = *(base + 0x8F1E408) = 0x21715F80A00
JobStart 0xC8 / JobEnd 0xD0 / JobName 0x18  ->  150 jobs lidos com nome
WaitingHybridScriptsJob #122 = 0x2174B0B6418     (#32 = 0x217191F1E18, DataModel de menu)
  job+0x198 = FakeDataModel 0x2172E0EE6D0
  job+0x1C0 = ScriptContext Instance 0x2173673D8D0   (*(+0x60) = DataModel)
  job+0x1F8 = 0x101                                <- offset do RbxStu V4 NÃO vale aqui
DataModel+0x440 (dump imtheo desta build) = 0x0     <- offset morto para ScriptContext
```

Cadeia do DataModel validada contra o jogo: `FakeDataModel 0x8F8E968 -> +0x1F8 -> DM 0x2172E0EE8C0`,
`PlaceId 137629355240872`, `GameId 10768652372`, `Workspace dm+0x168`.

**Ainda NÃO provado (honestidade):** o `lua_State` ainda não foi obtido. Testei 3 filtros
estruturais no `ScriptContext+0..0x600` (4 operações de decodificação × tt/mainthread/backref) e
**todos deram 0 candidatos legítimos** — os 17 "achados" da varredura ampla eram vetores que contêm
o ponteiro, não threads. Xref de `lea reg,[rip+d]` para as strings do Luau: **0 hits em 28 MB
executáveis** — precisa de análise de fluxo (rizin `axt` sobre dump), não byte-scan.

---

## 3. Cronograma novo (o antigo, para comparação)

| bloco | plano antigo | plano v4 | por quê |
|---|---|---|---|
| B — execução dentro do cliente | **VM própria**, 6-12 sessões | **VM do cliente**, 2-4 | 4 das 6 âncoras já caíram em ~40 min de bancada; o resto é offset |
| C — 78 nomes VM-bound | 10-20 sessões | **4-8** | implementar sobre o GC real; sem emular API do jogo, e o comportamento é o do próprio engine |
| D — cauda para 99 % | 6-10 | 2-4 | sUNC é 79 testes, não 83: superfície menor e documentada |
| E — anti-tamper/estabilidade | 3-6 | 2-4 | `--stage 3 --restore` já sobreviveu 18 min in-game; resta isolar a janela 3 s..65 s |
| **piso 75 %** | 18-26 | **6-10** | |
| **99 %** | 24-34 | **8-14** | |

Superfície medida da meta (contagens feitas em documento, não de cabeça):

```
sUNC  = 79 funções / 12 categorias (docs.sunc.io + repo sUNC-Utilities/docs)
        62/79 exigem VM in-process (78 %)
Wave  = 184 funções / 15 categorias (getwave.gg/documentation)
        110/184 exigem VM (60 %); 85 nomes do Wave não existem no UNC
benchmark público: Wave = 99 % UNC / 100 % sUNC (executors.online, 14/11/2026)
não existe nenhum shim/reimplementação da API do Wave no GitHub (47 repos = fork/malware/SEO)
```

Consequência: "compatível com Wave" = honrar os 79 nomes sUNC com semântica real + as tabelas extras
(`cache`, `crypt`, `actor`, `oth`, `http`, `Drawing`) + `gethwid`/`setthreadcontext`/`sethiddenstack`.

---

## 4. Plano de execução (ordem por custo/impacto)

### P0 — instrumento e âncoras — **FEITO nesta sessão**
`aob_live.py` + os 8 achados da §2. Nada a fazer.

### P1 — obter o `lua_State` (1 sessão, 3 rotas em paralelo barato)

- **R1 (preferida): decodificar o ponteiro do `globalState` no `ScriptContext` 0x2173673D8D0.**
  O dump do imtheo é inútil aqui (`+0x440` = 0) e o RbxStu V4 também (`job+0x1F8` = 0x101), então:
  varrer `SC+0x600..SC+0x1000` (ainda não varrido) e aceitar candidato **só** com 3 testes
  independentes: `tt == LUA_TTHREAD`, `global->mainthread == p`, e `gt` contendo um `TString` cujo
  conteúdo é `"game"`. Heurística de 1 teste é o que produziu os 17 falsos positivos de hoje.
- **R2 (independente de offset): detour em `lua_newthread`.** AOB publicado no RbxStu-V2
  (`48 89 5C 24 ? 57 48 83 EC ? 48 8B 51 ? 48 8B D9 48 8B 42 ? 48 39 42 48 72 07 B2 ? E8 ...`).
  Já temos o vetor de hook provado (`ff 25` + `--restore`). O 1º `lua_newthread` real entrega um `L`
  legítimo com o `global_State` do cliente. Custo: 1 scan + 1 hook. Não depende de ScriptContext.
- **R3: `luau_load` por fluxo.** Dumpar as 1.801 regiões legíveis para arquivo e rodar
  `rizin -a x86 -b 64` com base; `axt` na string 0x7419604. Byte-scan deu 0; análise de fluxo é o
  instrumento certo. Serve também para `task_defer` e `luau_execute`.

Critério de aceite P1: `aob_live.py state <pid>` imprime `state_va`, `global_va`, `mainthread_va` e
`game_global = true` — três testes independentes passando no mesmo ponteiro.

### P2 — encoder de bytecode (junto de P1)
Extrair a `LookupTable` do cliente e codificar um chunk de 3 constantes; aceite = `luau_load` devolve
0 (sem "bytecode version mismatch") **antes** de qualquer execução.

### P3 — identity e capabilities
Achar `ExtraSpace` (`L->userdata`) e os offsets `identity` (u32 ∈ {3,6,7,8}) e `capabilities` (u64
bitmask) por varredura da struct, não por offset herdado de build de Studio (o do RbxStu é de 2024).

### P4 — primeiro `print` dentro do cliente
`luau_load` + `task_defer`; aceite = a string aparece no `LogService` do próprio cliente e o processo
sobrevive 5 min com `--restore`.

### P5 — corpus + veredito do dono (métrica única; sUNC rebaixado a diagnóstico)
`verdict.py` congela o corpus por sha256 e registra, por script: `ran` (com evidência obrigatória
de log), `ui` e `feature` (veredito do dono). "Funciona" = os três. sUNC continua útil como
diagnóstico de superfície, mas **não** é fonte de verdade — ver §8.

### P6 — só então a cauda (getgc/hookfunction/getconnections completos)

---

## 5. O que NÃO fazer (medido, para não repetir)

1. Não escrever VM Luau própria para "ser nativo" — 0 de 7 executores fazem isso; não chega a 100 %.
2. Não escanear AOB no `.exe` em disco — `.text` cifrado, entropia 8.00, 0 hits (medido).
3. Não reusar `DataModel+0x440` nem `WaitingHybridScriptsJob+0x1F8` desta build (medido: 0x0 e 0x101).
4. Não usar MinHook no alvo (RWX negado + trampolim ±2 GB) — continua valendo do handoff v3.
5. Não concluir "hook quebrado" com `delta=0` sem checar janela/foco.
6. Não declarar lua_State achado com um único teste estrutural — foi o que gerou 17 falsos positivos.

## 6. Pontos fracos deste plano (auto-declarados)

- P1 ainda **não** tem `lua_State`: a rota R1 pode falhar como as 3 tentativas de hoje, e aí o
  caminho crítico é R2/R3 (mais uma sessão de custo cada, em paralelo).
- O mapa "78 nomes VM-bound" veio de classificação por nome de função em documento, não de
  instrumentação do binário: pode haver função na lista que na prática é host-side e vice-versa.
- O encoder `*227` foi lido no código de dois projetos de terceiros; **não** foi verificado contra o
  bytecode desta build (0.747) — a tabela pode ter mudado.
- Benchmarks de mercado (Wave 99/100) são auto-relato de terceiro, não auditoria que eu tenha rodado.

---

## 7. Adendo medido — 2026-11-14, segunda rodada (pid 13944)

O cliente **reiniciou** entre as duas rodadas (21980 → 13944). Duas conclusões que economizam uma sessão:

1. **Âncoras são estáveis por build, não por processo.** Com o pid novo, `luaD_throw` caiu no
   **mesmo RVA 0x266A470** e a string em **0x7419604**; `module_base` idêntico (`0x7FF6A8AE0000`).
   Logo o RVA de símbolo pode ser pinado por build no header, e a varredura só precisa refazer os
   ponteiros (DataModel e derivados), que mudam a cada processo.
2. **Duas rotas morreram na medição (não repetir):**
   - AOB de `lua_newthread` do RbxStu-V2 (77 bytes): **0 hits** — o padrão é de Studio/outra build.
   - **Contagem de string em memória viva não é hash de build.** Do `RSB1` só `0x68CD6B4` é estável
     (3 leituras idênticas); os outros dois RVAs vistos no processo anterior (0x42C66BF, 0x42C7D18)
     **não reproduziram**. Regra: usar *existência* da string como âncora, nunca a contagem.
   - Xref da string `0x7419604`: **0** instruções `lea reg,[rip+disp32]` apontando para ela **e 0**
     qwords iguais ao endereço dela nas três rodadas (76-79 MB lidos por rodada, ~1.780 chunks de
     1 MiB, 46-52 mil âncoras `48 89 5C 24`), então a string é referenciada de uma página que não
     lemos ou por tabela não resolvível por byte-scan → R3 exige **desmontagem real** (rizin sobre
     dump), não scan.

Consequência para o plano: P1 passa a ter 4 rotas, na ordem abaixo, e a regra de parada é
**2 sessões em P1**; se nenhuma rota entregar `state_va` validado, a decisão volta para você com
os números de cada rota, sem inventar caminho.

| rota | o que faz | custo | risco |
|---|---|---|---|
| **R0** | portar a técnica `KiGetLuaState` do RobloxExecutor (brute-force do campo cifrado no `ScriptContext`, sem signature; alvo dele é Luau 0.741, uma build atrás) | 1 sessão | licença restritiva → **técnica, não código**; campo pode ter mudado |
| **R1** | decodificar `globalState` dentro de `ScriptContext` 0x2173673D8D0, varrendo 0x0..0x2000 e validando com **3 testes** (`tt==LUA_TTHREAD`, `global->mainthread==p`, `gt` contém `TString "game"`) | 1 sessão | já falhou 1× com 1 teste só |
| **R2** | hook na função de GC do Luau (`luaC_step`, chamada ~60 Hz pelo job `LuaGc` já localizado): o `rcx` do call é um `lua_State*` real; dispensa offset e signature | 1 sessão | precisa achar `luaC_step` (mesmo problema do R3) |
| **R3** | dump das 1.801 regiões legíveis → `rizin -b 64 -m <base>` + `axt` na string 0x7419604 → `luau_load`, `task_defer`, `luaC_step` | 1 sessão | `aaa` em ~28 MB é caro; dá para limitar com `af` por função |

Observação de bancada: o job `LuaGc` (0x2174B0B6818 na sessão anterior) e o `ScriptContextTaskQueue`
são os dois pontos onde um ponteiro de VM tem de existir em qualquer arquitetura que a Roblox use —
é por eles que R2/R1 devem começar, não pela varredura cega do heap.

---

## 8. Métrica de verdade — decisão do dono (2026-11-14)

**Fonte de verdade = execução de script externo com veredito do dono.** Número de nomes de API
(UNC/sUNC) e benchmark de mercado deixam de valer como resultado: medem *presença de função*, não
*script funcionando*. Fica valendo a regra:

```
funciona  ==  ran AND ui AND feature
  ran      script carregou e executou            (evidência: arquivo de log, não vazio)
  ui       a GUI do script apareceu na tela      (veredito do dono)
  feature  uma feature declarada do script fez o que devia   (veredito do dono)
```

Qualquer coisa abaixo disso é estado nomeado (`nao_roda`, `roda_sem_ui`, `roda_sem_feature`), não
sucesso. Em particular, o antigo "11/19 carregaram e iniciaram" do `tool/corpus/README.md` **não**
conta como funcionar: 11 é só `ran` medido pela máquina, sem `ui` nem `feature`.

### Instrumento

`roblox/tool/corpus/verdict.py` (sem dependência; roda no python do Blender):

```bash
python verdict.py freeze                      # congela o corpus por sha256
python verdict.py pending                     # o que ainda não tem veredito
python verdict.py record --name 2.lua --ran yes --ui yes --feature yes \
       --evidence C:/hv/logs/2.lua.txt --note "menu abriu, teleport ok"
python verdict.py report [--json]             # N de 24 FUNCIONA + tabela por script
```

Travas medidas (todas recusam, com exit 2 ou 3):

| tentativa | resultado |
|---|---|
| nome fora do corpus congelado | exit 2 |
| `ran=yes` sem `--evidence` | exit 2 |
| `--evidence` inexistente | exit 3 |
| `--evidence` com 0 byte | exit 3 |
| `ui=yes` com `ran=no` | exit 2 |
| `feature=yes` com `ui=no` | exit 2 |

Ou seja: não existe "acho que rodou". O ledger é append-only (`C:\hv\verdicts\verdicts.jsonl`), a
última linha de cada script vence, e o manifesto é `C:\hv\verdicts\corpus.json`.

### Estado medido do corpus (freeze de 2026-11-14)

```
24 scripts .lua | 6.383.334 B | menor 6.554 B | maior 2.899.496 B
FUNCIONA 0 de 24 (0,0 %)  | sem_veredito 24
```

Origem: 19 scripts da família `RayVoid_Scripts` + 5 alvos de biblioteca (Rayfield, WindUI,
RayVoid, moonhook-arsenal) — a mesma classe que usuário de Wave roda.

### Como o veredito entra no ciclo

1. Eu executo, capturo o log e registro `ran` (nunca sem evidência).
2. Eu digo a você **qual script, qual feature** e peço o veredito: *a UI apareceu? a feature X fez
   o que devia?* — uma linha por script.
3. Só depois disso o script muda de estado no `report`. Sem o seu veredito ele fica `roda_sem_ui` /
   `roda_sem_feature`, nunca `FUNCIONA`.

Consequência para o cronograma: o gate deixa de ser "passar em N nomes de API" e passa a ser
"aumentar `FUNCIONA` de N em 24 com veredito seu". Um script que roda com a UI mas quebra a feature
conta como `roda_sem_feature` e vale menos que um script menor que funciona inteiro.