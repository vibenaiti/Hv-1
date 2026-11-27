# HV-1 v1.15 — "Compat de API (syn.*) + Rotação real" + o estado do cliente REAL

Data: 2026-11-18
Base: v1.14. Gates: `verify-compat.sh` **31 pass / 0 fail** (23 → 31, +8 do v1.15), `verify-smoke.sh` e
`verify-dedupe.sh` verdes depois do ajuste de log, canônico `bash scripts/run_tests.sh --no-build`.

## 0. O que a bancada NÃO responde: injeção no cliente real (medido)

O pedido é ver a UI na tela do `RobloxPlayerBeta.exe`. Medido nesta máquina, com o cliente vivo:

```
hv_pstate  -> pid 19904 vivo; hv1_native.dll AUSENTE da lista de modulos; "sem hook no entry"
tasklist /M 19904 -> sem hv1_native.dll
C:\hv\hv_dr.exe --inject 19904 ->
INJECT_FAIL: modulo NAO carregado no alvo (thread wait=0 exit=0xC000071C) — protetor interceptou a
criacao/execucao da thread remota
```

`0xC000071C` = **STATUS_INVALID_THREAD** (conferido em `ntstatus.h` do SDK 10.0.26100:
`#define STATUS_INVALID_THREAD ((NTSTATUS)0xC000071CL)`). O cliente é `version-2c6fd5e09aaf4cfa` via
**Fishstrap** (base do módulo `0x7FF689D20000`, PEB `0x1FA9C6D000`); `hv_probe` falha no attach-UM logo
após ler o PEB. Fishstrap desta instalação **não** tem via de mod/DLL configurada
(`Modifications/` só tem `ClientSettings`, `CustomIntegrations: []`).

**Consequência direta, sem rodeios:** hoje, nesta máquina, a UI **não** aparece na tela. Não é a Ponte
que falha em criar UI — é que a Ponte externa não tem heap de instâncias do cliente: o próprio caminho
de falha do `Instance.new` declara isso no log (`[gap] Instance.new(ScreenGui) indisponivel: requer o
heap do cliente (in-process)`). Para ver a UI é preciso destravar UMA destas vias (nenhuma é código
nosso): (a) cliente **sem** protetor em ambiente de teste, (b) loader de mods do bootstrapper, (c)
permissão/decisão do usuário sobre rodar com o protetor desativado. O artefato para quando isso existir
está pronto e é o `roblox/tool/injector.bat`.

## 1. Rotação de CFrame — era um defeito REAL no shim do Lua

Pergunta do pedido: "o `bridge_write_live_cframe()` escreve 12 floats; a documentação diz que a rotação
usa identidade". **Refutado por medição, com o defeito localizado:**

- o C++ da Ponte **sempre** escreveu 9 floats de rotação (`OFF_PRIM_ROT`) + 3 de posição
  (`OFF_PRIM_POS`) e lê de volta os 12 (`cframe_write`, `rbx_bridge.cpp`);
- o defeito estava no **shim CFrame do lado Lua** (`mod_instance.cpp`): o userdata guardava **só
  posição** (`struct CF { float x, y, z; }`), `CFrame.Angles` **não existia** (era `nil`, medido) e as
  **duas** vias de escrita (`part.CFrame = cf` do metamodelo e `br_newindex` da Ponte) liam apenas
  `X/Y/Z` do CFrame e forçavam rotação = identidade;
- `part.CFrame` **na leitura** não existia para BasePart (só Camera) → devolvia `nil` (medido:
  `attempt to index nil with 'Position'`).

Corrigido: `struct CF { float m[12]; }` (row-major do primitivo), `cf_push12`, `CFrame.Angles(rx,ry,rz)`
= `Rx*Ry*Rz`, `CFrame.new(x,y,z,r00..r22)`, `fromEulerAnglesXYZ`/`fromEulerAnglesYXZ` (aliases),
`__mul` (`CFrame*CFrame`, `CFrame*Vector3`), leitores `RightVector`/`UpVector`/`LookVector`/`Position`,
`cf_from_ud` exposto à Ponte (`rbx_cf_from_ud`) para a escrita carregar os 12 floats, e leitura de
`CFrame` para BasePart (9+3 no primitivo).

**Medido (VM):**
```
ROT pos=(0.000,100.000,0.000) right=(-0.000000,0.000000,-1.000000) up=(0.000000,1.000000,0.000000)
    look=(-1.000000,-0.000000,0.000000)
ROT 90y_correto=true
ROT forma12 right.z=-1.000000 pos.x=1.000
ROT cframe*vec=(-1.000000,100.000000,0.000000)
```
**Medido (alvo acoplado, memória real, via `bash /c/hv/grim_live.sh`):**
```
[log] CFRAME_BRIDGE: target=0.0,100.0,0.0 rot=[-0.000,0.000,1.000,0.000,1.000,0.000,-1.000,0.000,-0.000]
      (assign em Part/part), remote_ref=0x..., write_ok=true, readback=ok
GRIM READBACK pos=(0.000,100.000,0.000) delta_max=0.000000000
GRIM PASS rotacao_ida_e_volta (delta_max=0.000000000)
GRIM PASS rotacao_90y (right.z=-1.000000 look.x=-1.000000)
```

## 2. Polyfill `syn.*` (compatibilidade Wave)

Lua puro (`kPreludeSyn` em `rbx_adapter_lua.cpp`), dono único, **mais** o registro no ambiente por
`mod_env.cpp` (o prelúdio do adapter só entra em run composto; `hv1.run`/`--run` também tem syn). O
usuário pode sobrescrever cada função depois (guardas `if not syn.X`).

| API | comportamento medido |
|---|---|
| `syn.protect_gui(gui)` | marca `protected=1`; `Destroy` e `reap` **recusam** → `SYN_PROTECTED: gui preserved`; `g:Destroy()` devolve **false** e o objeto continua vivo (`vivo=true`) |
| `syn.addgui(gui)` | re-parenteia no `PlayerGui` corrente (`SYN_ADDGUI`); sem PlayerGui, loga e mantém no heap do host |
| `syn.connect(sig, fn)` | delega ao Event Bus (`hv1.bridge.on`) quando `sig` é string; usa `:Connect` quando o sinal tem método; devolve handle com `Disconnect` |
| `syn.protect_index(obj, key)` | chave protegida: escrita de **outro** `lua_State` é recusada (`SYN_PROTECTED_INDEX: write refused`); do dono que protegeu, passa |

Desvio declarado: a resolução de `hv1.bridge`/`hv1.__syn` é **na chamada** — este prelúdio roda no
bootstrap do ambiente, antes de a Ponte existir (capturar a referência deixava `B = nil`, medido).

## 3. Diagnóstico de UI no cliente real (pedido)

`UI_CREATE: class=.. name=.. parent_va=0x..`, `UI_PARENT_CHECK: player_gui_found=<true|false> va=0x..`
(na criação de classe de UI), `UI_ATTACH: success` / `UI_ATTACH_FAIL: player_gui_nil|parent_nil` (na
escrita de `Parent` e no `syn.addgui`). Exemplo medido no gate:
```
UI_CREATE: class=ScreenGui name=CompatHUD parent_va=0x0
UI_PARENT_CHECK: player_gui_found=false va=0x0 (parent_pedido=0x0)
```
**Rebind automático:** a Ponte verifica o `PlayerGui` a cada 120 ticks quando há slot de UI vivo e
re-ancora os slots no novo endereço, logando
`UI_REBIND: playergui 0x... -> 0x... (respawn), ui_slots=N reancorados=M` — sem o usuário rodar o script
de novo. (Não foi possível exercitar o respawn real: exige estar dentro do cliente.)

## 4. Erros do Luau no log (drop.out)

Já existia desde o v1.12 e continua: `set_log(native_log)` leva os `print` da VM in-process para
`<dir>\drop.out`, e o caminho `pcall` do adapter loga o erro (`rc != 0` → `native_log`). As falhas de
script aparecem com fonte e linha (`SCRIPT_ERROR: line N: ...` + trecho), como neste próprio Grim.

## 5. Artefatos e como rodar

```
roblox/tool/injector.bat                     # injeta hv1_native.dll no RobloxPlayerBeta (pid auto)
roblox/tool/baits/test_wave_grim.luau        # o teste visual: hrp + rotacao 90y + GUI + syn.addgui
roblox/tool/baits/syn_compat_check.luau      # checagens do syn.* + rotacao (usado pelo gate)
roblox/tool/verify-compat.sh                 # gate v1.15 (31 pass / 0 fail)
bash /c/hv/grim_live.sh <repo>               # mede a rotacao contra o alvo acoplado
```

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe  3880f9effe6a48f40d25e565898143829706a127827a29596671579b19f3dfcc
mo-rbx-ui.exe    f4d539aadb11586ca7d28671f817d49570d45f648d789852a3f45a31cd82ce7c
hv1_native.dll   905b9473a3eb7800423ca1c3a87ab923467da1a18be0c3ddbe6a43a5b626d6ef
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3  (sem rebuild)
```

## Pontos fracos auto-declarados

1. **A UI na tela continua bloqueada** pelo protetor do cliente (0xC000071C). Tudo o que se mediu de UI
   foi contra a bancada de memória — que é exatamente o que o pedido manda parar de usar, mas é o único
   processo com heap de instâncias que esta máquina oferece hoje.
2. **`syn.connect`** é fino: mapeia para o Event Bus quando recebe **string**; para um sinal "de verdade"
   do engine ainda não existe objeto de sinal na Ponte (o `Players.PlayerAdded` do cliente é traduzido
   pelo Event Bus, não por um `RBXScriptSignal` real).
3. **`syn.protect_index` protege contra outro `lua_State`**, não contra o dono (decisão declarada); e
   guarda no máximo 4 chaves por slot.
4. **`hv1.save_settings()`/`hv1.load_settings()`** (do pedido anterior) **não** foram implementados nesta
   rodada — ficam em aberto.
5. **Rebind automático** só exercitado no caminho de código (mudança de VA do PlayerGui); sem cliente
   real não houve respawn para provar.
6. O log do CFrame ganhou `rot=[...]` e **quebrou** o padrão do `verify-smoke.sh` (1 fail) — corrigido
   aqui; é o tipo de acoplamento frágil entre log e gate que continua valendo a pena eliminar.
