# Achados ao vivo — C1 (storage-hunters) e validacao do projeto Wave `Projects/123`

Data: 2026-11-14 · executor HV-2 2.7.0 · canal **user-mode** (sem driver) · cliente PID 7232.
Metodo: probes Lua no painel vivo (`roblox/tool/probes/`), leitura do log pelo pipe `hv2ctl uis`.

---

## 1. C1 — `storage-hunters-open-world.lua` -> `loadstring:1: missing argument #1`

### Cadeia de evidencias (todas medidas ao vivo)

| passo | probe | resultado |
|---|---|---|
| 1 | `c1_tonumber_trace` (envolve `tonumber`) | 12 chamadas com 1 arg (`"1"`), a **13a com 0 args** -> dispara a mensagem |
| 2 | `c1_prod` (registra aridade de retorno de 215 funcoes) | em 383.136 chamadas, **nenhuma** devolveu 0 valores no fim do historico antes do ZEROARG |
| 3 | `c1_prod2` (pilha "em voo" + historico) | pilha em voo **vazia** (nenhuma instancia/metodo envolvida); unicas 0-retorno = `unpack` |
| 4 | `c1_prod3` (traco entrada/saida) | sequencia: `unpack nargs=1` -> **`-> 0 ret`** -> `tostring(1 arg)` -> `tonumber()` zerado |
| 5 | `c1_unpack` (captura a tabela) | `arg=table len=0 keys[0]=` — a tabela e **completamente vazia**; 4 ocorrencias; unico produtor de 0 valores |

### Conclusao (fato vs inferencia)

- **FATO**: a mensagem vem de `tonumber()` chamado com **zero** argumentos, e o unico produtor de
  zero valores em toda a execucao e `unpack(<tabela vazia>)`.
- **FATO**: a origem da mensagem crua (`missing argument #N`, sem nome) e so `luaL_checkany`
  (`C:\hv\luau\VM\src\laux.cpp`); `lbaselib.cpp` usa `luaL_checkany(L,1)` no `tonumber`.
- **INFERENCIA (melhor sustentada)**: a tabela vazia foi montada pelo payload a partir de dados de
  jogo que **nos nao devolvemos** — o produtor dos valores nao aparece nos 383 mil registros porque
  nao e uma funcao de biblioteca envolvivel (metodo de instancia/userdata, ou funcao interna do
  payload). Mesma familia do C2 (`nil` onde o cliente devolve instancia).
- **LIMITE**: o payload e monolitico (1 linha); `debug.info` devolve `loadstring:1` em todos os
  frames internos, entao a linha do call-site nao existe para nomear. Esgotado o metodo Lua.

### Proximo passo para fechar

Instrumentar o `__index` de Instance **no lado C** (o caminho `HV2_TRACE_INST=1` ja existe) e
registrar, por metodo, a aridade devolvida; rodar o payload com isso ligado: o produtor dos
valores ausentes aparece nomeado. Alternativa: comparar com o Wave rodando o mesmo payload.

---

## 2. Projeto real que rodava no Wave — `C:\Users\Administrator\AppData\Local\Wave\Projects\123`

### O que e

- `wave.project.json`: `Entry: src/main.luau`, `Bundle: true`, `Dense: false`,
  `RemoveTypes: false`, `RenameVariables: false`.
- Fonte: 9 modulos `src/*.luau` (`main`, `dps`, `combate`, `farm`, `visuals`, `ui`, `network`,
  `debug`, `script`), com `require("./x")` e `--!strict` + `export type`.
- Artefato que o **Wave executou**: `.wave/build/main.luau` (57.215 B, bundle darklua, tipos
  preservados).

### Resultado no nosso executor (execfile do bundle)

```
chunk:1070: attempt to call missing method 'GetTagged' of Instance
```

- O bundle **executou 1070 linhas** (UI, tipos, `TweenService`, `UserInputService`,
  `InputChanged:Connect`, `math.clamp`, `UDim2`) antes de parar.
- Linha 1070: `for _, oldInstance in CollectionService:GetTagged(UI_TAG) do`
  (`game:GetService("CollectionService")`; `UI_TAG = "Glorybound_Premium_Unique_UI_Tag"`).
- Linha 1076 (a **proxima**): `Instance.new("ScreenGui")` — a fronteira de desenho.

### Leitura

1. `CollectionService:GetTagged(tag)` e API **real do cliente** e e **somente leitura**:
   implementavel fora de processo em principio (exige o offset do container de tags no DataModel,
   que hoje nao temos — `include/rbx_offsets.h` nao tem `OFF_CS_*`). Nao foi implementado para
   nao entregar stub que mente.
2. Este projeto morre na fronteira de desenho **duas linhas depois** de `GetTagged`
   (`Instance.new`), ou seja: mesmo implementando `GetTagged`, ele nao roda ate o fim sem
   in-process. Serve como **alvo de regressao** (o erro tem nome e linha exatos).
3. Valor imediato: e a primeira referencia **legivel** (fonte + bundle) de um script que rodava
   no Wave — permite comparar comportamento sem depender de payload ofuscado.

### Proximo passo

Implementar `CollectionService:GetTagged` de forma honesta exige o offset do container (dump
`RbxDumperV2` para o build atual). Enquanto isso, o bundle vira entrada de corpus com veredito
`MISSING GetTagged` (nomeado) em vez de "erro sem causa".
