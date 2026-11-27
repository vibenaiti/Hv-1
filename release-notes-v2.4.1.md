# HV-2 2.4.1 — `task` restaurado, `GetService` por classe, falha nomeada

Rodada de correção em cima da auditoria do payload Storage Hunters (RayVoid). O ponto de
partida era "erro sem causa": o script morria com mensagem genérica. Agora cada etapa falha
**nomeando** o que falta.

## Medições (cliente 0.747, lugar 9880..., painel novo por build)

| # | defeito | antes | depois |
|---|---|---|---|
| 1 | `task` sobrescrito pelo `executor_api` com `{wait}` | `spawn/delay/defer = nil` | `spawn/wait/delay/defer = function` |
| 2 | `game:GetService` procurava só por **Name** | `GetService("RunService")=nil` (nome real é `"Run Service"`) | fallback por **ClassName**, 11/12 serviços resolvem |
| 3 | `loadstring(src, true)` (2º arg não-string) | `invalid argument #2 to 'loadstring'` | aceito, 2º arg usado só se string |
| 4 | `RunService:IsStudio/IsClient/IsServer/IsRunning` | `missing method 'IsStudio'` | respondem pelo ambiente real (cliente vivo) |
| 5 | `Instance.new` / `game:GetObjects` | `missing method ...` sem causa | falha **nomeada** no log e no erro |

Regressão: `mo-rbx-host.exe --selftest` → **64 pass / 0 fail**.

## O que o payload faz agora

```
[SH] Storage Hunter build: dev
[gap] game:GetObjects(rbxassetid://10804731440) indisponivel: requer instanciacao de asset no cliente
loadstring:756: game:GetObjects indisponivel neste desenho (in-process)
```
Ou seja: passou de 4 falhas opacas (task, GetService, loadstring, IsStudio) até a fronteira
do desenho. O bloqueio restante é **criar instância** (`Instance.new` / `game:GetObjects`) —
o script monta a GUI com Rayfield, que instancia `ScreenGui`/GuiObjects no heap do cliente.
Isso é limite do nosso desenho (out-of-process), não bug.

## Arquivos

- `roblox/src/mo-rbx-ui.cpp` — task não sobrescrito; `GetService` com fallback de classe
  (`name_loose_eq` ignora espaço/`_`/caixa); `RunService` truth-methods; `GetDescendants`,
  `GetFullName`; `Instance.new`/`GetObjects` como porta de falha explícita (log + erro).
- `roblox/src/mod_env.cpp` — `loadstring` tolerante ao 2º argumento.
- `roblox/include/rbx_core.h`, `roblox/tests/selftest.luau` — versão 2.4.1.

## Limites conhecidos

- `VirtualUser` continua `nil` (não existe na árvore do cliente); scripts que dependem dele
  vão falhar — agora com log `[svc] GetService(VirtualUser) nao encontrado na arvore`.
- `GetDescendants` limita profundidade 6 / 4000 nós para não travar o worker.
- `RunService` *não* expõe `RenderStepped/Heartbeat/Stepped` como sinais reais ainda: quem
  precisa de frame usa `ontick`/`__compatPump`.