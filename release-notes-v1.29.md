# HV-1 v1.29 — LAUDO: Gate 0 reprovou a rodada; os caminhos de falha foram medidos e dois gaps reais apareceram

**Sem bump de versão** (`version.json` segue 1.27): o aceite (verify-all 12/0/**0** + verify-bridge
`fail=0` contra o cliente) não foi atingido, e a própria ordem de serviço manda parar no Gate 0.
Bumpar aqui seria declarar um release inexistente.

## 1. Gate 0 — bloqueio (medido, 3/3 probes)

```
bash roblox/tool/probes/client_ready.sh 3 10   ->  rc=1 (menu/loading)
CLIENT_READY tentativa=1 pid=27568 ok=False place_id=None datamodel=0 regions=1584 readable=79511552
CLIENT_READY tentativa=2 pid=27568 ok=False place_id=None datamodel=0 regions=1583 readable=79667200
CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1582 readable=79687680
log do cliente: ultimo [FLog::GameJoinLoadTime] placeid:97927337336367 as 04:45 (universeid 10292);
                depois do join, so' SessionL2ValidationHelper/heartbeat (ultima linha 06:21)
```

Leitura: o instrumento **lê** o cliente (regions≈1583, ~79,7 MB) — o que falta é o DataModel. O cliente
saiu do place. **Destrava: entrar nesse place (ação do dono)**; sem isso a rodada não mede (ordem 1).

## 2. Item 3 (canal UM) — **JÁ SATISFEITO** no estado de menu

O canal UM abre no cliente real, contra o processo certo:

```
canal=UM pid=27568          (mo-rbx-host --attach 27568 --run ...)
[log] attach-UM pid=27568 peb=0x439BBB000 base=0x7FF7C6BC0000
```

Nenhum erro de criação de seção a reportar; não houve troca de canal. Este item não depende de DataModel.

## 3. Item 2 (read puro) — falha nomeada por símbolo

```
READ game.PlaceId ok=true  v=0          <- legivel (0 = menu)
READ game.JobId   ok=true  v=
READ workspace.Name ok=false err=attempt to index nil with 'Name'
READ Color3.R     ok=true  v=1          <- satisfaz o criterio C=1
```

Ou seja: `Color3` (local) e `PlaceId` leem; `workspace` está **nil** porque o DataModel não existe —
exatamente o que o `dm=0` do Gate 0 prediz. Nada foi escrito no cliente (só `--attach --run` de leitura).

## 4. Item 4 (bridge contra o cliente) — dois gaps reais, ambos medidos

Gap A (arquitetural, verificado no código): o `verify-bridge.sh` **hardcoda** o alvo de bancada
(`TARGET=$HV/bridge_target.exe`, ele mesmo sobe e mata) e os checks do §4 dependem do comportamento
roteirizado dele (`TARGET NOW pos=...` como fonte independente; 2º jogador injetado em t+8 s). Não são
portáveis ao cliente sem reescrever o bait — feito aqui no arquivo próprio
`roblox/tool/baits/v129_client_check.luau`.

Gap B (produto, medido com o bait novo, critério "não caiu no heap do host"):

| serviço | bancada (DataModel legível) | cliente em menu |
|---|---|---|
| Players | ok=true (`Players (0x1C51A199FE0)`, sem tag) | ok=false `host_heap=true` |
| Workspace | ok=true (`Workspace (0x1C51A199CD0)`) | ok=false `host_heap=true` |
| ReplicatedStorage | **ok=false `host_heap=true`** | ok=false `host_heap=true` |
| RunService | **ok=false `host_heap=true`** | ok=false `host_heap=true` |
| **SUMMARY** | **2/4** | **0/4** |
| LATENCY REAL | samples_total=2, max 0.102 ms | samples_total=1, max 0.067 ms |

Dois achados com consequência direta no aceite:
1. **Falso verde evitável**: no cliente sem DataModel, `B.get_service(...)` devolve o objeto do **heap do
   host** (`heap=host`) e um check que só pergunte "resolveu?" passaria verde apontando para a mesa
   errada. O critério correto (implementado) é `ok E NÃO heap=host`.
2. **Gap de produto**: mesmo com DataModel legível (bancada), **`ReplicatedStorage` e `RunService` caem
   no heap do host** — o Service Router só entrega 2 de 4 serviços. Com esse gap, o aceite "verify-bridge
   `fail=0` contra o cliente" não é atingível nem com o cliente em jogo, sem antes corrigir o roteador.

## 5. O que NÃO foi entregue (explicitado)

1. **verify-all 12 PASS / 0 FAIL / 0 SKIP**: bloqueado no Gate 0 (`dm=0`) — segue 9 PASS / 0 FAIL / 3
   SKIP, com o motivo numerado impresso (item 5 da ordem: SKIP legítimo em menu).
2. **Read completo (W=Workspace)**: `workspace` é nil no menu; `PlaceId=0` e `C=1` já leem.
3. **verify-bridge contra o cliente**: não executado como suíte; medido pelo bait novo (0/4 serviços no
   heap do cliente) e o gap B acima impede o `fail=0` mesmo em jogo.
4. **Bump/release 1.29**: não feito (sem aceite).
5. Nenhuma escrita no cliente: só `--attach` (canal UM de leitura) e `aob_live.py`.

## 6. Verificação canônica

```
bash scripts/run_tests.sh --no-build   ->  EXIT=0 | WALL_S=321   (foreground, dentro do corte de 420 s)
verify-all: 9 PASS / 0 FAIL / 3 SKIP (motivo numerado por SKIP)
```

## 7. Refutação explícita de premissa

A ordem supõe que rodar "os checks do verify-bridge apontando para o cliente" é uma troca de alvo. **A
medição derruba isso em dois níveis**: (a) os checks do §4 usam o alvo de bancada como *fonte
independente* (`TARGET NOW pos=`), logo não há como apontá-los ao cliente sem outro bait; (b) para os
checks de serviço que restam, o roteador hoje entrega **2/4** serviços no heap do alvo — então "apontar
para o cliente" daria `fail>0` por defeito de produto, não por ambiente. Isso não invalida o objetivo:
redefine o próximo passo (corrigir/entender o roteador nos 2 serviços que faltam) antes do aceite.
