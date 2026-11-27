# HV-1 v1.3 — Integrity Verifier, Wave Sandbox, Wave Telemetry

Laudo com números medidos. Gate do v1.3: `bash roblox/tool/verify-secure.sh`
Suítes preservadas: verify-prod 228, verify-wave 39, verify-composer 30.

---

## 1. Integrity Verifier (Anti-Tamper)

`roblox/src/rbx_integrity.cpp`: SHA256 do **próprio binário** (`GetModuleFileNameA` + leitura em
streaming, não `argv[0]`) comparado com o baseline gravado na build.

**Baseline = JSON-lines, uma entrada por binário do produto** (CLI e painel):

```
{"binary":"mo-rbx-host.exe","sha256":"047d9737…32fe","built":"2026-11-17T20:08:41Z"}
{"binary":"mo-rbx-ui.exe","sha256":"91432c69…1767","built":"2026-11-17T20:08:46Z"}
```

`build-host.bat` grava a própria entrada (`--write-baseline`) e `build-ui.bat` registra o painel via
`--write-baseline-for` — o painel não tem CLI, quem escreve é o host.

**Recusa medida** (cópia com o MESMO nome, 1 byte trocado no offset 780800):

```
$ hv_dr 0 --compose ...          # (o binário bom segue normal)
$ v13_tamper/mo-rbx-host.exe --exec "print('NAO_DEVERIA_RODAR')"
SECURITY_VIOLATION: INTEGRITY_CHECK_FAILED (baseline mismatch: esperado=047d9737… obtido=7f064663…)
REFUSED: execucao recusada pelo Integrity Verifier (binario nao confere com o baseline)
exit=9   e o script NAO executou
```

A checagem roda **antes do canal e do `luaL_newstate`**: binário adulterado não abre VM, não lê o
cliente e não executa script. Também vale para `--sandbox-child` (gate cobre). Sem entrada no baseline
= recusa com `INTEGRITY_NO_BASELINE` (fail-closed), medido.

`--selftest` é **isento por desenho** (é o caminho de diagnóstico que precisa funcionar quando a
integridade não pode ser estabelecida) — declarado, não escondido.

**Limite real:** detecta tampering **em disco**. Não detecta patch **em memória** de um processo já em
execução — quem escreve na imagem pode desviar a checagem antes de ela rodar. Contra isso existem as
outras camadas (escrita alinhada a página, DR/VEH), e nenhuma delas se chama "imune".

---

## 2. Wave Sandbox (Safe-Mode)

`roblox/src/rbx_sandbox.cpp`: o wave roda num `lua_State` **separado**, com ambiente montado por lista
de permissão.

| Permitido | Recusado |
|---|---|
| base seguro (pairs/ipairs/type/tostring/tonumber/select/error/assert/pcall/xpcall/next/rawget/rawset/unpack), `math`, `string`, `table`, `utf8`, `coroutine`, `print`/`warn` (capturados), `hv1.telemetry` | `os`, `io`, `debug`, `package`, `game`, `Instance`, `workspace`, `Players`, `require`, `loadstring`, `loadfile`, `dofile`, `getfenv`, `setfenv`, `collectgarbage`, `writefile`, `readfile`, `request`, `getgenv`, `hookfunction`, `setclipboard`, input (`keypress`/`mouse1click`), … — **36 globais negados** |

Duas garantias independentes: (a) **estado separado** — não há ponte para o VM do executor, então não
existe "escapatória por upvalue"; (b) **erro nomeado** em vez de `nil`, porque `nil` daria
`attempt to index nil with 'execute'` e o usuário não saberia que foi o sandbox.

```
os.execute("dir")          → SANDBOX_VIOLATION: os.execute is not allowed in the Wave Sandbox   (status 2)
writefile("x","y")         → SANDBOX_VIOLATION: writefile is not allowed in the Wave Sandbox    (status 2)
getfenv()                  → SANDBOX_VIOLATION: getfenv is not allowed in the Wave Sandbox      (status 2)
print("ola") return 6*7    → ok=true, logs[1]="ola", resultado 42
```

**Teto de tempo — medido, não suposto.** Nesta build do Luau (release/745 pinada em `C:/hv/luau`) o
`callbacks->interrupt` **não é chamado em back-edge de laço**: um wave de 200.000 iterações com budget
de 1 ms roda até o fim (medido). Cooperação não existe, então o teto duro é **por processo**:
`hv1.sandbox.run_guarded(src, ms)` roda o wave em `mo-rbx-host.exe --sandbox-child` e mata o filho com
`TerminateProcess` no prazo.

```
$ hv1.sandbox.run_guarded('while true do end', 150)
killed=true status=3 ms=875
err=SANDBOX_TIMEOUT: o wave excedeu 150 ms e o processo filho foi encerrado
(depois do kill) hv1.integrity.verify() == true   → o host continua vivo e verificando
```

875 ms = 150 ms de orçamento + 700 ms de folga do `WaitForSingleObject` + spawn. `run()` (in-process)
**não tem teto** — o nome diz isso, e o gate só cobra teto de `run_guarded`.

---

## 3. Wave Telemetry (Insight)

`roblox/src/rbx_telemetry.cpp`: contadores por primitiva, alimentados **no ponto de execução** (o Core
Runtime gerado pelo composer chama `hv1.telemetry.record(kind)`), não no parser do JSON — um wave que
declara `mirror` e nunca roda a primitiva conta `0` (check dedicado no gate).

Regra de contagem declarada: **uso = execução da primitiva (tentativa)**, não sucesso. Sem personagem
(o cliente está no menu) a primitiva roda e falha; o contador registra a execução e o
`CORE.state.teleports` registra os sucessos — são métricas diferentes.

```
$ 50 ticks do wave t50 (teleport) + 20 ticks do wave a20 (afk)
teleport=50 afk=20 mirror=0 total=70
TELEMETRY: teleport=50, afk=20, mirror=0        ← formato do contrato, literal
top=teleport=50,afk=20
```

O HUD (`CORE.hud()`) passou a compor CPU + telemetria:
`HV_CPU: 0.08ms/frame | TELEMETRY: teleport=50, afk=20, mirror=0 | err=0`.

---

## 4. Ace v1.3 — `roblox/tool/baits/test_wave_resilient_v13.luau`

20 checks, `ACE DONE pass=20 fail=0`, compila pelo encoder do cliente (blob 5800 B).

**Desvio de nome declarado:** o briefing pede `test_wave_resilient.luau`, mas esse caminho já é o Ace
da **v1.0** (HUD de FPS + drift + stress) e está **pinado pelo `verify-prod.sh` §5x** ("Ace v1.0
compila"). Sobrescrevê-lo apagaria o artefato histórico e mudaria o sentido de um check da suíte de 228
sem mudar a contagem. O gate do v1.3 verifica que o arquivo da v1.0 continua intacto
(`git status --porcelain … == 0`).

```
ACE PASS integrity.ok / integrity.veredito / integrity.sha256_64 / integrity.baseline_bate
ACE PASS sandbox.hostil_bloqueado / violacao_nomeada / fs_bloqueado / bom_roda / print_capturado
ACE PASS sandbox.timeout_kill (status=3 killed=true ms=875) / timeout_nomeado / host_sobreviveu
ACE PASS sandbox.lista_permissao (36 globais negados)
ACE PASS telemetry.teleport_50 (50) / afk_20 (20) / mirror_0 / hud_contrato / top3
HUD TELEMETRY: teleport=50, afk=20, mirror=0
```

---

## 5. Evidência

| Artefato | Caminho |
|---|---|
| Gate v1.3 (32 PASS / 0 FAIL / 0 SKIP sem build; 35 com build) | `C:/hv/v13-secure-gate.log` |
| Baseline da build | `C:/hv/hv1_baseline.json` |
| Suíte canônica (5 gates) | `C:/hv/run_tests_*.txt` |
| Ace compilado (blob do cliente) | `C:/hv/ace_v13.luac` |

**Sobre "MCP":** sem MCP nesta rodada, medido: `mcp__hv2__hv_status` → `hv2ctl falhou` (direto:
`pipe hv2-ctl indisponivel (executor nao esta rodando)`); MCP de Studio exige Studio aberto e não há
`RobloxStudioBeta.exe` nem `.rbxl` na máquina. Instrumento: CLI do produto.

---

## 6. Pontos fracos auto-declarados

1. **Integridade é de disco, não de memória.** Patch in-process não é pego por esta camada.
2. **O baseline é gravável por quem tem o disco.** É integridade de *transporte*; um atacante que
   reescreve binário **e** baseline não é detectado. Proteção real exigiria âncora fora da máquina.
3. **`run()` in-process não tem teto de tempo** (Luau/745 sem safepoint em laço). `run_guarded()` tem,
   ao custo de um spawn (~700 ms de folga + 10–30 ms).
4. **Sandbox é de ambiente, não de recursos**: um wave que aloca 1 GB dentro do teto ainda consome a
   memória do filho (não há limite de heap configurado).
5. **Telemetria conta tentativa**, não sucesso; e vive na memória do processo (não sobrevive a restart).
6. **O Ace v1.3 não usa o nome pedido** (`test_wave_resilient.luau` está pinado pela v1.0).
7. **`mo-client.dll` não foi reconstruída** (fonte inalterada; header do MinHook ausente na bancada).