# v3.5.48 — DM_FUNCIONAL (aceitação por conteúdo) e timeout pela memória

Data: 2026-11-16. Verificação: `bash scripts/run_tests.sh` →
**verify-prod 150 pass / 0 fail / 0 skip** (inclui a derivação no cliente vivo) e
**verify-all 15 PASS / 0 FAIL / 3 SKIP**.

## 1. `dm_is_functional` (production_optimizer.cpp) — sem teste de classe

Aceita o objeto como DM operacional por **três critérios de conteúdo**, todos medidos:

| # | Critério | Medido no cliente (build 0.746.0.55699) |
|---|---|---|
| a | qword em `dm+off_place` == place_id da sessão | `+0x368` == `137629355240872` |
| b | vetor de filhos em `dm+off_children` | `+0x280`, **748** entradas |
| c | filho com o NOME (std::string em `+0x68`) do serviço | `Players` no **índice 30** |

Dois modelos de vetor são aceitos (o relatório diz qual): **modelo 1 = inline** (`{start,end,cap}` no
próprio objeto — é o do cliente) e **modelo 2 = ponteiro para a struct** (fixture/outras builds). O
teste de classe foi removido de propósito: nesta build o class id do bloco `DataModel` (`0xCBE`) **não
aparece** no objeto (0 hit em 0x8000), e os ponteiros para nome de classe pertencem à tabela de
reflexão — exigir classe foi exatamente o que travou a rodada anterior.

## 2. Timeout pela MEMÓRIA (`hv_dr --dm-va`)

`--dm-va` + `--dm-place-off` + `--dm-children-off` fazem o `hv_dr` ler o place_id **da memória do DM**
(validado por `dm_is_functional` antes) e derivar o timeout: `>0` → **2000 ms**, `0`/DM ausente →
**5000 ms**. O log fica só como hint de conferência e a divergência é publicada.

Medido na fixture (placeId 987654321 em `DM+0x1A0`, filhos em `+0x70`) e no cliente:

```
RUN dm_func=1 place=987654321 esperado=987654321 filhos=3 servico_idx=0
RUN place_id=987654321 fonte=memoria(dm_funcional) timeout=2000 ms div=0
JSON: place_id_source=memory  place_id=987654321  applied_timeout_ms=2000
```

Negativos medidos: place esperado errado → `selo=0` → NO; serviço inexistente → "não achei o filho" → NO.

## 3. A cadeia no cliente, dentro da suíte (auto-derivada)

A suíte agora **deriva** o endereço do DM no processo vivo (string `WaitingHybridScriptsJob` →
back-pointer → campo `+0x38` → objeto com o placeId) e valida por conteúdo:

```
cliente pid=23736 place=137629355240872 user=4960247074
cadeia: job=0x17432CA7C18 (0x38) -> sc=0x17433CDDCD8 off_placeId=0x368
DMFUNC dm=0x17433CDDCD8 place=137629355240872 off_place=0x368 off_children=0x280
       filhos=748 servico=Players idx=30 functional=1
```

**Reprodutibilidade medida:** a derivação foi feita duas vezes na mesma sessão, com **endereços
diferentes** (`0x174319F50D8` e `0x17433CDDCD8`) e **mesmos parâmetros**: `+0x368` para o placeId,
`+0x280` para o vetor, **748** filhos, `Players` no **índice 30**. O primeiro endereço morreu quando o
cliente re-entrou no mesmo place (`game_join_loadtime` repetido no log) — ou seja, **offset é estável,
endereço não**, que é exatamente o que a checagem precisa respeitar.

## 4. O "Container" do LocalPlayer: REFUTADO

Back-pointer em 0x1742FCE23D0 (candidato por conteúdo, userId em `+0x1CE0`):
**2 referências em 3.146,5 MB varridos**, e **nenhuma** delas próxima do ponteiro de `Players`. O
"container que contém ambos" **não existe** para esse objeto — logo o candidato não é o LocalPlayer
do serviço, e `OFF_LOCAL_PLAYER_IN_CONTAINER` **não foi entregue**.

## Tabela operacional (medida)

```
DM_FUNCTIONAL_BASE              : 0x17433CDDCD8   (por sessão; muda a cada join — NÃO fixar)
OFF_DM_PLACE_ID                 : +0x368          (estável nas duas derivações)
OFF_DM_CHILDREN_VEC             : +0x280          (modelo inline; 748 filhos)
PLAYERS_INDEX_IN_DM_CHILDREN    : 30              (Players = 0x1745EEDA8D0 na 1a medição)
OFF_PLAYERS_CONTAINER           : NÃO ENCONTRADO
OFF_LOCAL_PLAYER_IN_CONTAINER   : NÃO ENTREGUE
```

## Pontos fracos declarados

- `+0x368`/`+0x280` são medidos **nesta build e nesta sessão**: o método re-deriva e re-valida, mas
  uma atualização do cliente pode mudar ambos e o `dm_is_functional` vai **recusar** (fail-closed) em
  vez de aceitar o objeto errado.
- `Players` no índice 30 é observação de duas medições — não é contrato; o critério é o NOME.
- O LocalPlayer continua sem certificação: a subida por conteúdo refutou o único candidato com userId.
- A derivação custa ~2 passadas de ~3,1 GB (≈30-60 s) — é aceitável para calibração, não para o loop
  de execução; por isso o endereço entra por `--dm-va` depois de derivado.

## Arquivos

`roblox/tool/probes/{production_optimizer.{h,cpp},hv_dr.cpp,rcm_selftest.cpp,dm_derive.py,dm_chain.py,
dm_hunt.py}`, `roblox/tool/verify-prod.sh`, `roblox/docs/DM-CHAIN-2026-11-16.md`.

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.48.sha256`):
- `hv_dr.exe`         b5ac1195d79b4f5d949dd3107fb2615c1b7229b324b7185800d073fcf0e6302a
- `rcm_selftest.exe`  742834672d21793dd8d4800e178cdd6044eb05cb9d42b14cf5b64f0a72bb7332
- `state_scanner.exe` 935d0d216e2d6d14284fea8756c545b5f9779a732b1f77956e7108a4105f2c7c

Artefatos do produto (medidos nesta rodada, não copiados):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3