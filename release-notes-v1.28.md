# HV-1 v1.28 — LAUDO DA RODADA: "Gate 0 reprovou (cliente em menu). Rodada não mede."

**Este arquivo NÃO fecha release.** `version.json` continua `1.27` de propósito: o critério de aceite
desta ordem de serviço (verify-all **12 PASS / 0 FAIL / 0 SKIP** com o cliente em jogo, verify-bridge
contra o cliente com `latency_samples >= 1` e o read provado com `place_id != 0`) **não foi atingido**
por bloqueio de ambiente. Bumpar versão/notas aqui seria declarar um release que não existe.

## 1. Gate 0 — resultado medido (bloqueio)

```
client_pid=27568  (RobloxPlayerBeta.exe rodando)
aob_live.py 27568 dm -> {"ok": false, "module_base": 140702167859200, "fake_dm": 12779167396625989,
                         "datamodel": 0, "regions": 1598, "readable_bytes": 79912960}
CLIENT_READY tentativa=1 pid=27568 ok=False place_id=None datamodel=0 regions=1615 readable=79900672
CLIENT_READY tentativa=2 pid=27568 ok=False place_id=None datamodel=0 regions=1613 readable=79880192
CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1613 readable=79880192
CLIENT_READY tentativa=4 pid=27568 ok=False place_id=None datamodel=0 regions=1613 readable=79880192
CLIENT_READY VERDICT MENU_OU_LOADING (pid=27568 dm=0) -> a rodada nao mede
```

O instrumento **lê** o cliente (`regions≈1613`, `readable≈79,9 MB`) — o que falta é o **ponteiro do
DataModel** (`datamodel=0`), isto é, o cliente está em menu/loading. A ordem de serviço manda parar
aqui: "sem place_id legível os 3 checks voltam a SKIP e a rodada não mede nada".

Consequência direta (itens 2 a 5 da ordem **não executados**): read puro, canal UM, verify-bridge contra
o cliente e a promoção SKIP→PASS dos 3 checks. Nada disso foi marcado como verde por conveniência.

## 2. O que FOI entregue nesta rodada (não depende do cliente em jogo)

1. **`roblox/tool/probes/client_ready.sh`** (novo, Gate 0 reutilizável): poll de condição (para no
   primeiro `ok:true`, não é sleep cego), imprime a linha medida por tentativa e sai **!= 0** com
   `VERDICT MENU_OU_LOADING (pid=... dm=0)` quando o cliente não está em jogo — é o instrumento que
   reprovou esta rodada.
2. **`roblox/tool/verify-all.sh`: o motivo do SKIP passou a citar o número medido.** Antes:
   `SKIP canal UM (sem cliente vivo)` — frase genérica. Depois:

```
SKIP canal UM (motivo medido: pid=27568 ok=False place=None dm=0 regions=1594 readable=79908864 (dm=0: menu/loading))
```

   Contagem de checks: **inalterada** (mesmos 12; 3 deles SKIP quando o cliente não está legível).
   A condição do gate não foi enfraquecida: `client_probe()` mantém o mesmo critério (`ok:true` do
   `aob_live.py`) e só troca SKIP por PASS nesse caso; o que mudou é o texto/telemetria do motivo.
   Justificativa do SKIP→PASS por check (quando o cliente estiver em jogo):
   - `canal UM`: passa a rodar `$HOST --run C:/hv/corpus/2.lua --attach` e exige `canal=UM pid=`;
   - `workspace/Color3 no CLI`: exige `W=Workspace C=1` lidos do cliente vivo;
   - `CLI game.PlaceId == sonda independente`: auto-consistência entre o CLI e `aob_live.py` no MESMO
     pid (nada de constante no script) — vale `place_id` qualquer, inclusive 0, porque o critério é
     igualdade entre dois instrumentos.

## 3. Estado congelado (não reinterpretado)

- `cands 4 -> 0` com `--peb-register` (Toolhelp quebra, PEB intacto com 33 módulos) → a flag fica fora
  do caminho padrão.
- Modo A: host morre ~26 s. Modo B pós-alinhamento: **3 desfechos distintos medidos**
  (`observado=2/alive=0`, `observado=2/alive=1/exit=0`, `observado=0/alive=0`) → desfecho do `DllMain`
  é **telemetria**, não critério. Taxa medida: `vive=1 em 5` antes do fix de exports; `2/3` depois.
- Controle sem injeção morto por `taskkill` sai **1**; morte por crash sai **139**.

## 4. Verificação canônica desta rodada (commit `10dd78e`)

```
scripts/run_tests.sh --no-build   -> EXIT=0 | WALL_S=474 | suites=14 pass=654 fail=0 skip=0
verify-all (dentro)               -> 9 PASS / 0 FAIL / 3 SKIP   (3 SKIP com motivo numerado)
compat (dentro)                   -> V123BENCH RESULT checks=39 pass=39 fail=0
tree limpo (0) · HEAD == origin/main
```

## 5. O que NÃO foi entregue (declarado)

1. **verify-all 12/0/0** — bloqueado: exige cliente em jogo; hoje 9/0/3 (dm=0).
2. **verify-bridge contra o cliente** (service router, event bus, CFrame bridge, `latency_samples>=1`)
   — não executado; a suíte segue medida só contra a bancada (`bridge 33/0`).
3. **Read puro / canal UM contra o cliente** — não executados.
4. **Release/bump para 1.28** — não feito de propósito (ver cabeçalho).
5. **Nenhuma escrita no cliente nesta rodada**: só leitura (`aob_live.py`, `tasklist`). Cliente no
   mesmo pid ao fim (27568).

## 6. O que destrava (uma ação do dono)

Entrar em um place/jogo com o cliente já vivo (o `place_id` deixar de ser `None`/`datamodel=0`). A
partir daí a rodada é: `bash roblox/tool/probes/client_ready.sh` (espera sem sleep cego) → itens 2-5 em
sequência, e o aceite passa a ser verificável check a check com o pid em cada linha.

## 7. Nao-vacuidade do instrumento novo (provada rodando)

```
HV_CLIENT_IMAGE=NaoExiste.exe bash probes/client_ready.sh 1 0   -> "CLIENT_READY pid=NENHUM (NaoExiste.exe nao esta' rodando)"  rc=2
bash probes/client_ready.sh 1 0                                 -> VERDICT MENU_OU_LOADING (pid=27568 dm=0)                     rc=1
```

Ou seja: o probe distingue os tres estados (fechado=2, menu/loading=1, jogando=0) e nao "passa" sozinho.
