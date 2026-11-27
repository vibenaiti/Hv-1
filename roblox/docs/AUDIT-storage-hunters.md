# Auditoria — script externo "Storage Hunters" (RayVoid) no HV-2

Comando auditado (o que o usuário usa):

```lua
loadstring(game:HttpGet("https://raw.githubusercontent.com/femmehomme90-web/RayVoid_Scripts/main/Storage-Hunters-Open-World"))()
```

Referência: o mesmo script funciona no Wave (executor in-process). Data: 2026-11-13,
client Roblox 0.747.0.7471481, HV-2 2.3.0 → corrigido em 2.3.1.

## O que estava quebrado (medido, antes das correções)

| # | Sintoma | Causa medida | Correção |
|---|---|---|---|
| 1 | `[mcp] payload nao compilou` | `game:HttpGet` do painel usava buffer fixo de **524288 bytes**; o script tem **1184665** → truncava no meio e o Luau não compila | buffer dinâmico até **8 MiB** + 2º retorno `truncated` |
| 2 | `[compat] rc=2  chunk:13: attempt to call a table value` | `getgenv` era **tabela**, não função: `executor_api` sobrescrevia o `getgenv` registrado pelo `mod_env` | `getgenv`/`getrenv` são **função** (UNC/Wave); `executor_api` não sobrescreve mais |
| 3 | scripts que chamam `debug.getinfo` | Luau só expõe `debug.info` | alias `debug.getinfo → debug.info` |
| 4 | `getfenv(f)` devolvia `_G` | `getfenv` ignorava o argumento | `getfenv(f)` real (`lua_getfenv`) + `setfenv` |

## Estado depois das correções 1-4

```
bytes            1184665          (inteiro, sem truncamento)
loadstring(b)    function         (compila)
execução         imprime "[SH] Storage Hunter build: dev"
erro             loadstring:10: attempt to call a nil value
```

Ou seja: **carrega e compila** — antes nem compilava. A falha agora é dentro do payload.

## O que foi descartado por medição (não é suposição)

| Hipótese | Como testei | Resultado |
|---|---|---|
| global ausente em `_G` | `setmetatable(_G, {__index = log})` | só `StorageHunters` e `StorageHuntersDebug` (nomes do próprio script) |
| global ausente **chamado** | stub que **levanta erro com o nome** ao ser chamado | nenhum `MISSING-CALL` — não é global |
| `rawget` furando o `__index` | wrapper em `rawget` logando misses em `_G` | nenhum miss |
| método de instância faltando (`:FireServer`, `:Connect`…) | `HV2_TRACE_INST=1` instrumenta a metatable de Instance | nenhuma chamada ausente registrada |
| `debug.getinfo` | alias aplicado e re-testado | sem mudança |
| `getfenv(f)`/`setfenv` | implementados de verdade e re-testados | sem mudança |
| erro de compilação do chunk interno | hook em `load` e `loadstring` logando tipo/tamanho/nome | apenas 2 compilações: o payload (1184665) e o analytics Scriptblox (10050), ambos OK |

## Conclusão técnica

O payload é um **VM Lua-em-Lua ofuscado** (base-85 + decodificador próprio): ele não compila
o script real via `load`/`loadstring` — interpreta internamente. Todas as molduras do
traceback apontam para `loadstring:10`, a linha única do blob, sem nome de função do script
real. Sem decodificar o blob não é possível nomear a chamada que resolve nil.

O que **é** possível afirmar com os dados acima: a falha não está na nossa superfície de
globais, nem em instâncias, nem em `rawget`, nem em compilação. Ela é interna ao VM do
payload — classe típica de dependência **in-process** (hooks de closure, eventos/remotes,
`Instance.new`), que o desenho atual (zero injeção, leitura física) não oferece e o Wave
oferece por rodar dentro do cliente.

## Próximos passos (ordem de custo)

1. **Decodificar o payload** (base-85 + LZ do obfuscador) para obter o texto real e localizar
   a linha 10. É o único caminho para nomear a dependência faltante com precisão.
2. Se a dependência for `hookfunction`/`getrawmetatable`/`getconnections`/remotes: declarar
   como `absent` para este script — nenhuma implementação honesta existe sem injeção.
3. Se for algo de superfície (ex.: `Instance.new`, `CFrame` com mais campos, `TweenService`):
   implementar de verdade e re-testar com este mesmo roteiro.

## Como reproduzir a auditoria

```bat
:: carregar o script e ver bytes + compilação
hv2ctl uis '{"cmd":"exec","code":"local b,t=game:HttpGet(\"<URL>\"); print(#b,t); print(type(loadstring(b)))"}'
:: rodar com traceback
hv2ctl uis '{"cmd":"exec","code":"local f=loadstring(game:HttpGet(\"<URL>\")); local ok,e=xpcall(f,function(e) return tostring(e)..string.char(10)..debug.traceback() end); print(ok); print(e)"}'
:: rastrear globais / instâncias
hv2ctl uis '{"cmd":"exec","code":"-- proxy em _G conforme AUDIT.md"}'
set HV2_TRACE_INST=1   &&  mo-rbx-ui.exe
```