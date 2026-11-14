# Corpus de compatibilidade (HV-2)

> **Fonte de verdade mudou (2026-11-14):** número aqui é `ran` (script carregou), não "funciona".
> A métrica de aceitação é `verdict.py`: **funciona = ran + ui apareceu + feature funcionou**, com
> veredito do dono. Ver `docs/PLANO-V4-ROTA-EXECUCAO.md` §8. O "11/19 carregaram" abaixo continua
> válido como medição de `ran` e **não** conta como compatibilidade.

Objetivo: transformar "compatibilidade" em número. Sem corpus, toda afirmação sobre rodar
script de terceiro é opinião.

## O que é

`corpus_run.py` roda cada script do corpus **no executor vivo** (painel + Roblox) e classifica
o primeiro bloqueio. Corpus de referência:

- 19 scripts do repositório público `femmehomme90-web/RayVoid_Scripts` — é o tipo de coisa que
  usuário de Wave roda (família que baixa o modelo *Rayfield Interface Suite* e monta GUI).
- 5 alvos de **biblioteca**: `lib/RayVoid.lua` (a UI própria dessa família),
  `lib/windui.lua` (WindUI dist), `lib/rayfield-source.lua` + `lib/rayfield-library.lua` e
  `moonhook-arsenal.lua` (hub que carrega lib externa via `loadstring(game:HttpGet(...))`).

Subdiretório é suportado: o nome relativo (ex.: `lib/windui.lua`) é passado ao harness e o
arquivo é copiado para o sandbox mantendo a árvore.

## Como roda

```bash
# 1. painel ativo e Roblox anexado
C:/hv/mo-rbx-ui.exe

# 2. scripts em C:\hv\corpus\*.lua  (o runner copia para o sandbox C:\hv\rbx-fs\corpus)
python corpus_run.py --wait 8 --resumes 12
```

Saída: tabela no terminal + `results.json` (também em `results-2.5.0.json` como snapshot).

## Como classifica

Cada script roda dentro de uma corrotina com **N resumes** (`--resumes`), com `wait(0.05)`
entre eles: assim o script atravessa yields iniciais sem travar o runner. Se estourar, o
veredito vem do texto do erro:

| veredito | significado |
|---|---|
| `RUNS` | carregou e iniciou (suspendeu ou terminou sem erro) |
| `RUNS(async erro)` | o corpo rodou, mas uma thread de `task.spawn` falhou — erro capturado no log do painel |
| `INSTANCE` | precisa criar instância (`Instance.new`, `game:GetObjects`) — limite in-process |
| `HOOKING` | precisa `hookfunction`/`getconnections`/`firesignal` — limite in-process |
| `HTTP` | falha de rede/`request` |
| `MISSING` | chamada a método/global que não existe (ou nil) |
| `SYNTAX` / `ENV` / `OTHER` | resto |
| `TIMEOUT/LOOP` | não respondeu na janela (loop sem yield ou script longo) |

## Resultado de referência — HV-2 2.5.0 (2026-11-14)

```
11/19 carregaram e iniciaram
RUNS           11   (9 hub scripts + Hub.lua + 86077558178558)
INSTANCE        4   anime-dice, Blow-up-Lucky-Blocks, 77084002576266, roll-a-gnome
MISSING         2   grow-a-chicken-fighter (index nil com 'WaitForChild')
                    test2 (index nil com 'AIMBOT' — fragmento de teste)
OTHER           1   storage-hunters-open-world (arity anônima — em investigação)
TIMEOUT/LOOP    1   test.lua (loop de propósito)
```

Os 4 `INSTANCE` morrem todos na **mesma linha (756)** do mesmo bootstrap: fazem
`game:GetObjects("rbxassetid://10804731440")` — que é o modelo
*"Rayfield Interface Suite"* — para carregar a GUI e clonar no PlayerGui. Isso exige instanciar
objeto no heap do cliente: fora do escopo do desenho out-of-process.

## Ferramentas de apoio

- `arity_probe.lua` — chama cada função global sem argumentos e lista quem exige aridade.
  **Atenção**: tem efeitos colaterais (limpa console, tenta `setfpscap`) e enche o log.
- Diagnóstico que envolve globais (trace de chamadas) **polui o processo do painel** —
  reinicie o painel antes de medir de novo. Ver `docs/COMPAT-NOTES.md`.
