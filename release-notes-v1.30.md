# HV-1 v1.30 — Gap do roteador RESOLVIDO no fixture; alvo externo no verify-bridge entregue; cliente ainda fora do place

**Sem bump** (`version.json` segue 1.27): os itens 4/5/6 dependem do cliente em jogo e o Gate 0 reprovou.

## 0. Números desta rodada

| medida | antes | agora |
|---|---|---|
| bait v129, 4 serviços, bancada | 2/4 | **4/4** |
| bait v129, cliente em menu | 0/4 | 0/4 (inalterado, correto) |
| verify-bridge default | 33/0 | **34/0** (check novo de 4/4) |
| verify-bridge alvo externo (bancada por fora) | não existia | **34/0**, sem spawn/kill, alvo vivo |
| verify-bridge alvo externo, pid falso | — | **22 pass / 11 FAIL** (não-vacuidade) |
| verify-all | 9/0/3 | 9/0/3 (menu) |
| Gate 0 | rc=1 dm=0 | rc=1 dm=0 regions=1596 readable=80093184 |

## 1. Item 1 (BLOQUEANTE) — hipótese (i) CONFIRMADA e corrigida

Prova por leitura do fixture: `roblox/tool/probes/bridge_target.cpp` criava só dois nós no DataModel:

```c
unsigned char* ws    = new_inst(mkclass("Workspace"), mkname("Workspace"));   // l.139
unsigned char* plsvc = new_inst(mkclass("Players"),   mkname("Players"));     // l.140
unsigned char* dmkids[2] = { plsvc, ws };  set_children(&dm[0], dmkids, 2, 2);
```

`ReplicatedStorage` e `RunService` **não existiam** no alvo. Logo o fallback `heap=host` do roteador era
**correto para um alvo pobre** — não era bug de produto. Fixture corrigido (`dmkids[4]`, `set_parent` dos
dois novos). Medido depois, com o log de motivo instrumentado por serviço:

```
SERVICE_RESOLVED: name=Players,           remote_ref=0x2B313A49FE0, cached=0 (heap=client), reason=datamodel_walk
SERVICE_RESOLVED: name=Workspace,         remote_ref=0x2B313A49CD0, cached=0 (heap=client), reason=datamodel_walk
SERVICE_RESOLVED: name=ReplicatedStorage, remote_ref=0x2B313A4A2F0, cached=0 (heap=client), reason=datamodel_walk
SERVICE_RESOLVED: name=RunService,        remote_ref=0x2B313A4A600, cached=0 (heap=client), reason=datamodel_walk
V129 SUMMARY servicos_no_heap_do_cliente=4/4
```

`l_br_get_service` passou a logar o motivo em todos os ramos: `reason=cache_hit`,
`reason=datamodel_walk`, `reason=resolve_falhou` (DataModel existe e não achou) vs
`reason=absent_no_datamodel` (nem DataModel). Comportamento de resolução **inalterado**.

## 2. Item 2 — `HV_BRIDGE_TARGET_PID` (habilitador)

`verify-bridge.sh` §4: com a variável setada, não sobe nem mata `bridge_target.exe`, usa o pid dado e
exige "alvo externo vivo"; `TGT_LOG` aponta para o log do alvo do caller. Sem a variável, o caminho é o
de antes (medido: 34/0 default).

Provas:
- **não-vacuidade**: `HV_BRIDGE_TARGET_PID=999999` → `FAIL alvo externo vivo got=[0] want=[1]` + 10
  outros FAILs nomeados; `TOTAL: 22 pass, 11 fail` (nunca verde).
- **alvo externo real**: bancada subida por fora (`bridge_target.exe 4000`), pid passado →
  `PASS alvo externo vivo (1)` e `TOTAL: 34 pass, 0 fail, 0 skip`; o alvo **sobreviveu** ao fim
  (`tasklist` → pid 29192 ainda listado), provando que a suíte não matou o alvo do caller.

## 3. Bugs de gate encontrados nesta rodada (corrigidos, com diff)

1. **`CPID` lido do output errado** em `verify-all.sh`: o pid era procurado no output do `--exec`, que
   nunca imprime `canal=`; `CPID` ficava vazio → `aob_live.py 0` → a comparação PlaceId CLI x sonda
   era **impossível de passar** mesmo com o cliente em jogo. Agora o pid vem do output do `--run --attach`.
2. **Regra "nenhum check verde com heap=host"**: implementada dentro do check existente
   `workspace/Color3` (grep de `(heap=host)` tem de dar 0), preservando o total de 12 do verify-all, e
   no `verify-bridge` como check novo de 4/4.
3. **Gate de hashes pegou o rebuild**: `FAIL nota host got=632c67c6... want=76efaee5...`. A nota pinada
   (v1.27) foi atualizada por nome de binário — e um replace cego meu acertou também a linha da UI, que
   foi corrigida para `21e270db...` (sha256 real de `mo-rbx-ui.exe`). `verify-all` voltou a 8 PASS/1 FAIL,
   com o único FAIL sendo `tree limpa` (arquivos desta rodada ainda não commitados).

## 4. Gate 0 — continua bloqueando os itens 4, 5 e 6

```
CLIENT_READY tentativa=2 pid=27568 ok=False place_id=None datamodel=0 regions=1596 readable=80093184
CLIENT_READY VERDICT MENU_OU_LOADING (pid=27568 dm=0)
```

## 5. O que NÃO foi entregue

1. **verify-all 12 PASS / 0 FAIL / 0 SKIP**: bloqueado (Gate 0). Segue 9/0/3 com motivo numerado.
2. **Bait 4/4 contra o CLIENTE**: não medido (sem DataModel). Na bancada: 4/4 medido.
3. **verify-bridge contra o cliente com fail=0**: o modo alvo externo existe e está provado na bancada;
   contra o cliente os checks roteirizados (`TARGET NOW pos=`, 2º jogador em t+8 s) **não têm como
   passar** — é a refutação da premissa "apontar para o cliente = troca de alvo".
4. **Read com W=Workspace / PlaceId==sonda**: não medido (workspace nil no menu).
5. **Bump 1.30**: não feito.

## 6. Refutações desta rodada

- *"2/4 pode ser bug de produto no walk do DataModel"* → **REFUTADO**: o fixture não criava os 2 nós
  (prova no código, l.139-140) e, criados, o roteador devolve 4/4 com `reason=datamodel_walk`.
- *"apontar o verify-bridge para o cliente é só trocar o alvo"* → **REFUTADO em parte**: o modo externo
  funciona (34/0 na bancada), mas os checks do §4 dependem do roteiro do alvo de bancada; contra o
  cliente eles reprovam por construção, não por ambiente.

## 7. Binários (sha256)

```
mo-rbx-host.exe   76efaee5f573b1a5ca4c275662ef5f51d183b267dda8edc909d74e5a86c98cd3
bridge_target.exe 614106262a26d3a39affce15c797ee1d272742442d20de742548c01882105116
```

## 8. Verificação canônica

`bash scripts/run_tests.sh --no-build` — ver seção de fechamento no commit desta rodada (foreground,
HV_CANONICAL=1; bridge passou de 33 para 34 checks com a regra 4/4).
