# HV-1 v1.1 — Wave IDE: o que foi entregue, medido

Este documento é o laudo técnico do v1.1. Ele existe porque três das premissas do briefing não se
sustentam como foram escritas, e implementar a frase em vez da medição produziria código que passa no
teste e não faz nada. Cada seção fecha com **o comando que mede** e o número que ele devolveu.

Gate canônico do v1.1: `bash roblox/tool/verify-wave.sh`
Suíte v1.0 (não pode regredir): `bash roblox/tool/verify-prod.sh` (228 checks)

---

## 1. Script Debugger (Error Interception) — ENTREGUE

**O problema real, medido.** Um erro de script chegava ao usuário como
`[string "C:/hv/probe_dbg.luau"]:15: attempt to index nil with 'CFrame'` — sem o texto da linha, sem
saber qual chunk do usuário era, e erro de topo de script morria no `FAIL:` do host.

**O que foi implementado** (`roblox/src/rbx_debugger.cpp`, 500 linhas):

1. `pcall` e `xpcall` do ambiente global passam a ser closures que chamam a função **original**
   (guardada como upvalue). Interceptar não muda semântica:
   multi-retorno preservado (`n=4` para `pcall(f)` com 3 resultados), erro devolvido é o MESMO objeto.
2. `exec_source` passa a rodar sob um *message handler* que registra o erro e devolve o objeto
   original intacto — o `FAIL:` que o CI lê continua idêntico ao de antes do v1.1.
3. Ring buffer de 64 erros com `seq`, `line`, `chunk`, `message`, `source_line`, `trace` e `text`
   (`SCRIPT_ERROR: line N: ...`), exposto em `hv1.debugger.errors/last/count/clear/verbose`.
4. **Mapeamento bytecode → linha**: o chunk é compilado com `debugLevel=1` (`rbx_compiler.cpp`), então
   o prefixo `<chunk>:<linha>:` da mensagem vem da tabela de linhas do bytecode; o texto da linha vem
   da tabela de chunks registrada em `exec_source`/`require`. O laudo publica `mapped=0/1` — quando a
   tabela não tem o chunk, ele diz `mapped=0` em vez de inventar a linha.

**Prova de que a linha vem do bytecode, não de heurística de texto**
(`hv1.debugger.maptest`, compila o MESMO fonte com e sem tabela de linhas):

```
maptest('local a\nlocal b = nil\nlocal c = b.CFrame\nreturn c')
  with_debug=3   without_debug=0
```

Erro na 3ª linha só é localizado quando o compilador emite a tabela de linhas. É a medição que
separa "eu acho a linha" de "o bytecode carrega a linha".

**Log de aceitação (linha 15 de uma fonte com 16 linhas):**

```
[log] SCRIPT_ERROR: line 15: attempt to index nil with 'CFrame'
[log]   chunk=[string "C:/hv/probe_dbg.luau"] mapped=1
[log]   fonte: local v = obj.CFrame
[log]   trace: [string "C:/hv/probe_dbg.luau"]:15
```

Divergência declarada com o texto do briefing: o Luau diz `attempt to index nil with 'CFrame'`; o
formato `attempt to index a nil value (field 'CFrame')` é do Lua 5.1/LuaJIT. O logger normaliza o
**prefixo** (`SCRIPT_ERROR: line N:`) e mantém a mensagem da VM como ela é — reescrever a mensagem da
engine seria maquiar o instrumento.

**Erro de sintaxe (o caso literal do briefing):** `--check` e `--run` passam a localizar erro de
sintaxe pelo Parser do Luau e publicam `line N: <mensagem>`:

```
$ mo-rbx-host.exe --check C:/hv/v11-syntax15.luau     # linha 15 do arquivo: "local x = = 5"
[log] SCRIPT_ERROR: line 15: Expected identifier when parsing expression, got '='
SYNTAX-FAIL: line 15: Expected identifier when parsing expression, got '='
```

**Limite medido:** se um handler de `xpcall` do usuário reescrever a mensagem (ex.: prefixar `H:`),
o registro sai `line=0, mapped=0`. A primeira versão aceitava posição no meio da string e lia
`H:exec:1: boom` como `chunk=H:exec`; a regra agora exige que o chunk candidato não tenha `:` fora do
padrão de letra de drive, então o caso vira fail-closed em vez de chunk inventado.

Custo medido do hook: `pcall` com erro = **0,23 ms**.

---

## 2. "Server-Side Mirror" / Ghost — PREMISSA REFUTADA; entregue o que existe

**O briefing afirma:** "hook no `ReplicatedFirst` que permita ao usuário injetar um *ghost* script no
servidor; o ghost roda em contexto separado com acesso a serviços do servidor".

**Medição/refutação, em três frentes:**

| # | Afirmação do briefing | Medido | Veredito |
|---|---|---|---|
| a | `ReplicatedFirst` permite empurrar código para o servidor | O serviço replica **servidor → cliente** e só no join; mudanças feitas depois não replicam (doc oficial: "contents are replicated to all clients (but not back to the server)") | falso |
| b | Existe um canal de execução no servidor a partir do cliente | O instrumento executa no processo `RobloxPlayerBeta.exe` (cliente). `RunService.IsServer` não existe como canal; o DataModel lido é o do cliente (`aob_live.py` devolve `datamodel=0x...` do processo do jogador) | falso |
| c | O ghost "loga a posição de todos os jogadores, não só do local" | **verdadeiro, e não precisa do servidor**: os personagens de todos os jogadores são replicados para o cliente | satisfazível no cliente |

O instrumento também não tem `Instance.new` (declarado ABSENT no manifesto de módulos desde a v1.0):
"criar um Script em `ReplicatedFirst`" não é uma operação que exista neste desenho — e mesmo se
existisse, seria um `Script` local do cliente, sem autoridade no servidor.

**O que foi entregue em vez disso** (`roblox/tool/hub/marketplace/ghost.luau`):
um **Mirror sobre o estado replicado**. Ele devolve, por jogador, `name`, `userid`, `is_local` e a
posição do `HumanoidRootPart`, com `source="replicated-client"` e `authoritative=false` — declarando
a limitação em vez de escondê-la: posições no cliente são **interpoladas** (há latência de
replicação), então não são a verdade do servidor.

**Medições do mirror:**

- Com cliente **em jogo**, o Ace imprime uma linha `GHOST_PLAYER` por jogador (`verify-wave.sh` §7).
- Com cliente **sem DataModel** (menu/loading — estado em que o cliente estava nesta rodada), o módulo
  devolve `GHOST_NO_DATAMODEL` em vez de estourar, e o gate marca **SKIP com motivo**, não PASS.
- A travessia `Players → Character → HumanoidRootPart → Position` é medida com fixture de 3 jogadores
  (um sem personagem) dentro do gate:

```
FIXTURE count=3 with_pos=2 local=true third_pos=nil
```

**O caminho server-side legítimo** (que não é injeção): um `Script` em `ServerScriptService` do lugar
do próprio usuário, publicado por ele no Studio. Não foi medido porque **não há Roblox Studio nesta
máquina** (`tasklist` sem `RobloxStudioBeta.exe`, nenhum `.rbxl` no disco) — condição que destrava:
abrir o Studio com o lugar e rodar o snippet de lá.

---

## 3. Script Marketplace / Virtual Module System — ENTREGUE

`require("hv1://marketplace/<nome>")` resolve para um módulo publicado no hub, baixado por HTTP e
cacheado em `C:/hv/marketplace/`. Implementação em `roblox/src/rbx_market.cpp`; o download usa o
`request` do `mod_http` (WinHTTP já testado) — não existe segunda implementação de HTTP no repo.

Contrato, cada item verificado por execução:

| Item | Comportamento | Medido |
|---|---|---|
| cache-first | blob + sidecar `.sha256` locais, sem rede | `net=false cache=true` (2º processo) |
| verificação | só entra no cache o blob cujo sha256 bate com o publicado | `sha errado -> MARKET_SHA_MISMATCH`; **nem blob nem sidecar são gravados** |
| auto-heal | cache corrompido é descartado e re-baixado | `cache adulterado -> re-baixa` (`name=top_waves`, não `ADULTERADO`) |
| carga única | mesmo valor para `require` repetido | `same=true vm_cache=true` |
| offline | hub fora do ar + cache válido continua funcionando | `offline_ok=true`; sem cache: erro nomeado |
| esquema | `hv1://outra-coisa/...` recusado | `esquema nao suportado` |

**Números:** blob `top_waves.luau` = 1209 B, sha256
`5033a9ad825f4ba583161c8ab3d0d8152ff987f50bb3b269fe8a7b7d2c85fc1a`; primeira carga (HTTP + sha +
compilação + execução) **11,1 ms**; hit no cache de VM **0,0018 ms**.

**Divergência declarada:** o briefing pede "blob pré-compilado". O cache em disco guarda **fonte +
sha256**, e a compilação acontece a cada carga (11 ms no total, medido). Pré-compilar no disco
amarraria o cache à versão do Luau do dia e produziria um blob inválido depois de um update do
cliente — o modo de falha silencioso que a v1.0 passou a rodada inteira consertando.

Duas correções que o próprio gate revelou (ambas no mesmo turno, não em nota de rodapé):

1. **Gate de status HTTP**: um 404 do hub tem corpo (a página de erro) e era aceito como blob. Agora só
   2xx entra; medido `MARKET_FETCH_FAIL (http=404)`.
2. **Sidecar gravado antes da verificação**: o `0000...` publicado num hub hostil ficava no cache sem
   blob e envenenava a carga seguinte (mesmo com hub bom): `MARKET_SHA_MISMATCH` num módulo correto.
   Agora o sidecar só é gravado depois do blob verificado — com regressão no gate
   (`sha errado NAO grava sidecar`).

---

## 4. Ace v1.1 — `roblox/tool/baits/test_wave_premium.luau`

Compila com o encoder do cliente (`hv_compile ... client` → `COMPILE=OK`, blob 5107 B) e roda no
host. Com cliente em jogo: 22 checks (19 sem o mirror + 3 do mirror). Com cliente sem DataModel:
`ACE DONE pass=19 fail=3`, e os 3 FAIL são exatamente o mirror, com o motivo no detalhe
(`GHOST_NO_DATAMODEL`) — falha explícita, não PASS falso.

---

## 5. Evidência: o que foi executado

| Artefato | Caminho |
|---|---|
| Gate v1.1 (39 PASS / 0 FAIL / 1 SKIP) | `C:/hv/v11-wave-gate.log` |
| Suíte v1.0 (228 checks) | `C:/hv/v11-verify-prod.log` |
| Selftest Luau + encoder (89/0) | dentro do gate, §2 |
| Log do servidor do hub | `C:/hv/v11-hub-server.log` |
| Poll do DataModel do cliente | `C:/hv/dm-poll.log` |
| Ace compilado (blob do cliente) | `C:/hv/wave_prem_v11.luac` + `C:/hv/wave_prem_v11.log` |

**Sobre "MCP Logs":** esta rodada não teve MCP. Medido, não presumido:
- `mcp__hv2__hv_status` → `hv2ctl falhou`; executado direto, `hv2ctl.exe uis {"cmd":"status"}` →
  `{"ok":false,"error":"pipe hv2-ctl indisponivel (executor nao esta rodando)"}`.
- Os MCP de Studio exigem Studio aberto (`get_connected_instances` sem instância; nenhum
  `RobloxStudioBeta.exe` no `tasklist`, nenhum `.rbxl` no disco).
O instrumento usado foi o CLI legítimo (`mo-rbx-host.exe`, canal UM read-only sobre o processo do
jogador), que é o mesmo caminho que os gates da v1.0 usam.

---

## 6. Pontos fracos auto-declarados

1. **O mirror não é o servidor.** É leitura do estado replicado, `authoritative=false`. Quem precisar
   da posição autoritativa precisa de código no lugar (ServerScriptService), que este produto não
   injeta.
2. **A medição do mirror com jogadores reais ficou SKIP** nesta rodada: o cliente estava sem
   DataModel (menu). O gate detecta e diz o motivo; não converte em PASS.
3. **Erro reescrito por handler de `xpcall` não é mapeado** (`line=0`) — decisão fail-closed, com o
   caso de teste fixando o comportamento.
4. **Hook de `pcall` só cobre erro que passa por `pcall`/`xpcall`.** Erro de topo é coberto pelo
   message handler do `exec_source`, não pelo hook.
5. **O hub não está publicado.** O default de `HV1_MARKETPLACE_URL` (`https://hv1.local/marketplace/`)
   falha de propósito; o gate sobe um hub local. Publicar é operação, não código.
6. **`server` do "ghost" inexistente** é refutação por documento + medição do instrumento, não por
   experimento no servidor (não há servidor acessível desta máquina).