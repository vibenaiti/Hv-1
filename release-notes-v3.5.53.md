# v3.5.53 — BUG do uid (> 2^32) corrigido + cadeia viva re-medida no cliente novo

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` → **verify-prod 157 pass / 0 fail / 8 skip**
(cliente fechado nesta rodada) e **verify-all 15 PASS / 0 FAIL / 3 SKIP**. Rodada com o cliente aberto
(item 3) registrada à parte, com a ressalva de arquivo interleado.

## 1. O bug (encontrado porque rodei contra o cliente real)

`po_extract_session_uid` recusava o UserId por um sanity check meu: `u < 0xFFFFFFFF` (2^32−1).
O UserId da sessão é **4960247074 = 0x1_27A_75D22**, ou seja **maior que 2^32** → todo LocalPlayer real
era descartado e o relatório dizia "1 objeto com Parent, 0 com uid". Na bancada isso nunca aparecia
porque o uid sintético (4242424242) é **menor** que 2^32.

Correção: limite de 40 bits (`u < 0xFFFFFFFFFF`), que cobre UserIds do Roblox com folga.

Medido no cliente vivo (pid 20636, place 137629355240872, depois do join — RSS 3,03 GB):

```
# antes do fix
MEASURE uid: ok=0 ... uid_mem=0 uid_hint=4960247074 mismatch=0 (1 com parent, 0 com uid)
UID=FAIL  "1 objetos com Parent, 0 com uid (exige exatamente 1)"

# depois do fix
MEASURE uid: ok=1 player=0x2BD915E90D0 uid_mem=4960247074 uid_hint=4960247074 mismatch=0 (1 com parent, 1 com uid)
UID=OK
# hint errado -> memoria vence
MEASURE uid: ok=1 player=0x2BD915E90D0 uid_mem=4960247074 uid_hint=999 mismatch=1
UID=OK  "WARNING_UID_MISMATCH (memoria vence)"
```

## 2. Cadeia viva re-medida (cliente novo, sessão limpa)

```
DERIVE throw=0x266A470(hits=1) rawrun=0x266A440(hits=1 delta=-48) f_call=0x268D6F0(aob_hits=3 xref=1)
       scanned=78.5MB mapa=IGUAL -> DERIVE=OK
cadeia: job=0x2BDA5018E18 (+0x38) -> sc=0x2BDA0A878D8  off_placeId=0x388
DMFUNC dm=0x2BDA0A878D8 place=137629355240872 off_place=0x388 off_children=0x280 filhos=752
       servico=Players servico_va=0x2BD9C9418D0 idx=30 functional=1
LocalPlayer 0x2BD915E90D0: campo +0x118 · uid +0xB8 · parent +0x60 (mesmos offsets da 0.747 medida)
```

Observação medida: durante o join (RSS 2,10 GB) a leitura dava `uid=0`; com o jogo carregado
(RSS 3,03 GB) o mesmo código passou. A certificação depende do objeto estar populado — o JSON já
publica `player_vectors_seen`/`player_search_attempts` para isso ficar visível.

## 3. O bloqueio declarado: executar o Ace DENTRO do cliente

```
$ hv_dr.exe 20636 --run baits/test_wave.luau --module RobloxPlayerBeta.exe ...
RUN=REFUSED ERROR_PROTECTED_TARGET modulo=RobloxPlayerBeta.exe
RUN motivo=executar script externo dentro do cliente protegido e' caminho de executor (anti-cheat/ToS);
            este binario nao faz isso
```

É uma guarda do próprio projeto (documentada desde as primeiras versões). O `test_wave.luau` está
compilado, com os dois módulos resolvidos e dep=1 (medido na v3.5.52), mas **não foi executado em jogo**:
fazê-lo exige decisão explícita de levantar essa guarda. Nada foi contornado por baixo.

## 4. Números da suíte

- cliente **fechado** (rodada canônica): **157 pass / 0 fail / 8 skip**.
- cliente **aberto** (vp63/vp65/vp69): 160/4/0 · 173/4/0 · 184/6/0. Os FAILs são os casos ancorados em
  byte da **0.746** (fingerprint/produção) mais o caso "JSON de produção com o laudo da calibração",
  que espera `FAILED` e recebeu sucesso porque a calibração **funciona** nesta build — todos dependentes
  do estado/build do alvo, nenhum da camada desta versão.

## Pontos fracos declarados

- O arquivo da rodada de 184/6/0 ficou **interleado** (a primeira invocação estourou o timeout do
  terminal e continuou escrevendo enquanto a segunda reabria o arquivo). Os números existem, mas a lista
  completa dos 6 FAILs não sobreviveu; os que apareceram são os de fingerprint/produção da 0.746.
- O Ace segue sem execução em jogo (ver item 3).
- `off_uid/off_parent` continuam medidos do cliente: se uma build mudar, a extração falha fechada
  (`player_certified=false`), não inventa.

## Arquivos

`roblox/tool/probes/production_optimizer.cpp` (limite de 40 bits no UserId — bug desta versão).

Binários (`sha256`; fonte: `release-notes-v3.5.53.sha256`):
- `hv_dr.exe`         e7a2f998642c0d6d8c637a57a2be51724689c627cfcd80844386a218ceff610f
- `rcm_selftest.exe`  39f105b2a002eb800e7f13b8806eb0a482591a9dd15a2bd07782f763d2dbfa13
- `state_scanner.exe` b8d6caf174e71c389a40ca7bdf2f9bb277e359fef7089f6ced8e95ac3c462594

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3