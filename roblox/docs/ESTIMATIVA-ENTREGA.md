# ESTIMATIVA DE ENTREGA — HV-2 (base: medições de 2026-11-14)

Documento de estimativa. Tudo abaixo sai de número medido neste repo/host; onde é inferência, está
escrito "inferência". Unidade de tempo = **sessão de trabalho** (a sessão de hoje: ~65 min, 762
inserções em 8 arquivos, 6 commits, 4 injeções in-game, 24 checks de verificação).

## 1. Onde está a métrica de aceitação

| item | valor medido | fonte |
|---|---|---|
| UNC hoje | **27/83 = 32,5 %** | nota v2.8.0 (não re-medido desde então; `release-notes-v2.8.0.md:13`) |
| piso pedido pelo dono | 75 % = **62/83** (+35 testes) | diretiva |
| meta declarada | 99 % = **82/83** (+55); 100 % sUNC = 83 | handoff §1 |
| teto SEM VM in-process | **~35–45 %** (29–37 testes) | `release-notes-v2.8.0.md` ("teto medido") |

Consequência dura: dos 35 testes que faltam para 75 %, **no máximo ~2–10 são alcançáveis sem a VM
dentro do cliente**. O resto está atrás de um único bloco.

## 2. O que falta, em nomes

`roblox/docs/WAVE-SURFACE.md`: 203 nomes declarados pelo Wave, **52 presentes**, **151 ausentes**,
distribuídos por viabilidade (soma conferida no `diff.js`): **72 (i)** alcançáveis fora de processo,
**78 (ii)** exigem VM/estado Lua dentro do cliente, **1 (iii)** inviável.

Ou seja: 78 dos 151 nomes — e praticamente todos os 35 testes que faltam para 75 % — dependem do mesmo
pré-requisito: `getgc`, `hookfunction`, `debug.*`, `getconnections` sobre o `lua_State` do próprio
cliente.

## 3. Velocidade observada (o que já foi feito, medido)

| sessão / release | o que entregou | UNC |
|---|---|---|
| v2.8.0 | contrato UNC adotado, aliases, `debug.getinfo`, `crypt.*`, `cloneref`, canais | 21 → **27 (+6)** |
| v2.9.0 | execução in-process (hot-patch), 4 rotas medidas e 3 descartadas | 27 (0) |
| v3.0.0 (hoje) | prova in-game, 5 fixes, suite de 24 checks, protocolo `--restore`, dump externo 5/5 | 27 (0) |

Velocidade histórica da métrica: **+6 nomes em uma sessão**, quando a sessão é dedicada a nomes. As duas
sessões seguintes moveram 0 na métrica e removeram bloqueios estruturais (que é o que autoriza os +35).

## 4. Estimativa por bloco

| # | bloco | evidência de base | estimativa |
|---|---|---|---|
| A | fechar o que dá fora de processo (72 nomes (i), até o teto ~35–45 %) | +6 nomes/sessão medido | **2–4 sessões** → UNC 29–37 |
| B | **VM Luau dentro do cliente** (instanciar `lua_State` in-process, alocador próprio CRT-free, tick na thread existente, ponte para o estado do cliente) | 68 objetos Luau já compilam e rodam out-of-process (`mo-rbx-host.exe`); falta o bootstrap in-process e o alocador | **6–12 sessões** (é o bloco de maior variância; não há medição de velocidade da VM in-process — 0 linhas entregues) |
| C | 78 nomes (ii) sobre a VM pronta | mecânico depois do B; 4–8 nomes/sessão (inferência) | **10–20 sessões** |
| D | cauda para 99 % (20 testes restantes: `getgc/filtergc/hookfunction/debug.*/getconnections` completos) | inferência | **6–10 sessões** |
| E | anti-tamper / estabilidade (hoje: 4 mortes `0xC0000409`, 1 janela de 3 s vs 65 s não isolada) | 1 sessão consumida hoje por 1 protocolo | **3–6 sessões** |
| F | revalidação por build do cliente (53 offsets pinados; dump de 394 offsets por build) | recorrente | **1–2 sessões por update do Roblox** |

Somas:

- **75 % (62/83, piso do dono): 18–26 sessões** (P50 ≈ 22). Caminho crítico: B → C → E.
- **99 % (82/83): 24–34 sessões** (P50 ≈ 29). Caminho crítico: C → D → E.
- **100 % sUNC:** +2–4 sessões sobre o 99 % (o último teste costuma ser o mais caro).

Em tempo de calendário, com o ritmo de hoje (1 sessão/dia): **~3 a 5 semanas para 75 %**, **~5 a 7
semanas para 99 %**. Se as sessões forem 2 por dia, corte pela metade.

## 5. O que move a estimativa (e o que a estoura)

- **A favor:** se a VM instanciar in-process na primeira tentativa (A/B limpo, sem detecção), B cai de
  6–12 para 3–5 sessões e C roda a 8 nomes/sessão: 75 % em **12–15 sessões**.
- **Contra (probabilidade que eu não sei medir, e não vou inventar):** o anti-tamper detectar a imagem
  mapeada ou a VM (RWX/anonymous executable) e o cliente morrer em ~113 s como hoje. Se acontecer, B
  precisa de uma rota nova (imagem assinada? hollowing de módulo legítimo? VM em página não-executável
  com dispatcher próprio) e o bloco B vira 15–25 sessões sozinho.
- **Contra, certo:** cada atualização do cliente invalida offsets → bloco F, sempre.

## 6. Como refinar com 2 sessões (recomendação)

Spike de VM: instanciar `lua_State` dentro do cliente e fazer **`getgc()` devolver uma tabela real** +
`hookfunction` num método de engine. Isso é o teste que separa "mecânico" de "rota nova":
- se passar → estimativa colapsa para 12–15 sessões até 75 %;
- se falhar por anti-tamper → a estimativa de 18–26 não vale e precisa ser refeita com a rota nova.

## 7. O que já está pronto e não entra na estimativa

Cliente in-game lido por dentro (place/job/60k instâncias em 1,1 ms), execução in-process estável com
`--stage 3 --restore` (~18 min medidos), MCP dedicado falando canal user-mode sem driver, captura de
crash + minidump externo 5/5, suite de 24 checks, release `v3.0.0` publicada (`main 2f215da`).