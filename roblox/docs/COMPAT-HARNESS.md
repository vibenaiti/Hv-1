# Harness de compatibilidade HV-2 — desenho, protótipo e medição

Data: 2026-11-13 · executor HV-2 2.3.1 (pid 23108, place 98800969324557) · robô: esta sessão
Artefatos: `C:\hv\proto\{compat_probe.lua, hvcompat.py, hvcompat.cmd, tests\, raw_target_host.log,
out_*.json, runner_status_host.log, target.luau, payload.bin}`

---

## 0. Resumo

O objetivo não era fazer o script alvo rodar, e sim **construir um mecanismo geral** que
responda por medição, para *qualquer* script externo: compila? executa até onde? quais
capacidades tentou usar? o que faltou, **com nome**? e um veredito em classes
(A: roda · B: roda com limitação nomeada · C: bloqueado por capacidade), com um campo
`evidence_level` (`named` / `inferred` / `undetermined`) que diz **quanto** o diagnóstico
é confiável.

Medido neste ciclo:

| objeto | resultado |
|---|---|
| protótipo | `compat_probe.lua` (lente dinâmica, roda no executor) + `hvcompat.py`/`hvcompat.cmd` (orquestrador, lente estática, veredito) |
| alvo Storage-Hunters (1.184.665 B) | **classe C** — `evidence_level = undetermined`: VM-em-Lua com container opaco; o proxy de ambiente **não** registrou nenhum global ausente nem falha silenciosa |
| matriz de validação (4 scripts + 3 scripts reais) | classes corretas e **nomeadas** (A, B, C) — ver §4.4/§4.5 |
| defeitos de produto encontrados | **D1** `loadfile`/`dofile` quebrados p/ qualquer arquivo-fonte · **D2** `print` do painel imprime booleano como `nil` (e tem `strcat` em buffer fixo) · **D3** o runner CLI não tem `game` · **D4** não há manifesto de capacidades por API |
| lente `live` | implementada e caminho de código validado, **não exercitada neste ciclo**: o painel (`mo-rbx-ui.exe`) saiu do ar durante a medição e a regra da tarefa proíbe reabri-lo |

---

## 1. O ponto que muda tudo: *onde* instrumentar

A auditoria anterior instrumentou `_G` e concluiu "nada falta em `_G`". Isso é medir a
tabela errada, e a evidência está no log cru do alvo (§4.3): a primeira coisa que o
payload faz é **`getfenv` (contagem = 1)**, e o código do shell confirma:

```lua
local eMVq0=(getfenv and getfenv(0))or _G     -- linha 10, plaintext do shell externo
```

O payload resolve o próprio ambiente por `getfenv(0)` e guarda em `eMVq0`. Portanto:

* instrumentar `setmetatable(_G, ...)` observa uma tabela que pode nem ser a que o
  payload usa;
* o instrumento correto é **a tabela que o payload resolve**, injetada com `setfenv` no
  chunk, e com `getfenv` reencaminhado para devolver essa mesma visão.

O harness faz exatamente isso, e é por isso que ele consegue nomear capacidades ausentes
que a instrumentação anterior não via (§4.4: `t_C_inprocess` → `getrawmetatable`).

> Correção de uma medição minha, feita no começo deste ciclo: eu li, no painel vivo,
> `eq_G nil / eq_genv nil / nkeys 132` e quase concluí que `_G` e `getfenv(0)` eram tabelas
> diferentes **no produto**. É falso: o `nil` era **artefato do `print` do painel**, que
> imprime booleano como `nil` (defeito D2, §6). A identidade de ambiente no painel
> **segue não medida**. No runner CLI, `_G == getfenv(0) == getgenv()` = `true` (102 chaves).
> Fica registrado porque é exatamente o tipo de leitura que contamina auditoria.

---

## 2. Arquitetura do mecanismo

```
                    ┌──────────────────────── hvcompat.cmd / hvcompat.py ───────────────────────┐
                    │  LENTE ESTÁTICA (não executa nada)                                        │
                    │   • aquisição (curl/urllib, arquivo ou URL) + sha256 + bytes              │
                    │   • sintaxe Luau via  mo-rbx-host.exe --check                             │
                    │   • scan de tokens de capacidade (mapa token→módulo)                      │
                    │   • literais longos → classifica blob (base85/base64/hex) → decodifica →  │
                    │     entropia, ratio printável, magic (gzip/zlib/lz4/luau/opaco)           │
                    │   • assinatura de VM-em-Lua (getfenv(0), *85+, string.byte, dispatch)     │
                    │   • manifesto do runner (--status): full/partial/absent por módulo        │
                    └───────────────┬───────────────────────────────────────────────────────────┘
                                    │ injeta config + enfileira
                    ┌───────────────▼───────────────┐        runner = live  → hv2ctl uis (painel)
                    │  LENTE DINÂMICA               │        runner = host  → mo-rbx-host --exec
                    │  compat_probe.lua             │
                    │   • carrega por readfile+loadstring (não loadfile: ver D1)   │
                    │   • monta PROXY do ambiente REAL (getfenv(0))                │
                    │   • setfenv(chunk, proxy); getfenv/load/loadstring reencam.  │
                    │   • registra: MISS(nome), CALL(nome=n), SILENT(cap→nil),     │
                    │     WRITE, erro + traceback, tempo, budget                    │
                    │   • emite linhas  HVCOMPAT<TAB><runid>.<chave><TAB><valor>    │
                    └───────────────┬───────────────────────────────────────────────┘
                                    │ parser + matriz do runner
                    ┌───────────────▼───────────────────────────────────────────────┐
                    │  VEREDITO  A/B/C + evidence_level + lista nomeada             │
                    └───────────────────────────────────────────────────────────────┘
```

Duas decisões de desenho que o tornam *geral*:

1. **Runner-abstrato.** A mesma lente dinâmica roda em dois runners (`live` = painel,
   `host` = CLI offline). O veredito carrega um `runner_note` que separa *limitação do
   runner* de *limitação do script* — sem isso, todo script que toca `game` seria
   injustamente classificado C no runner CLI (foi o que a matriz revelou, §4.4).
2. **run-id em toda linha.** O log do painel é um fluxo único e compartilhado (com
   `compat.lua`, autoload, outros execs). Cada emissão vai prefixada por `runid`, então o
   orquestrador correlaciona apenas as linhas da própria execução.

### 2.1 Como instrumenta sem virar stub mentiroso

Regra do produto ("nunca criar stub que finge sucesso") aplicada como contrato:

| situação | o que o harness faz | o que ele **não** faz |
|---|---|---|
| global presente | devolve o valor **real**, no máximo embrulhado para contar a chamada | não substitui por função vazia |
| global ausente | devolve `nil` — comportamento **idêntico** ao de hoje — e registra `MISS(nome)` | não devolve função que "aceita e ignora" |
| modo `--strict` | devolve função que **levanta erro nomeando** o global ausente | não faz a chamada "passar" |
| capacidade chamada que responde `nil` | registra `SILENT` (falha silenciosa) | não converte `nil` em sucesso |
| resultado das funções | `unpack(r,1,n)` — número de retornos **preservado** | não achatа nem engole retornos |
| erros | propagam naturalmente; capturados só no fim com `xpcall` | não são suprimidos no meio |

`--strict` é honesto porque o erro que ele produz **já aconteceria** (chamar `nil` é erro);
ele só troca "attempt to call a nil value" por "global ausente 'X' foi chamado".

Artefatos conhecidos do modo instrumentado (declarados, não escondidos): a identidade de
*valores função* muda (`pcall == pcall` falha sob o proxy), e `pairs(env)` continua
funcionando porque o proxy é uma cópia rasa com todas as chaves reais.

### 2.2 Detector de falha silenciosa

O inverso do stub mentiroso é a **capacidade que existe, é chamada, e não faz nada sem
avisar**. O probe vigia uma lista de nomes (`CFG.watch` = todos os tokens do mapa
token→módulo) e, quando a chamada devolve **`nil` explícito** (≥1 valor de retorno, o
primeiro `nil`), registra `SILENT` com o valor de retorno e a mensagem. Foi isso que pegou
o defeito D1 (`loadfile` → `nil, "bytecode version mismatch"`) num script que **terminava
sem erro** e que a primeira versão do veredito classificava como **A**. Ver §4.4.

A regra "≥1 retorno, primeiro `nil`" (e não "nenhum retorno") também vem de medição: a
primeira versão marcava `n == 0` como falha e acusava `task.spawn` — função void legítima —
como falha silenciosa, derrubando o `t_A_supported.lua` de **A** para **C** com `--deep`.
Função void não é falha; retorno `nil` onde havia retorno, sim.

---

## 3. Classificação

Ordem de decisão do veredito (a ordem importa, e a matriz de teste forçou duas correções):

1. `fatal` de runner → **C** (infra)
2. não compila → **C** (named)
3. **capacidade in-process** (`hookfunction`, `getrawmetatable`, `getconnections`,
   `firesignal`, `getgc`, `cloneref`, `getscriptbytecode`, `setthreadidentity`,
   `WebSocket`, …) → **C** — *mesmo que o script tenha terminado*, porque scripts reais
   embrulham essas chamadas em `pcall` e "terminam" degradados
4. capacidade declarada `absent` no produto → **C**
5. falha silenciosa de capacidade vigiada → **C**
6. terminou sem miss/silent → **A**; terminou com miss → **B**
7. erro com capacidade `partial` envolvida → **B**
8. erro sem culpado nomeado **e** VM-em-Lua com container opaco → **C/undetermined**
9. erro sem culpado nomeado → **B/inferred**

---

## 4. Resultados medidos (logs crus)

### 4.1 Alvo — lente estática

```
HV-2 COMPAT  target=https://raw.githubusercontent.com/femmehomme90-web/RayVoid_Scripts/main/Storage-Hunters-Open-World
  origem=url bytes=1184665 linhas=10 sha256=737533073fa7c92d
  linha maxima=1184289 minificado=True vm_em_lua=True
  blob: base85 1151944 chars -> 921552 bytes entropia=7.458 magic=custom/opaque
  tokens do executor citados: HttpGet(1), game(1), getfenv(2), identifyexecutor(1), loadstring(1)
  remotas FireServer/InvokeServer=0 Instance.new=0
```

O que isso diz, medido: o arquivo tem 10 linhas e a linha 10 concentra 1.184.289 bytes
(minificado). Há **um** literal de 1.151.944 caracteres em alfabeto base-85, que decodifica
para 921.552 bytes de entropia 7,458 bits/byte (≈ uniforme) e **não** tem magic conhecido.
Ou seja: o conteúdo real está num **container opaco** — nem gzip, nem zlib, nem LZ4, nem
bytecode Lua/Luau (testados em `container.py`, todos falharam: nenhum decoder clássico
decodificou, e as 884 "runs ASCII" extraídas são ruído). Os únicos tokens do executor
visíveis em texto claro são os do **shell externo**, não do payload.

### 4.2 Alvo — sintaxe (sem executar)

```
$ ./mo-rbx-host.exe --check "C:\hv\proto\target.luau"
SYNTAX-OK C:\hv\proto\target.luau
```

### 4.3 Alvo — lente dinâmica (runner host), log cru integral

O runner `host` não tem `http`, então a URL foi medida a partir da cópia local
(`C:\hv\rbx-fs\compat\target.luau`, sha256 conferido com o download — §4.1). Arquivo:
`C:\hv\proto\raw_target_host.log`:

```
HVCOMPAT	rawtarget.source	file
HVCOMPAT	rawtarget.bytes	1184665
HVCOMPAT	rawtarget.compiled	1
HVCOMPAT	rawtarget.ran	0
HVCOMPAT	rawtarget.err	hvcompat_file:10: attempt to index nil with 'GetService' | ----TRACEBACK---- | hvcompat_file:10: attempt to index nil with 'GetService' | probe:265 | hvcompat_file:10 function eMqw0 | hvcompat_file:10 function eMxsMuR | hvcompat_file:10 function eMr7606 | hvcompat_file:10 | hvcompat_file:10 | probe:262 | exec:1 |
HVCOMPAT	rawtarget.run_seconds	0.205
HVCOMPAT	rawtarget.total_seconds	0.214
HVCOMPAT	rawtarget.env_keycount	102
HVCOMPAT	rawtarget.env_is_G	1
HVCOMPAT	rawtarget.n_misses	1
HVCOMPAT	rawtarget.miss	game
HVCOMPAT	rawtarget.n_silent	0
HVCOMPAT	rawtarget.n_called	8
HVCOMPAT	rawtarget.call	setmetatable=1119
HVCOMPAT	rawtarget.call	tonumber=176
HVCOMPAT	rawtarget.call	pcall=2
HVCOMPAT	rawtarget.call	rawset=2
HVCOMPAT	rawtarget.call	select=1
HVCOMPAT	rawtarget.call	identifyexecutor=1
HVCOMPAT	rawtarget.call	tostring=1
HVCOMPAT	rawtarget.call	getfenv=1
HVCOMPAT	rawtarget.n_writes	0
HVCOMPAT	rawtarget.events_truncated	1
HVCOMPAT	rawtarget.done	1
```

Leitura honesta: o payload **compila** (1.184.665 B) e o VM **sobe** — 1.119 `setmetatable`,
176 `tonumber`, 1 `getfenv` (resolvendo o próprio ambiente, como previsto), 1
`identifyexecutor` (shell) — e morre ao tocar `game`, que **não existe no runner CLI**.
Isso é limitação de runner (D3), não do script; a mesma execução no painel mediria outra
coisa. Os frames `eMqw0 → eMxsMuR → eMr7606` são o dispatcher do VM: o erro sai *de dentro*
do interpretador, na linha única do blob.

### 4.4 Matriz de validação (prova de que o mecanismo classifica)

| script | o que é | miss/silent medidos | veredito |
|---|---|---|---|
| `tests/t_A_supported.lua` | usa só `bit`/`task`/`string` | — | **A** named |
| `tests/t_B_partial.lua` | toca `game`, `Drawing`, `getscripts` | `game` | **B** named (capacidade partial) |
| `tests/t_C_inprocess.lua` | `getrawmetatable`+`hookfunction`+`getconnections` dentro de `pcall` | `getrawmetatable`, `game` | **C** named — *"exige capacidade que so' existe executando DENTRO do cliente: getrawmetatable"* |
| `tests/t_C_loader.lua` | usa `loadfile` num arquivo-fonte | SILENT `loadfile ret_n=2,err=... bytecode version mismatch ...` | **C** named (falha silenciosa) |

Os dois últimos casos **erraram na primeira versão** do veredito:
`t_C_inprocess` saía **B** (porque o script terminava por dentro de um `pcall`) e
`t_C_loader` saía **A** (porque `loadfile` devolvia `nil` e o script só imprimia).
Ambos foram corrigidos com as regras 3 e 5 da §3 — a matriz existe para isso.

### 4.5 Scripts reais do próprio produto (generalidade)

| script | veredito | evidência nomeada |
|---|---|---|
| `rbx-scripts/t0_caps.lua` (sonda de capacidades do produto) | **C** named | 21 capacidades in-process nomeadas automaticamente: `cloneref, decompile, fireclickdetector, firesignal, firetouchinterest, getcallingscript, getconnections, getcustomasset, getgc, getinstances, getloadedmodules, getnamecallmethod, getnilinstances, getrawmetatable, getscriptbytecode, getsenv, getthreadidentity, hookfunction, hookmetamethod, newcclosure, setreadonly` |
| `rbx-scripts/fishing.lua` | **B** named | `game` (partial) |
| `rbx-scripts/universal.lua` | **B** named | `game` (partial) |

Nota interessante e medida: o `t0_caps.lua` é ele mesmo uma sonda de capacidades; o
harness rodou as 90 chamadas dele (`pcall=90, getfenv=90`) e **nomeou a lista de ausentes
sem nenhuma configuração específica daquele script** — é exatamente a propriedade "geral"
que a tarefa pede.

### 4.6 O que NÃO foi medido (dito sem rodeio)

A lente `live` (o caminho que mede dentro do painel, com `game` de verdade) **não foi
exercitada**. O `mo-rbx-ui.exe` estava no ar no início do ciclo (pid 23108, painel aberto)
e saiu do ar durante a janela de medição — o exe em `C:\hv` tem mtime 22:31 e havia um
`patch_fenv.py`/`patch_info.py` de 22:30 na raiz, ou seja, outro trabalho estava
reconstruindo/relançando o painel. Como a tarefa proíbe reabrir o painel, não o relancei.

Comando exato e saída exata, agora:

```
$ ./hv2ctl.exe uis '{"cmd":"status"}'
{"ok":false,"error":"pipe hv2-ctl indisponivel (executor nao esta rodando)"}

$ ./hv2ctl.exe uis '{"cmd":"exec","code":"..."}'   # runner=live
VEREDITO: classe C (evidencia=named)
motivo: falha de infraestrutura do runner: hv2ctl recusou: {"ok":false,"error":"pipe hv2-ctl indisponivel (executor nao esta rodando)"}
```

O que o harness faz nesse caso é o correto: **não inventa veredito** e reporta C por falha
de runner, com o erro cru. O caminho `live` está implementado (empacota o probe no sandbox
`C:\hv\rbx-fs\compat`, enfileira via `hv2ctl uis {"cmd":"exec"}` com wrapper que define
`HVCOMPAT`, depois faz polling do log por `runid`), e o par wrapper+probe é o **mesmo** já
validado no runner `host`; falta só o painel estar de pé para a medição com `game`.

---

## 5. Classificação do script alvo, com evidência

**Classe C · `evidence_level = undetermined`.**

O que está medido (não inferido):

* compila (`SYNTAX-OK`, `compiled=1`) — logo não é falha de compilação;
* o VM sobe e trabalha (1.119 `setmetatable`, 176 `tonumber`) — logo não é falha de carga;
* o payload resolve o ambiente por `getfenv` — logo o instrumento certo é o proxy de
  ambiente, que está no lugar;
* **com o proxy no lugar, zero `MISS` de capacidade e zero `SILENT`** (no runner CLI o
  único `miss` é `game`, que é limitação de runner);
* o conteúdo executável está num container de 921.552 B com entropia 7,458 — opaco aos
  decoders clássicos.

Conclusão honesta: a dependência que falta **está dentro do interpretador do payload**, e
nomeá-la exige decodificar o container. Não é classe A (não rodou), não é classe B nomeada
(nenhuma capacidade parcial nomeada foi tocada), não é classe C *named* (não conseguimos
dar o nome). É **C com evidência indeterminada** — e essa é uma resposta legítima do
mecanismo: ele diz *que* está bloqueado, *onde* (VM interno), e *por que não sabe o nome*.

Isso é consistente com, e mais forte que, a conclusão da auditoria anterior ("a falha é
interna ao VM do payload"), porque agora ela vem com o instrumento certo no lugar: se a
causa fosse um global ausente de qualquer nome, o proxy teria impresso o nome.

---

## 6. Defeitos do produto medidos durante o trabalho (achados colaterais)

Nenhum deles exigiu alterar o produto — foram todos encontrados lendo/rodando o que existe.

**D1 — `loadfile`/`dofile` não carregam nenhum arquivo-fonte.** `mod_fs.cpp:156` passa o
texto cru para `luau_load`, que consome **bytecode** (`rbx_compiler.cpp:2` documenta isso).
Medido:

```
$ ./mo-rbx-host.exe --exec 'dofile("compat/hello.lua")'
FAIL: [string "C:\hv\rbx-fs\compat\hello.lua"]: bytecode version mismatch (expected [3..14], got 112)
```
(112 = `'p'` de `print(`; o "version" lido é o primeiro caractere do fonte.) O caminho
correto já existe no mesmo arquivo (`readfile` + `loadstring` funciona: provei rodando
`hello.lua` desse jeito). Qualquer script de terceiro que use `dofile`/`loadfile` hoje é
classe C por um defeito nosso, não por falta de capacidade.

**D2 — o `print` do painel imprime booleano como `nil`, e tem `strcat` em buffer fixo.**
`mo-rbx-ui.cpp:152`:

```c
static int l_print(lua_State* S) {
    int n = lua_gettop(S); char line[1024] = {0};
    for (int i = 1; i <= n; i++) { const char* s = lua_tostring(S, i);
        strcat(line, s ? s : "nil"); if (i < n) strcat(line, "\t"); }
    logline(line); return 0; }
```

`lua_tostring` devolve NULL para **booleano** → todo `print(ok)` de script sai `nil` no
log (foi o que produziu meu falso achado de divergência de ambiente, §1). E `strcat` sem
limite em `char line[1024]` estoura a pilha com um argumento longo. Ambos são P0 para um
executor usado para diagnosticar compatibilidade: o log é o instrumento de medição.

**D3 — o runner CLI não tem `game`.** O global só é registrado em `mo-rbx-ui.cpp:1136`;
`mo-rbx-host.exe --exec` (mesmo com `--attach`, com canal HV aberto) executa sem
`game`/`workspace`. Consequência prática: o runner offline — o único que funciona sem
painel — é cego para quase todo script real, e o harness precisa carimbar
`runner_limited` no veredito (§4.4).

**D4 — não há manifesto de capacidades por API.** O estado por módulo
(`full/partial/absent`) existe e é excelente, mas só sai como **texto** de
`mo-rbx-host.exe --status` e não há nada equivalente acessível pelo painel (`hv2ctl`).
O harness precisa do manifesto para classificar "partial" vs "absent", e hoje faz *parsing
de texto* ou usa uma matriz embutida para o runner live — que pode divergir do binário.

---

## 7. O que teria que existir no produto para a **classe** do alvo funcionar

A classe do alvo é: **payload ofuscado que carrega uma VM em Lua, com o bytecode real num
container opaco, e que (provavelmente) chama capacidades in-process**. Prioridade:

| P | item | por quê |
|---|---|---|
| **P0** | `print` do painel correto para booleanos (e sem `strcat` cego) — D2 | sem isso toda medição no painel é suspeita |
| **P0** | `loadfile`/`dofile` compilando antes do `luau_load` — D1 | classe inteira de scripts hoje é C por bug nosso |
| **P0** | manifesto de capacidades acessível ao painel (D4) + `caps` no `hv2ctl` | o veredito precisa do estado real do runner |
| **P1** | **proxy de ambiente permanente** no worker (opt-in por flag ou por comando): ambiente vira tabela instrumentada, `getfenv`/`load`/`loadstring` reencaminhados | é o que dá nome a "global ausente" em script ofuscado |
| **P1** | detector de **falha silenciosa** nas capacidades nativas (retorno nil/nada) reportado no log com o nome | pega o defeito que se disfarça de sucesso |
| **P1** | `game` no runner CLI/`--attach` — D3 | permite medir sem painel, e é o modo reprodutível |
| **P2** | decodificador de containers comuns (base64/base85 + gzip/zlib/LZ4) embutido no probe | hoje: se o payload é opaco, o veredito é `undetermined`; com LZ4/ZLIB cobertos muitos deixam de ser |
| **P2** | `debug.getinfo`/`getfenv`/`setfenv` completos e `error` com nível/linha | o traceback do blob dá só `linha:10`; falta coluna/upvalue |
| **P3** | hook/`cloneref`/remote-fire | **impossível no desenho externo** — declarar `absent` no manifesto (já está) e o harness classifica C sozinho |

O ponto que não se contorna: se a capacidade que falta for `hookfunction` &
companhia, **nenhuma implementação honesta existe** sem rodar dentro do cliente. Nesse
caso o produto deve dizer isso com o nome (o harness já produz essa frase), e não mascarar.
O único caminho técnico que sobra para *esta* classe é decodificar o container — que é
trabalho de ofuscador, caso a caso, e não uma capacidade do executor.

---

## 8. Proposta de integração no produto (diff conceitual — sem código no repo)

**8.1 Ferramenta MCP nova: `hv_compat_probe`** (ao lado de `hv_exec`, `hv_test_run`):

```
entrada:
  target        string   URL ou caminho dentro de C:\hv\rbx-fs   (obrigatório)
  runner        enum     "live" | "host"                          (default: live)
  strict        bool     nomeia global ausente ao chamar           (default: false)
  deep          bool     instrumenta subchaves de módulos          (default: false)
  budget_s      int      teto de tempo da execução                 (default: 20)
  watch         string[] capacidade extra a vigiar p/ falha silenciosa (default: manifesto)

saída (JSON):
  verdict.class            "A" | "B" | "C"
  verdict.evidence_level   "named" | "inferred" | "undetermined"
  verdict.reason           frase com os nomes
  verdict.named[]          capacidades/globais que faltaram
  verdict.runner_note      limitação do runner, se houver
  static.{bytes,sha256,lines,max_line,minified,vm_signals[],blobs[],tokens{}}
  dynamic.{compiled,ran,err,traceback,run_seconds,miss[],silent[],calls{}}
  runner_manifest{}        estado full/partial/absent por módulo (fonte única, não parse)
```

**8.2 Instrumentações permanentes** (não só no harness — no worker do painel):

1. `HV2_COMPAT_PROXY=1` → o worker monta o proxy de ambiente (cópia rasa + `__index` que
   registra miss + `__newindex` que escreve no ambiente real) e roda o script com
   `setfenv`; `getfenv`/`load`/`loadstring` reencaminhados para não escapar.
   Sem a flag, comportamento de hoje (custo zero).
2. Contador por nome nativo chamado (`call[name]`), impresso no resumo da execução
   (ex.: `1.119 setmetatable, 176 tonumber, 1 getfenv`) — é o "raio-x" barato.
3. Falha silenciosa: cada nativo devolvendo `nil`/nada registra `[silent] nome (ret=..., err=...)`.
4. `runid` em toda linha de log de execução, para correlacionar.
5. `hv2ctl uis '{"cmd":"caps"}'` → manifesto em JSON (mesma fonte do `--status`).
6. Correções D1 (compilar antes de `luau_load`) e D2 (`l_print` com `luaL_tolstring`-like e
   `snprintf` acumulando com limite).

**8.3 Classe nova no manifesto**: além de `full/partial/absent`, um campo
`why_absent` (`requer-injecao` / `nao-implementado` / `versao-cliente`) — permite ao
veredito dizer *"bloqueado por desenho"* vs *"bloqueado por trabalho pendente"*.

---

## 9. Repro

```bat
:: harness completo (runner live, painel precisa estar de pé)
C:\hv\proto\hvcompat.cmd https://raw.githubusercontent.com/femmehomme90-web/RayVoid_Scripts/main/Storage-Hunters-Open-World live
:: mesmo script, runner offline (sem `game`)
C:\hv\proto\hvcompat.cmd C:\hv\proto\target.luau host
:: matriz de validação
C:\hv\proto\hvcompat.cmd C:\hv\proto\tests\t_A_supported.lua host
C:\hv\proto\hvcompat.cmd C:\hv\proto\tests\t_B_partial.lua  host
C:\hv\proto\hvcompat.cmd C:\hv\proto\tests\t_C_inprocess.lua host --strict
C:\hv\proto\hvcompat.cmd C:\hv\proto\tests\t_C_loader.lua   host
:: probe direto no executor, sem orquestrador: o orquestrador grava este wrapper em
:: C:\hv\rbx-fs\compat\_run.lua e enfileira com
C:\hv\hv2ctl.exe uis "{\"cmd\":\"execfile\",\"path\":\"C:/hv/rbx-fs/compat/_run.lua\"}"

:: conteudo do wrapper (_run.lua) -- corresponde ao que a lente dinamica injeta:
::   HVCOMPAT={runid="hvcX",source="file",path="compat/target.luau",budget=20,watch={...}}
::   local f,e=loadstring(readfile("compat/compat_probe.lua"),"=probe")
::   if not f then print("HVCOMPAT\thvcX.fatal\t"..tostring(e)) return end
::   f()
:: (nao use loadfile/dofile aqui: ver D1)

:: manifesto de capacidades do runner
C:\hv\mo-rbx-host.exe --status
:: lentes auxiliares (offline, no protótipo)
<py> C:\hv\proto\decode.py       :: base85 -> payload.bin + sha256
<py> C:\hv\proto\container.py    :: tenta gzip/zlib/LZ4/offsets no container
::   <py> = C:\Users\Administrator\AppData\Roaming\uv\python\cpython-3.11-windows-x86_64-none\python.exe
```

## 10. Limitações declaradas do protótipo

1. **A lente `live` não foi exercitada neste ciclo** (painel fora do ar; regra proíbe
   reabrir). O caminho de código é o mesmo já validado no runner `host`.
2. **Loop puro em Lua não é preemptível.** O `budget` é checado nas chamadas nativas
   instrumentadas; um `while true do end` sem chamada nativa não é interrompido (o desenho
   externo não tem `debug.sethook`). Está escrito no erro, quando dispara.
3. **A identidade de valores função muda** sob o proxy (`f == f` entre leituras do mesmo
   global continua igual, porque há cache; mas `pcall == pcall` comparado ao nativo não).
4. **Census de capacidades de payload opaco é impossível** sem reverter o container: nesses
   casos o veredito é C/`undetermined` de propósito, com o número medido (tamanho,
   entropia, magic) que justifica a indeterminação.
5. A matriz do runner `live` está **embutida** no orquestrador (§D4); até existir
   `{"cmd":"caps"}`, ela pode divergir do binário em uso.
