# v3.5.52 — Wave Runtime: âncora contra GC, resolver de módulos e o "Ace" (test_wave)

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` → **verify-prod 157 pass / 0 fail / 8 skip**
(8 skips = checagens que exigem o cliente vivo, fechado nesta rodada) e **verify-all 15 PASS / 0 FAIL / 3 SKIP**.
Seção nova **5v: 7/7 PASS**.

## 1. Script Anchor (persistência contra GC)

`lua_executor.{h,cpp}`: chave lógica `(L, place_id)` → ponteiro do Proto, com
`lx_wave_anchor_register` / `lx_wave_anchor_verify` / `lx_wave_anchor_set_proto` e o monitor
`lx_wave_monitor(L, place_id, ticks, interval_ms, probe, reinject, ctx, gc_event, out)`: a cada tick lê a
chave; se o Proto sumiu, re-injeta **o mesmo blob daquele place_id** e conta.

Medido (300 ticks × 100 ms = **33,6 s de relógio**):

```
MEASURE anchor: registrado L=0x13371337 place=987654321 proto=0xABC0 slot=0
MEASURE anchor: tick 3 -> Proto coletado, RE-INJETADO 0x100
MEASURE anchor: tick 7 -> Proto coletado, RE-INJETADO 0x200
MEASURE wave: plot=987654321 ticks=300 estaveis=298 gc=2 reinjecoes=2 proto=0x200
WAVE=OK
```

298/300 ticks com Proto vivo, 2 coletas simuladas, 2 re-injeções, processo estável no fim.

## 2. Module Resolver (namespace `_hv1_modules`)

`lx_wave_module_scan(blob, len, mods, nmods, &sites)`: varre o blob **principal** pelas constantes de
string `_hv1_modules.<nome>`, casa cada nome com um blob **pré-compilado** e publica o vínculo.

```
WAVE principal: 1822 B
WAVE modulo: cframe_lock = 1592 B      (fonte 2168 B)
WAVE modulo: telemetry   =  950 B      (fonte 1024 B)
MEASURE module: require("_hv1_modules.telemetry")   -> blob 950 B  (bound=1)
MEASURE module: require("_hv1_modules.cframe_lock") -> blob 1592 B (bound=1)
WAVE requires: sites=2 modulos=2 ligados=2
```

## 3. O "Ace" — `roblox/tool/baits/test_wave.luau`

Cria `ScreenGui` + `TextButton` ("Teleportar + Lock"), teleporta o `HumanoidRootPart` para
`Vector3.new(0,100,0)`, liga o lock (`_hv1_target_pos`) e loga pela telemetria carregada por
`require("_hv1_modules.telemetry")`. Laço `while _G._hv1_wave_alive do … task.wait(1) end` — quem
impede o Proto de morrer é a âncora do loader.

Bytecode do Ace (medido): `blob=1822 B dep=1 keys="Character,Players,LocalPlayer,PlayerGui"` →
o gate aplica `DENY_NO_PLAYER` se o LocalPlayer não estiver certificado.

### O snippet do CFrame Lock (`modules/cframe_lock.luau`)

`RunService.Heartbeat:Connect(...)` a cada frame: lê `_G._hv1_target_pos`, compara com a posição do
`HumanoidRootPart`; se o servidor "puxou" (> 0.01 studs), incrementa **`server_correction_count`**,
grava **`delta_cframe`** e reescreve o `CFrame`. `lock.stats()` expõe os contadores; `_G._hv1_lock`
deixa o estado visível para o wave.

## 4. Checagens novas (seção 5v)

`os dois modulos do namespace compilam` · `require("_hv1_modules.x") resolvido para o blob certo (2 sites,
2 ligados)` · `monitor de 30 s: 300 ticks, 298 estaveis, 2 GCs, 2 re-injecoes` · `Wave Runtime OK (ancora
+ resolver)` · `o Ace e' dep=1 (usa Players/Character)` · `chaves de dependencia identificadas`.

## Pontos fracos declarados (o que NÃO foi medido, e por quê)

1. **A GC é simulada.** A bancada (`rcm_selftest --vm-victim`) é uma VM **falsa** (páginas de dados com
   layout medido, `f_call` devolve 42): não existe coletor Luau ali. O que está medido é o **laço** do
   monitor (leitura da chave → detecção → re-injeção) com o evento de GC injetado nos ticks 3 e 7.
2. **O Ace não rodou dentro do jogo.** `--run` contra `RobloxPlayerBeta.exe` é recusado por desenho
   (`ERROR_PROTECTED_TARGET`) e o cliente estava fechado nesta rodada. O que está medido: compilação
   (1822 B), resolução dos dois módulos, varredura de dependência (dep=1) e o monitor de 30 s.
3. **O hook de Heartbeat** é código Luau entregue (`modules/cframe_lock.luau`), não executado: sem jogo
   aberto não há `RunService.Heartbeat` para conectar. `server_correction_count`/`delta_cframe` são
   medidos pelo próprio lock em produção — o número real só existe lá.
4. O resolver casa por **nome de constante** no blob: `require` com o nome montado em runtime
   (`"_hv1_modules." .. x`) não é resolvido por esta varredura (é a mesma limitação do oráculo de concat,
   que existe para *detectar*; aqui ele não *resolve* sem o valor).
5. A âncora é um registro por `(L, place_id)` com 8 slots (`LX_ANCHOR_MAX`): mais de 8 estados/places
   simultâneos exigem aumentar o array (o registro é em memória do loader, não na lua_State real).

## Arquivos

`roblox/tool/probes/lua_executor.{h,cpp}` (Wave Runtime: anchor + monitor + resolver),
`rcm_selftest.cpp` (`--wave-runtime <main> <mods> <ticks> [intervalo_ms]`),
`roblox/tool/baits/test_wave.luau` (o Ace), `roblox/tool/modules/telemetry.luau`,
`roblox/tool/modules/cframe_lock.luau` (+ cópia em `baits/cframe_lock.luau`),
`roblox/tool/verify-prod.sh` (seção 5v).

Binários (`sha256`; fonte: `release-notes-v3.5.52.sha256`):
- `hv_dr.exe`         57193e239f49f5fc44a7e2e3505f5351e18970c55e7227874b9d5c47420e271f
- `rcm_selftest.exe`  bc8e2d759a000ce9b122f31ea0cf268d951ac3b7b175b592cea63345b3dc7cf6
- `state_scanner.exe` 9458c317c5aabbe6478c285236306d85f6600202ee961999a884bcd0b05d3de2

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3