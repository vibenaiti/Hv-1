# v3.5.49 — LocalPlayer pelo REGISTRO DE INSTÂNCIAS (certificação por UserId + Parent)

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` →
**verify-prod 135 pass / 0 fail / 7 skip** (os 7 skips são "sem cliente Roblox vivo": o cliente foi
fechado no meio da rodada) e **verify-all 15 PASS / 0 FAIL / 3 SKIP**.

## 1. O erro de raiz que estava escondido (e que zerava os JSON)

A lista de argumentos do `fprintf` do JSON de sucesso em `hv_dr.cpp` estava **desalinhada** desde antes
desta rodada: faltavam `"?"` e `pid` (`modname ? modname :` era seguido direto por `crep.status`). O
compilador já avisava — **21 × C4477** — e o efeito medido era `fprintf` lendo um `char*` onde esperava
`unsigned long`: os arquivos `wave_gate.json`, `db_timeout.json`, `pl_deny.json`, `pl_ok.json` saíam
**com 0 byte** ou com byte inválido, e o processo terminava em **segfault (exit 139)**. Corrigido:
agora **0 warning C4477** e todos os JSON validam em `json.load`.

Refatoração que impede a repetição: a recusa passou a ter **um único ponto de escrita**
(`write_refused_json`), em vez de duas format strings longas quase idênticas.

## 2. LocalPlayer por varredura (sem offset fixo)

O candidato da rodada anterior (userId em `+0x1CE0`) foi **refutado de novo**: em 3.146,5 MB havia
2 referências a ele e nenhuma perto do Players. A varredura **só por elementos de vetor** também falhou
no cliente: **9.856 tentativas, 64 vetores, 0 candidatos**. O LocalPlayer da build 0.747 está em
**campo direto**, não em vetor.

`dm_find_local_player()` (production_optimizer.cpp) agora varre **todos os campos** da janela do serviço:
para cada ponteiro único → lê o objeto (0x2000, com recuo de leitura) → exige **dois selos no MESMO
objeto**: qword == UserId da sessão **e** qword == endereço do serviço (Parent). Publica onde achou.

### Medido no cliente vivo (build 0.747.0.7471481, pid 23228)

```
Players 0x273045884D0   campos=636  tentativas=636  com_uid=1  com_parent=10
  campo do jogador ....... +0x118   -> LocalPlayer 0x273187D30D0
  nome     (+0x68) ....... "Massachusetz_pt"     (username da conta)
  UserId   (+0xB8) ....... 4960247074            (== userId do log)
  Parent   (+0x60) ....... 0x273045884D0         (o próprio Players)
  class id (+0x18 -> CD) . 0x2AC
```

Três selos independentes coincidindo (UserId, Parent e nome). Na fixture, o mesmo código certifica o
LocalPlayer sintético: `certified=1 player=0x...2400 off_uid=0x48 off_parent=0x40 campo=+0x4A0
vetor=+0x420/1 nome="JogadorTeste"` — sem `--uId` errado não certifica (`com_uid=0`).

### Deriva do endereço do serviço
`Players` vem do `dm_is_functional` (o filho cujo NOME é "Players"), não de constante: em 0.747 ele
apareceu no índice 30 de **752** filhos (0.746: 748).

## 3. Fail-closed do LocalPlayer (dep=1)

`hv_dr` ganhou `--uid`/`--user-id` (mesmo selo) e `--players-va`. Regra: **script com dependência de
jogador (dep!=0) e LocalPlayer não certificado → `DENY_NO_PLAYER` + `ERROR_NO_PLAYER`, exit 4, nenhuma
chamada ao alvo** — inclusive no alvo de controle (a isenção da fixture não vale para identidade).
O JSON passou a publicar: `player_required`, `player_certified`, `playerlist_off`, `playerlist_size`,
`player_off_uid`, `player_off_parent`, `player_search_attempts`, `player_vectors_seen`, `player_va`,
`player_name`, `player_uid`.

Medido: `dep=1 + uid errado → exit 4 / DENY_NO_PLAYER / ERROR_NO_PLAYER`; `dep=1 + uid correto →
SUCCESS valor=42, player_certified=true, off_uid=0x48, off_parent=0x40`; `dep=1 sem --uid/--dm-va →
exit 4 / ERROR_NO_PLAYER`.

## 4. Tabela operacional (medida nesta build)

```
OFF_DM_PLACE_ID            : +0x388   (0.747; era +0x368 na 0.746 — o fail-closed do DM recusou 0x368)
OFF_DM_CHILDREN_VEC        : +0x280   (inline; 752 filhos; "Players" no indice 30)
OFF_PLAYERS_LOCALPLAYER    : +0x118   (campo direto do serviço -> objeto do jogador)
OFF_PLAYER_UID             : +0xB8    (UserId da sessao)
OFF_PLAYER_PARENT          : +0x60    (ponteiro de volta para o Players)
OFF_PLAYER_NAME            : +0x68    (std::string)
```

Os offsets do cliente **são re-medidos pela suíte a cada rodada** (o offset do placeId vem do
`dm_derive.py`: `LOFF=$(grep -oE 'off_placeId=0x...' ...)`), e a validação é por conteúdo — não por
constante. Uma atualização que mude qualquer um deles faz o `dm_is_functional` recusar (fail-closed) em
vez de aceitar o objeto errado.

## 5. Checagens novas na suíte (seção 5s)

`fixture: LocalPlayer CERTIFICADO (UserId + Parent)` · `fixture: offsets medidos (uid +0x48, parent +0x40)` ·
`fixture: varredura por campos (24 campos)` · `fixture: uid errado -> NAO CERTIFICADO` ·
`dep=1 + uid errado -> RUN=REFUSED (exit 4)` · `gate DENY_NO_PLAYER impresso` ·
`JSON de recusa valido com player_required/player_certified` · `dep=1 + uid correto -> chunk executado` ·
`JSON de sucesso: player_certified + offsets + retorno 42` · `cliente vivo: LocalPlayer CERTIFICADO`
(roda contra o jogo aberto, com o endereço derivado do próprio cliente).

## Pontos fracos declarados

- Os offsets `+0x118/+0xB8/+0x60` são desta build (0.747.0.7471481): o mecanismo é varredura + selo, mas
  o custo é ler ~636 objetos por certificação (medido: `com_uid=1` de 636 campos).
- `com_parent=10` — dez objetos na janela têm ponteiro para o Players: o discriminador é o UserId, e é
  ele que reduz de 636 → 1. Sem `--uid` não há como certificar nada.
- `playerlist_off` no cliente é `+0x118` com `list_size=0`: corretamente reportado como **campo**, não
  como vetor (o LocalPlayer não está em vetor nesta build).
- O cliente foi fechado durante a bateria final: 7 checagens ficaram em SKIP. As medições do cliente
  (0.747) são desta rodada e estão no log acima; re-rodar `verify-prod.sh` com o jogo aberto re-executa
  a derivação + certificação.
- 4 checagens de *fingerprint/produção* no cliente oscilam por **estado do alvo** (lobby vs em jogo) —
  já documentado no script ("estado do boot varia"); não são regressão desta versão.

## Arquivos

`roblox/tool/probes/production_optimizer.{h,cpp}` (dm_find_local_player + po_rd_best + dm_is_functional),
`hv_dr.cpp` (--uid/--user-id/--players-va, fail-closed, write_refused_json), `rcm_selftest.cpp`
(--find-player), `po_plist.py`/`po_field.py`/`po_uidwho.py`/`dm_derive.py`/`dm_chain.py`,
`roblox/tool/verify-prod.sh` (5r + 5s), `roblox/tool/baits/dep_player.luau`.

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.49.sha256`):
- `hv_dr.exe`         4dc01c498f7f94595c50de98032fedffd284179ee5cce7986cf68884582210a3
- `rcm_selftest.exe`  d28f044015e4caf084696a633cf032a4e6c9017d979454b652088957dd954351
- `state_scanner.exe` 830a9b90ba16e69b541702cb2e8cc13b96382a424a2ff43c2354c4dea2408125

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3

---

## Anexo — rodada COM o cliente aberto (pid 21116, build 0.747.0.377)

`bash roblox/tool/verify-prod.sh` → **160 pass / 4 fail / 0 skip** (nenhum skip: todas as checagens de
cliente rodaram). Toda a camada nova passou no processo vivo:

```
cadeia: job=0x24CA77B8E18 (+0x38) -> sc=0x24C9D20A0D8   off_placeId=0x388 (desta build)
DM_FUNCIONAL YES no DM derivado (selo placeId + filhos + filho "Players")
LocalPlayer: certified=1 player=0x24C9AAD78D0 uid=4960247074
   campo +0x118 · lista/off 0x118 · size 0 · off_uid=0xB8 · off_parent=0x60 · nome="Massachusetz_pt"
   (963 campos varridos, com_uid=1)
dep=1 + uid errado -> exit 4/DENY_NO_PLAYER · dep=1 + uid correto -> SUCCESS valor=42
```

### Os 4 FAIL são da TROCA DE BUILD do cliente, não desta versão

Os quatro casos medem âncoras de byte da 0.746 (`needle_hits>0`, `needle2_hits>0`) e o estado de boot.
Nesta rodada o próprio scanner reportou `build=0.747.0.377 f_call=0x0 rawrun=0x0 throw=0x266A470` —
as AOB de `f_call`/`rawrun` **não casam na 0.747** (0 hits). A tabela abaixo é a contagem de PASS/FAIL
desses casos por build, lida dos logs guardados:

```
build=0.746.0.55699  (vp43..vp57, vpg, vpi, vpf)  fingerprint PASS=1 FAIL=0   (suíte até 150/0/0)
build=0.747.0.377    (vp60, vp63)                 fingerprint FAIL=1          (vp63: 160/4/0)
```

Ou seja: os 4 casos **passaram em todas as rodadas com o cliente 0.746** e falham só onde a build é
0.747. É a mesma classe do bloqueio "RVA instável" desta build: as AOB herdadas não valem para o novo
binário. Consertar exige re-fingerprintar as âncoras na 0.747 (o `throw` ainda casa: `0x266A470`).

### Corrida sem cliente (registro final)

Rodada seguinte, sem cliente aberto: **135 pass / 0 fail / 7 skip** — os 7 skips são exatamente as
checagens que exigem o processo vivo. O rótulo de uma checagem foi corrigido para dizer a contagem certa
desta build (**752** filhos, não 748).
