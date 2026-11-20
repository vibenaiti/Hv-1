# HV-1 v1.37 — Laboratório: Studio analisado, e a resposta medida à pergunta "Studio serve como o cliente?"

**Sem bump.** Rodada de reconhecimento do ambiente novo (Studio com `mmo2` em Play), com números.

## 1. O que está vivo agora (medido)

```
RobloxStudioBeta.exe    pid=29920   3.064 MB RSS
RobloxCrashHandler.exe  pid=21892
RobloxPlayerBeta.exe    AUSENTE  (Gate 0 = 2 = fechado)
```

**O playtest do Studio NÃO cria um processo `RobloxPlayerBeta.exe`** — medido: só Studio e o crash handler.
Consequência direta: nenhum dos meus gates de cliente (`client_ready.sh`, `aob_live.py`, o injetor com os
offsets do cliente) tem a quem se anexar enquanto o alvo for Studio.

## 2. Studio × Player — comparativo medido

| item | Studio | Player |
|---|---|---|
| executável | `RobloxStudioBeta.exe` base `0x7FF605390000` size `0xE032000` = **234 MB** | `RobloxPlayerBeta.exe` base `0x7FF7C6BC0000` size `0x9368000` = **154 MB** |
| meu probe de DataModel (`aob_live.py`) | **falha**: `{"ok":false,"error":"modulo nao encontrado","wanted":"RobloxPlayerBeta.exe"}` | funciona quando há place |
| chamada de playtest cria processo do cliente | **não** (medido) | n/a |
| RVAs que eu já localizei (função de erro `0x2584460`) | binário diferente → **não transferem** | válidos (medido e estável entre sessões) |
| nomes de script legíveis | **sim**, pelo canal sancionado: StudioMCP peer **Server** | só com place carregado |

## 3. Resposta conhecida (o que o laboratório tem)

Via StudioMCP (peer Server, modo Play), o censo de scripts do `mmo2` — 30+ entradas com nome e tamanho:

```
Script|Workspace.Massachusetz_pt.Health|703
LocalScript|Workspace.Massachusetz_pt.Animate|28802
LocalScript|Players.Massachusetz_pt.PlayerGui.Freecam.FreecamScript|66415
LocalScript|StarterPlayer.StarterPlayerScripts.Boot.client|3308
ModuleScript|StarterPlayer.StarterPlayerScripts.Render.CameraController|8756
ModuleScript|StarterPlayer.StarterPlayerScripts.Render.CharacterAnimator|6371
ModuleScript|StarterPlayer.StarterPlayerScripts.Net.ClientNet|2490
ModuleScript|StarterPlayer.StarterPlayerScripts.Prediction.ClientPrediction|5281
ModuleScript|StarterPlayer.StarterPlayerScripts.Combat.WeaponController|10419
...
```

Isso é o "resposta conhecida" que o laboratório precisava: eu sei o **nome** e o **tamanho** de cada script.

## 4. Mas os nomes NÃO aparecem no heap como string do Luau (medido)

Procurei as duas formas, em **60.018 páginas (234 MB)** do heap do Studio:

| forma buscada | ocorrências "blob" | ocorrências como `TString` (NUL-delimitado + cabeçalho não-ASCII) |
|---|---|---|
| `WeaponController` | 29 | **0** |
| `Boot` | 436 | **0** |
| `FreecamScript` | 5 | **0** |
| `CharacterAnimator` | 5 | **0** |
| `ClientPrediction` | 5 | **0** |
| `@StarterPlayerScripts`, `@Boot`, `@WeaponController`, … | — | **0** |

Detalhe que evita eu me enganar: as 29 ocorrências de `WeaponController` têm contexto
`...PlayerScripts.Combat.WeaponController|10419\nModul...` — é o **buffer da minha própria resposta do
StudioMCP**, não dado da VM. O teste de cabeçalho (`[texto−0x10]` não-ASCII) é justamente o que separa as
duas coisas, e ele diz: **nenhuma é `TString` da VM nesta janela**.

## 5. Resposta à pergunta do dono

**Sim, Studio é materialmente diferente — e técnicas validadas no Studio não substituem a verificação no
cliente.** Três razões, todas medidas:

1. **Binário diferente** (234 MB × 154 MB, outro nome de módulo): todo RVA/offset que eu obtenha no Studio é
   inútil no Player, e vice-versa. O que transfere é só o **layout estrutural do Luau** (cabeçalho de
   `TString` = 0x10, tabela de strings, `lua_State`), que é o mesmo engine.
2. **O playtest não cria processo de cliente** — então não há "cliente" para os gates medirem.
3. **Os nomes de script não estão como `TString` na janela varrida**, nem na forma curta nem na forma
   `@caminho`. O canal que lê nomes é o StudioMCP (sancionado), não a memória.

**Recomendação**: **publique o jogo no cliente normal.** É lá que (a) os gates que eu já validei existem,
(b) o `RobloxPlayerBeta.exe` aparece como processo, (c) o `--mode scripts` deixa de ser 0, e (d) a invariante
"nome de script real" passa a ter sujeito — exatamente os 4 itens que estão travados em 0/6.

O que eu entrego assim que o cliente estiver no place, em ordem: `client_ready.sh` (Gate 0), `--mode scripts`
(contagem + nomes), `aob_live.py dm` (PlaceId real), depois os 3 checks do `verify-all` e o `--profile client`
do `verify-bridge`.

## 6. O que NÃO foi entregue

- Nenhuma invariante nova fechada: o laboratório deu **resposta conhecida** (nomes de script) mas os nomes
  **não** foram localizáveis no heap pelas duas formas testadas.
- R1/R2 de E2 continuam como estavam (INSTRUMENTO_INVALIDO / não executada).
- Varredura limitada a 234 MB dos ~3,4 GB de heap do Studio (7%).

## Distância residual

**0/6 = 100%.** O ambiente mudou (Studio em Play), mas nenhuma das 6 pré-condições depende do Studio: 4 delas
exigem o **cliente** no place, e as 2 de engenharia seguem sem invariante validada.
