# HV-1 v1.54 — O PROJETO DO DONO roda na VM DO CLIENTE (21 nós / 1 ScreenGui atribuíveis, controle 0)

Ordem v1.54: usar o canal provado na v1.53 (replicação) para entregar **o projeto do dono**, não um bait, e
medir o que ele cria — com controle de tempo, porque o inventário global do `PlayerGui` mede a UI do próprio
lugar.

## Instrumento (o que decidiu a medição)

`roblox/tool/gen_owner_v154.py` monta dois `LocalScript`s com o MESMO harness:

```
espera o lugar assentar  ->  snapshot de PlayerGui:GetDescendants()  ->  roda o corpo
   (2 leituras iguais, passo 0,5 s, teto 20 s)                        (bundle | task.wait(0.1))
->  settle 0,5 s  ->  DELTA por classe + ScreenGuis novas + prova de origem por relay
```

- `owner_client.lua` = bundle darklua do projeto (`Wave/Projects/123/src/_t.lua`, **54.102 B**, 51 `Instance.new`,
  **0** ocorrência de API de executor: `getgenv/getreg/loadstring/hookfunction/Drawing/...` = 0).
- `owner_control.lua` = o mesmo harness sem o bundle (CONTROLE).

## Medido (place 70436455086277, cliente `Massachusetz_pt` uid 4960247074)

| execução | antes | delta | depois | novo ScreenGui | retorno | tempo do corpo |
|---|---|---|---|---|---|---|
| **projeto do dono** | 558 | **21** | **579** | `Glorybound_Refined_UI` enabled=true | `table` (a library) | **5.034 ms** |
| **controle (sem bundle)** | 558 | **0** | 558 | — | `nil` | 117 ms |

Classes do delta do projeto: `ScreenGui=1, Frame=7, ScrollingFrame=2, TextButton=2, TextLabel=1, UICorner=3,
UIListLayout=2, UIPadding=1, UIStroke=2`.

Execuções: **owner 2×** (antes 555 → depois 579; antes 558 → depois 579) — o **estado final do `PlayerGui` é
idêntico (579)** nas duas; o delta bruto muda (24 vs 21) porque o snapshot cai em pontos diferentes do settle do
lugar. Por isso o número que vale é o par **delta com controle** (21 vs 0), não o delta absoluto.

Origem (todas as 4 execuções desta rodada): `is_client=true`, `user_id=4960247074`, `origem_ok=true`, `exit 0`,
`sha_src == sha_readback` (o `Source` lido de volta bate com o autorado).

## O defeito de instrumento que apareceu (e o controle que o pegou)

A primeira medição (inventário global, sem delta) reportou 4 ScreenGuis / 579 nós e eu quase atribuí tudo ao
projeto. O `grep` no bundle desmentiu: `HUD_Unificada=0`, `Bag_Inventario=0`, `Freecam=0`, `Glorybound_Refined_UI=3`.
Esses três são do **próprio lugar** (ActionMMO). Medido também que a UI do lugar **nasce nos primeiros ~650 ms** do
spawn (controle cru: antes=2 → depois=558). Sem `settle` + controle, o delta mede o jogo em uma rodada e o jogo +
bundle na outra, e a comparação não vale. Os dois controles ficaram no código: `owner_control.lua` e o `settle`.

## Melhorias no produto (MCP/tooling)

- `place_run.py`: campo **`payload`** no JSON de saída (o relatório do cliente chegava ao listener mas não saía no
  resultado) e **`--console-grep REGEX`** → `console_hits` (linhas do console que casam, teto 900 chars). O console
  do Studio é cumulativo; sem casar por padrão específico da rodada, erro antigo contamina.
- `roblox/tool/gen_owner_v154.py`: gerador reprodutível dos dois baits (bundle embutido por script, sem heredoc).

## Pontos fracos numerados

1. **`ui` está provado, `feature` não.** 21 nós + 1 ScreenGui provam que o projeto executa na VM do cliente e
   constrói a janela; se a janela *funciona* (layout, input, abas) é veredito do dono — não medi clique nem arrasto.
2. **1 de 4 ScreenGuis é do projeto.** `Freecam`, `HUD_Unificada` e `Bag_Inventario` são do lugar; qualquer número
   de UI medido sem controle neste place está inflado em ~556 nós.
3. **5,0 s para construir 21 nós** é caro para uma janela inicial (biblioteca inteira em um chunk). Não medi o custo
   fora do playtest nem com o jogo cheio.
4. **`GloryHighlight` / `Glorybound_ESP_Cache` não apareceram** no `PlayerGui` — existem como nome no bundle
   (criação condicional/sob demanda). Não sei ainda se o ESP deles chega a montar; essa é a próxima pergunta.
5. **Um lugar só** (place 70436455086277). 2 execuções do mesmo lugar, não N lugares/máquinas.
6. **`version.json` segue em 1.46** — as notas v1.5x são a linha de ordens; o canônico continua comparando hashes
   contra `release-notes-v1.46.md` (declarado, não corrigido nesta rodada).

## Decisão (uma linha)

O canal de replicação da v1.53 **entrega o projeto do dono** e o efeito é medível e atribuível (21 nós, 1 ScreenGui,
controle 0); o que falta é o veredito de `feature` do dono e o ESP (`GloryHighlight`), não a entrega.

## Binarios medidos nesta rodada (hashes do disco, lidos agora)

- `mo-rbx-host.exe` — `944181a1300ffea1629bf66cf41d05ab9b6a131901f98e52cc077873851962d8` (o build imprime o proprio sha256; igual ao pin da v1.46 = build deterministica)
- `mo-rbx-ui.exe` — `a6397efadcd731bf7588d308ce2374e6e52b0f6ce9c3891c094eb32732d4a6c0` (binario reconstruido e conferido contra o que esta' em uso)
- `mo-client.dll` — `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` (inalterado)
- `hv1_native.dll` — `1b9630707ac70761d9372bd218bb348daa495e3625b97f78f9b9e04015ee88c6`
- `bridge_target.exe` — `aee8096798c3e1439d396a207c1a1012b970f4891323d5bcf58faf26bfbc766e` (reconstrucao NAO deterministica: no modo com build o gate compara presenca + pin documentado, e este pin so' vale ate' a proxima reconstrucao)
