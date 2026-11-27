# v3.5.45 — Identity Debounce: ALLOW_BY_VM_STATUS só executa com prova de identidade

Data: 2026-11-16. Verificação: `roblox/tool/verify-prod.sh` → **113 pass, 0 fail, 0 skip**
(cliente 0.746.0.55699 vivo; casos do debounce no alvo de CONTROLE).

## O que mudou

- **`hv_dr.cpp` — debounce de identidade**: quando o gate libera por `ALLOW_BY_VM_STATUS` (contexto
  presumido), o loader **não executa**. Ele re-caminha `po_census_validation` até aparecer a prova
  (parent back-pointer único + userId) ou estourar o budget (default 3000 ms, intervalo 100 ms).
  A espera entre iterações é `WaitForSingleObject` no **handle do alvo** (acorda no exit do processo),
  não `Sleep` cego; o relógio real da espera é o próprio censo.
- **Promoção de confiança**: ao validar, `gate.status` vira `ALLOW_GO` e `crep.promoted=1`; o motivo
  publicado diz em quantos ms e tentativas a promoção aconteceu.
- **`PoCensusReport`**: `attempts`, `validation_ms`, `validation_us` (QPC — `GetTickCount64` tem passo
  de 15,6 ms e um censo custa <1 ms, então em ms daria 0), `promoted`, `debounce_ms`, mais os campos
  de contexto mínimo (`workspace`, `replicated`, `ws_class`, `rs_class`, `min_context`).
- **Fallback `--no-player-dep`**: se o LocalPlayer não aparecer, o debounce aceita
  `ALLOW_MIN_CONTEXT` **apenas** quando DataModel + Workspace + ReplicatedStorage estão resolvidos.
  Sem a flag, o mesmo cenário é recusado.
- **`rcm_vmlua.cpp`**: fixture ganhou Workspace/ReplicatedStorage como filhos do DM e `HV_LATE_LP_MS`
  (thread que popula pai/userId do LocalPlayer depois de N ms) — é o que torna o debounce testável.
- **`verify-prod.sh`**: seção 5o com 7 checagens dos quatro desfechos.

## Sequência de estados do gate (medida)

```
GO imediato      : (censo) ALLOW_GO                                   attempts=1  debounce=0
presunção         : ALLOW_BY_VM_STATUS -> DEBOUNCING n=2..18
promoção          : ... -> ALLOW_GO  (promoted=1, motivo com ms e tentativas)
timeout           : ... -> DENY_TIMEOUT -> RUN=REFUSED ERROR_CENSUS_TIMEOUT (exit 4)
alvo morre        : ... -> DENY_TARGET_DIED -> exit 4 (ERROR_TARGET_DIED)
fallback opt-in   : ... -> ALLOW_MIN_CONTEXT (identidade AUSENTE, min_context=1)
```

## Medido (alvo de controle, 4 desfechos)

```
(a) GO imediato   gate=ALLOW_GO       attempts=1   debounce_ms=0     promoted=False
(b) promoção      gate=ALLOW_GO       attempts=18  debounce_ms=1875  promoted=True
                  census_us=13388 (13 ms de censo somado; 18 caminhadas)
(c) timeout       exit=4 ERROR_CENSUS_TIMEOUT  gate=DENY_TIMEOUT  attempts=12  debounce_ms=1204
(d) fallback      gate=ALLOW_MIN_CONTEXT  attempts=2  debounce_ms=94  parent_off=0x0 (identidade ausente)
(e) sem a flag    exit=4 (mesmo cenário de (d) recusado)
```

## Dois defeitos encontrados pela própria medição (corrigidos)

- **A isenção do alvo de controle furava o veredito do debounce.** `if (!gate.allow && !fixture)`
  deixava o chunk rodar mesmo com `gate_status=DENY_TIMEOUT` (medido: JSON com `status=SUCCESS` e
  `gate_status=DENY_TIMEOUT`, chunk executado). Agora a isenção vale só quando **não houve debounce**
  (`fixture && !debounced`); timeout e alvo morto recusam sempre.
- **A fixture truncava nome de classe em 15 chars**: "ReplicatedStorage" virava "ReplicatedStora" e
  `min_context` nunca fechava (`replicated=0x0`). `fake_msvc_str_at` passou a implementar o caso
  heap do `std::string` (len ≥ 16 ⇒ primeiro qword é ponteiro), igual ao cliente.

## Análise da race condition (LocalPlayer criado entre duas iterações)

O loop não "espera e usa": cada iteração **re-executa o censo inteiro** e só autoriza com os dois
testes de identidade no mesmo instante da leitura (parent único + userId na janela de 0x100 B do
objeto). Se o LocalPlayer nascer entre duas iterações, a próxima caminhada o encontra já ligado ao
`Players` — e se o objeto estiver meio-construído (pai ainda nulo), o censo devolve
`LOCALPLAYER_UNVERIFIED` e o loop continua. O que **não** está coberto: o intervalo entre a última
leitura e a chamada de `f_call` (a janela de ~1 ms em que a GC do Luau pode estar re-registrando o
objeto). Fechar isso exigiria validar dentro do próprio engine (hook no `luau_load`), o que este
build não faz — declarado como ponto fraco.

## Pontos fracos declarados

- O debounce **nunca rodou no cliente**: em produção `vm_status` nunca chega a `VM_COM_ANCORA`
  (diagnóstico `NO_VM`, 0 strong em 29.314 candidatos), então o ramo só é exercitado com
  `--vm-status` explícito na bancada. A prova é do mecanismo, não do join real.
- `census_ms` em ms é grosseiro por natureza (13 ms para 18 caminhadas); por isso `census_us`.
- `--no-player-dep` é um degrau de confiança **abaixo** do GO: scripts que tocam o jogador vão falhar
  com `nil` e o loader não tem como detectar isso antes (não há introspecção do bytecode).

## Arquivos e hashes

`roblox/tool/probes/{hv_dr.cpp,production_optimizer.{h,cpp},rcm_vmlua.cpp}`, `roblox/tool/verify-prod.sh`.

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.45.sha256`):
- `hv_dr.exe`         6ed6d63699b9afc3be942da4fa3e33be9891327c23832645f8dd6cc0847aaeab
- `rcm_selftest.exe`  cd822e8092abdd2ddc122a156856ecd5e42ba2c3a3df0f7ee1f11860cf7f73e8
- `state_scanner.exe` cebfe80aeb5cd1f6a5126e513dbc40ec7915d5557d9e9d5d37656c79d28db770

Artefatos do produto (inalterados; exigidos pelo `verify-all.sh`):
- `mo-rbx-host.exe`  6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f
- `mo-rbx-ui.exe`    07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3