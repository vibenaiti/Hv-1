# HV-1 v1.31 — D1 reprovado (cliente fora do place); D2 e D3 entregues com medição

**Sem bump** (`version.json` = 1.27): D6 (verify-all 12/0/0) exige Gate 0 == 0.

## D1 — Gate 0 [BLOQUEANTE] reprovado

```
bash roblox/tool/probes/client_ready.sh 3 10   ->  rc=1
CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1601 readable=80457728
CLIENT_READY VERDICT MENU_OU_LOADING (pid=27568 dm=0)
```

D4, D5 e D6 **não mediram** (cliente fora do place). Destrava: entrar no place `97927337336367`.

## D2 — Integridade: o gate agora VÊ os dois pares que ele não via

Medição inicial (5 nomes da nota pinada x disco):

| binário | veredito | nota | disco |
|---|---|---|---|
| mo-rbx-host.exe | IGUAL | 76efaee5f573 | 76efaee5f573 |
| mo-rbx-ui.exe | IGUAL | 21e270db580e | 21e270db580e |
| injector_apc.exe | IGUAL | c3da27945d3e | c3da27945d3e |
| **hv1_native.dll** | **DIVERGE** | ca3193e2dce1 | b3c5e0fbda37 |
| **bridge_target.exe** | **NOTA_SEM_HASH** | — | 614106262a26 |

`find` em `C:/hv` e no repo: **existe uma única** `hv1_native.dll` em disco (b3c5e0fb) — o `ca3193e2`
da nota não corresponde a arquivo algum (build intermediário sobrescrito). Resolução: a nota passou a
afirmar o binário real (`b3c5e0fb…`, marcado "release: única cópia em disco") e o `bridge_target.exe`
ganhou linha própria. O gate ganhou os dois `ck` que faltavam (`nota hv1_native.dll`,
`nota bridge_target.exe`).

Não-vacuidade do par (nota adulterada numa cópia, sem tocar no repo):
`b3c5e0fbda37a282` vs disco `…281` → **REPROVA_COMO_DEVE**.

Custo declarado: `verify-all` passa de **12** para **14** checks (10 PASS + 1 FAIL(tree) + 3 SKIP em
menu). Ou seja, o aceite D6 vira **14 PASS / 0 FAIL / 0 SKIP** enquanto essa regra existir; se você
preferir 12, é remover os 2 `ck` (linhas comentadas `v1.31 D2`).

## D3 — Dois perfis no verify-bridge

```
bench (default)  : 34 checks, comportamento historico intacto
client (novo)    : 6 checks  -> alvo vivo, canal UM, 4/4 servicos sem heap=host,
                               CFrame+readback em Part do bait, latency_samples>=1, delta_ms>0
```
Regra cumprida: no perfil client **não existe** check que dependa de `TARGET NOW`/`PLAYER_ADDED` do
roteiro da bancada — logo não há como virar SKIP silencioso nem verde por omissão.

Medido (bancada como alvo externo, `--profile client`): **TOTAL: 6 pass, 0 fail, 0 skip**.
Não-vacuidade (pid falso 999999): `FAIL alvo externo vivo got=[0] want=[1]` + canal/4-4/CFrame FAILs.

Números reais do perfil client (bancada, alvo pid 27852):

```
attach-UM pid=27852
SERVICE pid=23104 name=Players            ok=true host_heap=false v=Players (0x2A5987A9FE0)
SERVICE pid=23104 name=Workspace          ok=true host_heap=false v=Workspace (0x2A5987A9CD0)
SERVICE pid=23104 name=ReplicatedStorage  ok=true host_heap=false v=ReplicatedStorage (0x2A5987AA2F0)
SERVICE pid=23104 name=RunService         ok=true host_heap=false v=RunService (0x2A5987AA600)
CFRAME pid=23104 created=true write=true readback=true value=...0.000000, 100.000000, 0.000000
LATENCY pid=23104 origin=client_event playeradded=1 childadded=0 waited_ms=50 samples_before=0 samples_after=1 delta_ms=0.108
V131 CLIENTPROF pid=23104 services=4/4 cframe=true readback=true events=1 latency_samples=1 delta_ms=0.108
```

## Correções de produto/gate nesta rodada

1. `hv1.pid` exposto na tabela `hv1` (host): os baits imprimiam `game.PlaceId` (0 no host) no campo pid.
2. Bait do perfil client: `create_instance` cria **no heap do host** (`INSTANCE_CREATED … heap=host`),
   então criar Part não gera evento do alvo (`childadded=0`). A latência passou a vir do evento que o
   **alvo** emite (`PLAYER_ADDED` do 2º jogador em t+late), que é o que o dono exigiu.
3. Build-skip: `--profile` não dispara mais rebuild (antes, com a bancada em uso, LNK1104 virava 2 FAILs).

## Pontos fracos auto-declarados (com número)

1. **O `pid` nas linhas é o do HOST (23104), não o do alvo (27852)** — o host é quem executa o bait. O
   pid do alvo aparece em `attach-UM`. Se o critério exigir o pid do alvo em cada linha, falta propagar.
2. **`childadded=0` no perfil client**: nenhum evento `ChildAdded` do alvo foi observado (a Part nasce no
   heap do host). A latência veio de `PlayerAdded` (1 evento) — cobertura de 1 dos 2 sinais previstos.
3. **CFrame do perfil client é exercitado no heap do host**, não na memória do alvo (o `create_instance`
   não escreve no alvo). O check prova serialização+readback dos 12 floats, não escrita remota.
4. **D4/D5/D6 não mediram** (Gate 0 = 1).

## O que NÃO foi entregue

- verify-all 12/0/0 com cliente em jogo (D6) — bloqueado no Gate 0; e o total agora é 14 por D2.
- Read no cliente com `W=Workspace`, `PlaceId == sonda` (D4) — bloqueado.
- Bridge no cliente com `4/4`, `latency_samples>=1` de evento do cliente (D5) — bloqueado.
- Bump/release 1.31 e consolidação das notas v1.28–v1.31.

## Refutações desta rodada

- *"hv1_native.dll ca3193e2 é o binário de release"* → **REFUTADO**: não existe arquivo com esse hash;
  a única cópia em disco é `b3c5e0fb…`.
- *"criar uma Part pelo bait produz evento do alvo para medir latência"* → **REFUTADO por medição**:
  `INSTANCE_CREATED … heap=host` e `childadded=0`; a latência só aparece quando o **alvo** emite.

## Binários (sha256)

```
mo-rbx-host.exe   3852c8159c73b790ae6491c23ad55a30b100048cb97d2215d2143fcc9a08fbf7
bridge_target.exe 614106262a26d3a39affce15c797ee1d272742442d20de742548c01882105116
hv1_native.dll    b3c5e0fbda37a2814a7a3ef73bde49f6b19b77f51f7de5529f47263de0769218
injector_apc.exe  c3da27945d3eca319fc1b4f22ea09d4450f9a13de00b5d7c07b6e1d8ea66d7f6
```
