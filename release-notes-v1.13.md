# HV-1 v1.13 — "Execução Mínima" (UI + Estado de ponta a ponta, medidos)

Data: 2026-11-18
Base: v1.12 (Native Injection). Gate novo `verify-smoke.sh` **18 pass / 0 fail / 0 skip** (sem build) e o
canônico `bash scripts/run_tests.sh --no-build` fecha **620 pass / 0 fail / 6 skip** nas 14 suítes.

## Respostas curtas (o resto do arquivo é a medição de cada uma)

| pergunta | resposta MEDIDA |
|---|---|
| `kPreludeHud` cria o ScreenGui na memória do alvo? | **Não.** É Lua puro no host; `Instance.new` ali é a porta de falha e o `pcall` cai para `hud_mode=console`. Nada é criado no alvo. |
| Para onde vai o `Parent` do ScreenGui? | Para o heáp do **hospedeiro** (`heap=host`) quando não há `PlayerGui` (toda a bancada e o menu). Só com cliente em jogo o Parent vai para o `PlayerGui`. |
| Se o `PlayerGui` mudar de endereço (respawn), a userdata aponta para o lugar certo? | O **proxy da Ponte** sim (guarda um índice de slot, não um endereço). O proxy de **instância viva** não: ele guarda a VA capturada. O cache de serviços é servido de cache (`mesma_instancia_tostring=true`) — existe `hv1.bridge.rebind()` explícito para limpar; **não há hook automático por frame**. |
| Existe hook de tick para ressincronizar GUI? | **Não.** O tick da Ponte faz CFrame Lock + varredura de `Players` (PlayerAdded). Ressincronização é explícita (`rebind()`), medido. |
| Fluxo de `hrp.CFrame = cf` | `inst_newindex` → `bridge_write_live_cframe()` → **12 floats** (9 rotação + 3 posição) no primitivo (`OFF_PART_PRIM`); Camera escreve a posição dela (`OFF_CAM_POS`). Antes desta release o `.CFrame =` num objeto vivo era **no-op silencioso**. |
| CFrame é imutável — precisa escrever estrutura do engine? | Não existe "objeto CFrame" no engine: o valor vira **12 floats contíguos** nos campos do objeto vivo. O script entrega um value type; a ponte escreve os campos. |
| Tem readback? | Sim, **na hora**: escreve, lê de volta, compara float a float e loga `write_ok=true, readback=ok` (falha conta em `readback_fail`). |
| Rodar o script de UI duas vezes → dois ScreenGui? | **Sim, dois** (`DUP delta_por_run=4` slots). A Ponte não deduplica — quem deduplica é o script (nome/singleton). |
| `g_slot[]` reusa slots mortos? | **Sim** — free-list desde o v1.10: 10 criados/destruídos/criados → `slots_used` volta ao mesmo nível, `recycled=10`. |
| Cleanup automático quando o `lua_State` morre? | **Não.** O slot vive no processo hospedeiro; o proxy coletado só derruba a referência (o Reconciler poda o cache). Sem `Destroy()`, os objetos ficam. |
| `getgenv()` compartilha tabela entre execuções? | **Sim** — mesma tabela, contador persiste (`same_table=true runs=2`) no mesmo processo. Não é limpo a cada `hv1.run`. |

## 1. Pipeline de UI (`ScreenGui`)

O prelúdio (`kPreludeHud`, injetado quando a análise vê `Instance.new`/`ScreenGui`) só **anuncia** e
tenta criar: `pcall(function() Instance.new("ScreenGui") … sg.Parent = P.LocalPlayer:FindFirstChild("PlayerGui") end)`.
No host, `Instance.new` é a porta de falha nomeada (contrato do v1.8) → `pcall` pega → `hud_mode=console`.
Medido nesta rodada:

```
PRELUDE gui=true apis=0 PRELUDE run_ok=true tel=true PRELUDE hud_mode=console
INSTANCE_CREATED: class=ScreenGui, remote_ref=0x7FF67B9F6D50, parent_ref=0x0, heap=host   <- quem cria é a PONTE
```

Ou seja: o objeto vem do **factory da Ponte** (`hv1.bridge.create_instance`, ligado pelo smoke com
`install_factory()`), com contraparte de heap no hospedeiro; o prelúdio não cria nada no alvo.

**Parent/PlayerGui**: `sg.Parent = pg` só é executado se `Players.LocalPlayer:FindFirstChild("PlayerGui")`
existir. Sem `PlayerGui` (canal nulo, menu, ou bancada), o Parent fica no heáp do host e o log **diz**
onde está (`SMOKE HUD parent=heap`).

**Respawn (endereço que muda)**: o cache de serviços e o alvo do lock guardam **endereços**. Medido:
duas chamadas de `get_service("Players")` devolvem a mesma instância em cache; com o
`hv1.bridge.rebind()` o cache é limpo e o próximo uso re-resolve:

```
CACHE mesma_instancia_tostring=true CACHE cleared=1 depois_rebind=Players (0x167B30DAAA0)
BRIDGE_REBIND: service_cache=1 limpo, lock_target=0x… liberado (proximo uso re-resolve)
```

## 2. Escrita de estado (`CFrame`)

Fluxo exato de `part.CFrame = CFrame.new(...)` num objeto **vivo** (o que faltava até aqui):

1. `inst_newindex` (dono do metamodelo) recebe `CFrame` → extrai X/Y/Z do value type;
2. monta os **12 floats** com rotação identidade (a Ponte não modela rotação — limite herdado);
3. `bridge_write_live_cframe()`: BasePart → `OFF_PART_PRIM` (`OFF_PRIM_ROT` + `OFF_PRIM_POS`);
   Camera → `OFF_CAM_POS` (o engine não dá primitivo à Camera);
4. **readback imediato** (leitura de volta + comparação float a float) e log:
   `CFRAME_BRIDGE: target=0.0,100.0,0.0 (assign em Camera/camera), remote_ref=0x…, write_ok=true, readback=ok`.

Round trip medido (escreve e lê pelo caminho normal do metamodelo):

```
RT assign_ok=true lido=11.0,22.0,33.0
```

**Física**: o readback prova o **aceite** da escrita, não a permanência — um assembly com física pode
reescrever no frame seguinte. É por isso que o CFrame Lock reescreve a cada tick (o controle de posição
é do script, não da física).

## 3. Persistência, dedupe e reuso

```
DUP   run1_slots=3 run2_slots=7 delta_por_run=4     (duas execuções do mesmo HUD -> objetos novos)
REUSE antes=7 com10=17 depois=17 recycl=10          (free-list: os mesmos slots voltam)
GENV  same_table=true runs=2                        (getgenv compartilhado, contador persistente)
```

- **Dedupe**: a Ponte não faz. Dois `hv1.run` do mesmo script criam dois ScreenGuis (4 slots novos: HUD
  + label por execução).
- **Reuso**: `g_slot[]` tem lista livre desde o v1.10; `recycled=10` prova que os 10 destruídos voltaram.
- **Cleanup**: não é automático. Fechar o `lua_State` não libera slots; `Destroy()` libera e
  `reconcile()` poda as referências do cache do pai (`removed`/`leak` contados).

## 4. `getgenv()` e estado global

`getgenv()` devolve o `_G` do **processo do executor** (host `mo-rbx-host.exe`, ou a própria VM do
módulo nativo) — e ele **persiste** entre chamadas de `hv1.run` no mesmo processo: a tabela é a mesma
(`same_table=true`), o contador acumula (`runs=2`). Não há limpeza por execução. No módulo nativo
(`hv1_native.dll`) o `_G` é o da VM criada dentro do alvo: persiste enquanto o processo viver.

## 5. Teste de fumaça (`test_wave_smoke.luau`) — 11 pass / 0 fail

Roda nos dois modos, sem erro de nil:

```
SMOKE PASS hud.screengui (hv1_smoke_hud (ScreenGui, 0x…, heap=host))
SMOKE PASS hud.sem_erro_de_nil_em_playergui (parent=heap)
SMOKE PASS camera.resolvida_sem_erro (Camera (0x…))          <- acoplado
SMOKE PASS camera.tarefa_rodou (writes=24)                   <- task.spawn (LocalScript virtual)
SMOKE PASS camera.readback_confirmou (readback_ok=24)
SMOKE HUD text=hv1 smoke | FPS ~51 | pump 0.00ms | ticks=16   <- FPS medido do pump (ticks/duração)
SMOKE PASS log.gravado (true)                                 <- writefile no sandbox do mod_fs
SMOKE DONE pass=11 fail=0 runs=1
```

O FPS no `TextLabel` é a taxa **real** do runtime (ticks do pump / duração), não a taxa do laço da task
(que roda em rajada quando o scheduler é avançado pelo pump).

## 6. Artefatos

| caminho | papel |
|---|---|
| `roblox/src/mod_instance.cpp` | `CFrame`/`Position` em objeto vivo com readback (delega à Ponte) |
| `roblox/src/rbx_bridge.cpp` | `bridge_write_live_cframe` (part/camera), Camera no read, `rebind`, `duration_ms` |
| `roblox/tool/baits/test_wave_smoke.luau` | smoke (HUD+FPS, câmera por task.spawn, log em disco) |
| `roblox/tool/verify-smoke.sh` | gate (18 checagens, todas as perguntas acima) |
| `roblox/docs/NATIVE.md` | base do módulo nativo (v1.12) |

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  bb3f4184f71143e04c90e3ee5eb3cebb3a715efc8fbcc81c2a9111967176eabb
mo-rbx-ui.exe    dffe9677bce3620f5068fb9975069ca12e65db8a3cbed4da19e894f9d9c7d85b
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
hv1_native.dll   91079eb9469245212f08507dd4756ce528665d646e4f25bad06f1669d1d61856
```

## Pontos fracos auto-declarados

1. **Rotação não é modelada**: `CFrame` é um value type de 3 floats na Ponte; a escrita usa rotação
   identidade. `part.CFrame` com rotação perde o giro (limite herdado desde o v1.9).
2. **Sem hook de ressincronização automática**: mudança de endereço (respawn) exige `rebind()`
   explícito. O cache serve endereço velho enquanto ninguém chama.
3. **Sem dedupe de UI**: duas execuções = dois HUDs. A Ponte não conhece "instância única por nome".
4. **Sem cleanup automático** ao morrer o `lua_State`: slots ficam até `Destroy()`/`reconcile()`.
5. **`getgenv()` não é por sessão**: é o `_G` do processo — um script pode ver o estado do outro (é o
   comportamento de mercado, mas não é isolamento).
6. **Readback é aceite, não permanência**: física/assembly podem reescrever depois (por isso o lock
   reescreve a cada tick).
7. **O smoke não foi rodado contra o RobloxPlayerBeta** (bloqueado, ver `NATIVE.md` §5): o modo
   "cliente em jogo" foi exercitado contra a bancada com o mesmo layout de offsets.
