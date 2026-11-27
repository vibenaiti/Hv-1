# VERDICT-2.5.0 — os 8 scripts do corpus que não dão RUN (diagnóstico ordenado, com evidência)

Data: 2026-11-14 · executor alvo **HV-2 2.5.0** · snapshot: `C:\Users\Administrator\work\hv-1\roblox\tool\corpus\results-2.5.0.json`
Regras seguidas: **só leitura de arquivo + análise estática offline**; Wave e Roblox **não** foram executados;
nenhum driver/BYOVD/IOCTL foi tocado. Fato ≠ inferência (marcados).

Corpus: **19 scripts = 11 RUNS · 4 INSTANCE · 2 MISSING · 1 OTHER · 1 TIMEOUT/LOOP**.
Os 8 não-RUN, por classe de causa:

| # | script | bytes | veredito 2.5.0 | erro medido | classe |
|---|---|---:|---|---|---|
| 1 | `77084002576266.lua` | 141601 | INSTANCE | `loadstring:756: game:GetObjects indisponivel neste desenho (in-process)` | **desenho** (A) |
| 2 | `Blow-up-Lucky-Blocks-For-Cars.lua` | 149073 | INSTANCE | idem | **desenho** (A) |
| 3 | `anime-dice.lua` | 314578 | INSTANCE | idem | **desenho** (A) |
| 4 | `roll-a-gnome.lua` | 121002 | INSTANCE | idem | **desenho** (A) |
| 5 | `test.lua` | 17319 | TIMEOUT/LOOP | (sem erro; não retornou em 8 s) | **desenho/artefato** (A) |
| 6 | `test2.lua` | 10206 | MISSING | `loadstring:15: attempt to index nil with 'AIMBOT'` | **fragmento** (B) |
| 7 | `storage-hunters-open-world.lua` | 2899496 | OTHER | `loadstring:1: missing argument #1` | **lacuna nossa** (C1) |
| 8 | `grow-a-chicken-fighter.lua` | 639944 | MISSING | `loadstring:1: attempt to index nil with 'WaitForChild'` | **lacuna nossa** (C2) |

Os **dois** que não são fronteira de desenho e pedem plano de correção: **#7 storage-hunters** e **#8 grow-a-chicken**.

---

## 0. O que já estava medido e **não** foi refeito

Fontes reusadas: `C:\hv\decode\REPORT.md`, `C:\hv\decode\FORMAT-CONTAINER.md`, `C:\hv\decode\out\*`,
`C:\hv\gap2\` (an1..an6 + `decodificado\`), `C:\hv\gap1\` (probes), vault `Hv-2-Auditoria-Storage-Hunters.md`,
`Hv-2-Container-Decodificado.md`, `Hv-2-Corpus-Compatibilidade.md`, `Hv-2-Compat-Harness.md`,
`Hv-2-Post-Crash-2026-11-14.md`.

Fatos de partida aceitos (não reconferidos aqui):
- **F-a** Os 4 INSTANCE morrem todos na **linha 756** chamando `game:GetObjects("rbxassetid://10804731440")`
  = modelo *Rayfield Interface Suite* (AssetTypeId 10). `Hv-2-Corpus-Compatibilidade.md`.
- **F-b** `game:GetObjects`/`Instance.new` exigem **execução dentro do heap do cliente** (injeção), que o
  desenho out-of-process do HV-2 não oferece — é a peça protegida, não escolhida nesta rodada.
  `Hv-2-Corpus-Compatibilidade.md` §"Decisão de arquitetura".
- **F-c** `storage-hunters` = "OTHER: `missing argument #1` sem nome de função na chunk interna"; já rastreado
  até builtins chamados sem argumento; `newproxy()` verificado como compatível. `Hv-2-Corpus-Compatibilidade.md` §"Aberto".
- **F-d** `grow-a-chicken` = "devolvemos nil onde o cliente devolve instância". Idem.

---

## 1. Novo material produzido nesta rodada (artefatos reusáveis)

Todos em `C:\hv\gap2\` — reproduzem a decodificação do ofuscador do corpus (array de strings → base-6/64
com alfabeto embaralhado → pool de bytes), validado por percentual imprimível:

| artefato | o que é / prova de acerto |
|---|---|
| `decoder.py` | porte em Python do decodificador do próprio payload (chaverio `local C={`/tabela com mais entradas numéricas; 6 bits→bytes; padding `=`). **Validação**: `109123260298300.lua` (um dos 11 RUNS) → 95,5 % imprimível; reproduz item a item o decode do gap2 (`storage_decoded.bin` == `decodificado\I_decoded.bin`: 122214 B, 46,9 %, mesmos offsets). |
| `grow_decoded.bin` | pool decodificado de `grow-a-chicken-fighter.lua` (23792 B, 55,4 % imprimível). |
| `storage_decoded.bin` | pool decodificado de `storage-hunters-open-world.lua` (122214 B). |
| `dec_test.lua.bin`, `dec_77084002576266.lua.bin`, `dec_anime-dice.lua.bin`, `dec_Blow-up-Lucky-Blocks-For-Cars.lua.bin` | pools dos INSTANCE/test. |
| `dec_grow.py`, `struct.py`, `dec_extract.py` | utilitários de extração/estrutura. |

O **nome do ofuscador não foi identificado** (proibido inventar); a decodificação é independente disso.

---

## 2. Classe A — fronteira de desenho (scripts #1–#5) — **não é bug nosso**

### A1 — os 4 INSTANCE (#1 `77084002576266`, #2 `Blow-up-Lucky-Blocks-For-Cars`, #3 `anime-dice`, #4 `roll-a-gnome`)
- **Mecanismo (fato):** o payload é o mesmo ofuscador VM (`return(function(...)local X={...})`, 1 linha).
  Ele reconstrói o script real e o executa; na **linha 756** do script reconstruído ele chama
  `game:GetObjects("rbxassetid://10804731440")` para baixar e clonar a GUI da *Rayfield Interface Suite*.
  Nosso `game:GetObjects` falha **nomeado**: `... indisponivel neste desenho (in-process)`.
- **Evidência:**
  - erro idêntico nos 4: `results-2.5.0.json` (campo `error` de cada um) + `Hv-2-Corpus-Compatibilidade.md`.
  - pool decodificado por mim confirma a família de conteúdo: `CreateWindow`, `CreateToggle`, `CreateSection`,
    `CreateDropdown`, `CreateSlider`, `CreateTab`, `CreateButton`, `CreateLabel`, `CreateCardGrid`, `CreateInput`
    (RayVoid), presentes em `dec_77084002576266.lua.bin` (offsets 3207+) e `dec_anime-dice.lua.bin` (11136+).
  - `roblox/tool/corpus/corpus_run.py:66` — regra de classificação `INSTANCE` casa `GetObjects`.
- **Classificação:** **fronteira de desenho**. Exige instanciar asset/clone/`Parent` dentro do cliente
  (in-process). Sem injeção (EPT/thread-hijack) não há implementação honesta. **Sem plano de fix** (decisão de arquitetura já tomada).

### A2 — #5 `test.lua` (TIMEOUT/LOOP)
- **Mecanismo (fato):** payload do mesmo ofuscador (1 linha, 17319 B). Pool decodificado (`dec_test.lua.bin`)
  = 337 B, **99,4 % imprimível**, e só referencia primitivos (`char`,`tostring`,`remove`,`byte`,`__gc`,
  `tonumber`,`unpack`,`concat`,`floor`,`print`,`error`,`string`,`random`,`pcall`,`gsub`,`__len`,`table`,
  `gmatch`,"Tamper Detected!",`setmetatable`,`__index`,`math`). **Não** referencia `game`/`GetService`/
  `WaitForChild`/`GetObjects` (todos `-1`).
- **Evidência:** `results-2.5.0.json` (`TIMEOUT/LOOP`, 8,0 s, sem `error`); `corpus_run.py:115` atribui
  TIMEOUT quando nenhum `[[C]] RESULT` aparece na janela. `Hv-2-Post-Crash` §7 chama-o de "loop proposital".
- **Classificação:** **artefato de teste** (VM/laco proposital), não defeito de produto. Sem fix.

---

## 3. Classe B — fragmento de teste (#6 `test2.lua`) — **não é bug nosso**

- **Mecanismo (fato):** este é o **único dos 8 que NÃO é ofuscado** — Lua legível, 15 linhas.
  Linha 8: `local akkiwiCfg = akkiwi4.AKKIWI_CONFIG` onde `akkiwi4 = getgenv()`.
  Linha 15: `enabled = akkiwiCfg.AIMBOT` → `getgenv().AKKIWI_CONFIG` é **nil** (o script espera uma
  config global pré-setada por um host que não existe aqui).
- **Evidência:** `C:\hv\corpus\test2.lua:8,15` (lido agora) + `results-2.5.0.json` (`MISSING`,
  `loadstring:15: attempt to index nil with 'AIMBOT'`).
- **Classificação:** **fragmento de teste de aimbot**, não é script autônomo. O comentário do próprio
  arquivo diz "🔒 PARTIE OBFUSQUÉE — ne pas modifier". Sem fix de produto (não é um script real do corpus).

---

## 4. Classe C — lacunas de superfície nossas (os dois alvos) — **bug nosso / a decidir**

### C1 — #7 `storage-hunters-open-world.lua` → `loadstring:1: missing argument #1`

**Mecanismo (fato + inferência):**
1. **Fato.** A mensagem **sem nome de função** `missing argument #1` só é emitida por `luaL_checkany`
   em `C:\hv\luau\VM\src\laux.cpp:170-173` (`luaL_error(L, "missing argument #%d", narg)`). Todas as
   outras variantes trazem nome/tipo (`"... to 'x' (tipo esperado)"`, `laux.cpp:60-62`).
2. **Fato.** Rodando o `arity_probe` no executor vivo (`C:\hv\ap_out.json`), as **únicas** funções que
   produzem a forma **crua** (sem `to 'nome'`) são: `rawequal`, `getmetatable`, `tonumber`, `assert`
   (`rawequal -> missing argument #1` etc.). `tostring`/`type`/`pcall`/`select`/`unpack` **não** entram
   nessa lista (`select`/`unpack` aparecem **nomeados**, ex. `select → missing argument #1 to 'select' (number expected)`).
3. **Fato.** O pool decodificado do payload (`C:\hv\gap2\storage_decoded.bin`) referencia por nome:
   `tonumber`@101896, `tostring`@91072, `pcall`@3814, `type`@30481 e @61967, `unpack`@82324,
   `GetService`@103870, `WaitForChild`@48499, `isfile`@63213, `getconnections`@31314, `game`@9123.
   **NÃO** contém `assert`, `getmetatable`, `rawequal` nem `select`/`newproxy` (esses vêm por **parâmetro**
   do shell externo: `end)(getfenv…, unpack…, newproxy, setmetatable, getmetatable, select, {…})`).
4. **Fato (dinâmico).** `C:\hv\tc_out.json` (trace de chamadas de globais do payload, `trace_calls.lua`)
   mostra as últimas chamadas antes da morte: `16..44 newproxy` (29×) e `45 isfile`, e então
   `[[T]] ERRO loadstring:1: missing argument #1` (`CHAMADAS 45`). `newproxy`/`isfile` não estão na
   lista de exclusão do trace; os quatro candidatos crus (`tonumber`/`getmetatable`/`assert`/`rawequal`)
   **estão** excluídos — logo a chamada que morre é invisível ao trace, coerente com (2).
5. **Fato (corroboração histórica).** O perfil de chamadas medido na v2.4.0 para este mesmo payload
   (`release-notes-v2.4.0.md:61`) registra **`tonumber=197`** — o payload usa `tonumber` intensamente.

**Inferência (a hipótese mais provável, ainda NÃO confirmada por traceback):**
o payload chama um builtin cru com **zero argumentos**. Entre os alcançáveis por nome, o único é **`tonumber`**
(presente no pool + 197 chamadas no perfil); `getmetatable` é o alternativo (vem por parâmetro, também cru).
`assert` é improvável: não está no pool nem entre os parâmetros do shell.

**Isto é bug nosso ou do payload?** **Não decidido com os dados atuais.** O ofuscador é compatível
(11/19 RUNS são o **mesmo** ofuscador — `decoder.py` prova: `109123260298300.lua` decodifica a 95,5 %).
Portanto a falha é específica deste conteúdo. Se no Wave o `tonumber` recebe ≥1 valor e no nosso recebe 0,
a causa é **um retorno de 0 valores** nosso a montante — sintoma, não raiz. Medir com traceback é o passo
que fecha isto (abaixo).

**MENOR mudança que testa a hipótese (sem tocar no produto):** rodar o probe já escrito
`C:\hv\rbx-fs\gap2_wrap7.lua` (ou o mais rico `C:\hv\rbx-fs\gap2_ton1.lua`), que envolve
`tostring/pcall/type/rawequal/getmetatable/tonumber/assert` e, **ao receber 0 args**, imprime
`[[W]] ZEROARG <nome>` + `debug.traceback`. **Medir:** o `<nome>` do `ZEROARG` e o frame do traceback
que aponta o call-site no payload. (Rodar em **painel recém-iniciado** — `roblox/docs/COMPAT-NOTES.md` §5:
wrapper de trace esquecido no processo contamina as medições seguintes.)
**Confirmação por produto (1 linha, só depois do traceback):** tornar o `tonumber` do executor tolerante a
0 args (retorno `nil`, semântica Lua 5.1 — hoje o VM Luau `lbaselib.cpp:50` faz `luaL_checkany`) e
re-rodar o corpus: se `storage-hunters` sair de `missing argument #1`, a hipótese está confirmada.

### C2 — #8 `grow-a-chicken-fighter.lua` → `loadstring:1: attempt to index nil with 'WaitForChild'`

**Mecanismo (fato + inferência):**
1. **Fato.** `X:WaitForChild(...)` com `X == nil`. Fonte: `results-2.5.0.json` + `Hv-2-Corpus-Compatibilidade.md`
   §"Aberto" (1). É o padrão "devolvemos nil onde o cliente devolve instância" (`Hv-2-Corpus-Compatibilidade`).
2. **Fato.** É o mesmo ofuscador e a **mesma família de conteúdo** dos INSTANCE: o pool decodificado
   (`C:\hv\gap2\grow_decoded.bin`, 23792 B, 55,4 %) contém `game`@10892, `GetService`@8283,
   `WaitForChild`@13944, `workspace`@7992, `HttpGet`@13389, `require`@2910, `loadstring`@19419,
   `getgenv`@14447, e os construtores RayVoid `CreateWindow`, `CreateToggle`, `CreateSection`,
   `CreateDropdown`, `CreateSlider`, `CreateTab`, `CreateInput`, `CreateParagraph`, `CreateCardGrid`,
   mais `StartFromConfig`, `SetScriptName`, `GetCurrentFloor`, `GetTagged`, `HasTag`, `GetDescendants`,
   `ForceAutomationOn/Off`, `FireServer`, `InvokeServer`. **NÃO** contém `Players`, `LocalPlayer`,
   `PlayerGui`, `ReplicatedStorage`, `CoreGui`, `GetObjects` (todos `-1`) — o alvo do `WaitForChild` é
   montado em runtime.
3. **Fato correlato.** Sondagem da árvore (`C:\hv\rbx-fs\out\probe_tree.txt`): em `ReplicatedStorage`
   a enumeração devolveu **110 filhos, dos quais 55 com `Name` vazio** ("nao-vazios=55 vazios=55");
   `Workspace` com 180 filhos; nenhum `Remotes`.

**Inferência (não confirmada):** o alvo nil é uma instância que o cliente expõe e nós não —
candidato primário `game:GetService(...).LocalPlayer` / `game.Players.LocalPlayer` (nil fora de partida
viva), candidato secundário serviço cujo `GetService` ainda devolve nil (a correção por ClassName da
2.4.1 cobre 11/12; falta confirmar em painel limpo). **Não inventar nome sem traceback.**

**MENOR mudança que testa a hipótese (sem tocar no produto):** rodar o probe já escrito
`C:\hv\gap1\trace_grow2.lua` (envolve `game` com um `__index` que imprime
`NIL  pai=<path>  campo=<k>` e `CALL <path>(<args>)`, e registra `-> RETORNOU NIL`).
**Medir:** a **última** linha `NIL pai=… campo=WaitForChild` (e a anterior) — é o objeto exato que
devolveu nil; e a linha `-> RETORNOU NIL: game:GetService("…")` que o precede, se houver.
Se confirmar `GetService` → capacidade faltante = **`game:GetService`** para aquele serviço/classe;
se confirmar `.LocalPlayer` → capacidade faltante = **`Players.LocalPlayer`** como instância real.
Em qualquer caso a correção é expor a instância de verdade (nunca stub — `roblox/lua/compat.lua` v2 proíbe).

---

## 5. Ordem de trabalho sugerida (retorno por custo)

1. **C1** — `gap2_ton1.lua`/`gap2_wrap7.lua` em painel limpo → nome + frame do call-site do `missing argument #1`.
   Se for `tonumber`/`getmetatable` com 0 args, achar o retorno de 0 valores a montante e corrigi-lo.
2. **C2** — `gap1/trace_grow2.lua` → nomear a instância nil; implementar a exposição real se for de superfície.
3. **A1** — família Rayfield/`GetObjects` continua **fora** do desenho out-of-process; só entra com injeção
   (vetado nesta janela). Manter o fail nomeado (já é o comportamento).
4. **A2/B** — `test.lua` (loop) e `test2.lua` (fragmento) não são alvos de compatibilidade.

## 6. Ressalvas (limites do que foi medido)
- A decodificação do **pool** é minha e verificada por percentual imprimível; o ofuscador **não** foi
  identificado e o **script reconstruído** (a "fonte" que o payload monta) **não** foi recuperado por completo —
  por isso o call-site do C1/C2 é indicado por *sondagem* (probes existentes), não por linha provada.
- Não executei nada (nem Wave, nem Roblox, nem o executor): os dados dinâmicos de C1 vêm de
  `tc_out.json`/`ap_out.json`, medidos em rodada anterior.
- O `Hv-2-Container-Decodificado.md` registra que um wrapper de metatable deixado no painel já
  contamina medições — qualquer reconfirmação deve ser em **painel recém-iniciado**.

## 7. Resumo — veredito por script
- `77084002576266.lua` — INSTANCE — **desenho** (Rayfield via `game:GetObjects`, linha 756). Sem fix.
- `Blow-up-Lucky-Blocks-For-Cars.lua` — INSTANCE — **desenho** (idem). Sem fix.
- `anime-dice.lua` — INSTANCE — **desenho** (idem). Sem fix.
- `roll-a-gnome.lua` — INSTANCE — **desenho** (idem). Sem fix.
- `test.lua` — TIMEOUT/LOOP — **artefato de teste** (VM/laco proposital). Sem fix.
- `test2.lua` — MISSING — **fragmento** (espera `getgenv().AKKIWI_CONFIG`). Sem fix.
- `storage-hunters-open-world.lua` — OTHER — **lacuna nossa (a confirmar)**: `missing argument #1` cru de
  `luaL_checkany`; candidato `tonumber` (pool + 197 chamadas no perfil); fix = achar o retorno de 0 valores.
- `grow-a-chicken-fighter.lua` — MISSING — **lacuna nossa (a confirmar)**: instância nil sob `:WaitForChild`;
  candidato `LocalPlayer`/`GetService`; fix = expor a instância real.


---
_Snapshot de analise de 2026-11-14 (HV-2 2.6.0). Offline/estatico; sem driver/BYOVD; Wave e Roblox nao executados._
