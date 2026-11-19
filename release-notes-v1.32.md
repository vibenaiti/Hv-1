# HV-1 v1.32 — Gate 0 reprovado; M2 NÃO fechado (3/3 rodadas com `ok=0`), com a causa medida

**Sem bump.** Itens 4-8 exigem Gate 0 == 0; o item 2 (M2) rodou na bancada e **falhou 3/3**, então
M3 não foi iniciado.

## 1. Gate 0 (item 1) — reprovado

```
CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1605 readable=80637952
CLIENT_READY VERDICT MENU_OU_LOADING (pid=27568 dm=0)   -> rc=1
```

Itens 4, 5, 6, 7 e 8 (VM do cliente, execução mínima, loader do nosso blob, write pela API, paridade
Wave) **não mediram**. Destrava: entrar no place `97927337336367`.

## 2. Item 2 — M2 (captura de exceção): **NÃO FECHADO**

### O que foi construído (e funciona)

`win32k_bench.exe --crash-after <ms>`: crash **provocado e determinístico**, para que "0 eventos" deixe
de ser ambíguo. Medido:

```
WB CRASH_ARMED pid=5068 in_ms=3000
WB CRASH_NOW   pid=5068 tick=477645390      -> processo morre (AV em (int*)0)
```

`roblox/tool/probes/m2_veh_capture.sh`: 3 rodadas automatizadas com o critério do dono.

### Resultado do critério: 0/3

```
RUN 1 FAIL rc=32 bench=9916  V127 VEH_INSTALLED ok=0
RUN 2 FAIL rc=32 bench=26604 V127 VEH_INSTALLED ok=0
RUN 3 FAIL rc=32 bench=20584 V127 VEH_INSTALLED ok=0
M2 RESULT capture=0/3 fail=3
```

Nenhuma linha com EXC_CODE/RIP/RSP/TID porque o VEH **não chegou a ser instalado** no alvo.

### Causa raiz MEDIDA (duas camadas)

1. **`VirtualAllocEx(hp, 8, …)` → `err=5` (ERROR_ACCESS_DENIED)**. O slot de retorno ficava em VA 0, o
   stub escrevia no nulo e a instalação nunca era confirmada:
   `V127 SEH_FAIL: VirtualAllocEx err=5` (2×) → `V127 VEH_INSTALLED ok=0`.
   *Corrigido nesta rodada*: o slot passou a ser um offset livre da seção já mapeada
   (`sh.remote + 0x400`, seção nasce zerada; handler em +0x200, marcador em +0x58).
2. **A seção compartilhada não está coerente entre injetor e alvo** — e isso é o defeito de fundo:
   ```
   V127 VEH_SHARE marcador_local=0x5A5A5A5A marcador_via_RPM=0x0 (iguais=0)
   ```
   O injetor escreve o marcador na **sua** view e não consegue ler de volta pelo VA remoto (0x0). Se a
   view não é a mesma memória, o handler pode escrever à vontade: o injetor lê zeros para sempre. Isso
   invalida o desenho de captura, e explica todo "0 eventos" anterior sem precisar de hipótese extra.

Depois do fix (1), as 3 rodadas mostram o mesmo padrão: os 3 candidatos são pokeados com sucesso
(`V123 POKE … match=1 cs=0x33`) e o stub é escrito, mas o slot continua 0 → `ok=0`. Ou seja, o caminho
de instalação depende de uma escrita que não chega ao alvo — coerente com (2).

### Por que parei aqui (e não insisti)

3 falhas da **mesma classe** (`VEH_INSTALLED ok=0`). Pela regra do contrato, troca-se a estratégia em vez
de repetir a tentativa. A troca indicada pela medição é: **seção nomeada file-backed com o injetor
abrindo o mesmo nome** (ou ler sempre a view remota em vez da local) e **provar a coerência antes** de
qualquer instalação — um "marcador ida-e-volta" como pré-condição do M2, com número (0x5A5A5A5A em
ambos os lados) antes de tocar em VEH.

## 3. O que NÃO foi entregue

1. **M2 fechado** (1 linha por crash com EXC_CODE/RIP/RSP/TID em 3/3): **0/3**.
2. **M3** (hipótese única por classificação de RIP): não iniciado — depende de M2.
3. **Itens 4-8** (lua_State do cliente, `print('HVVM pid=…')` na VM do cliente, loader do nosso blob,
   write pela API do cliente, paridade Wave): bloqueados no Gate 0.
4. **Bump 1.32**: não feito.

## 4. Pontos fracos auto-declarados (com número)

1. `m2_veh_capture.sh` assere o **resultado** (linha com 4 campos) e não distingue "VEH não instalado" de
   "instalado e não disparou": hoje ele só reporta `ok=0` — a granularidade veio da leitura manual do log.
2. O crash provocado acontece **no módulo da bancada** (`win32k_bench.exe`), não em código mapeado por
   nós: mesmo com M2 verde, a classificação sairia `[OTHER]`, não `[MAPPED]`.
3. Marcador ida-e-volta: **1 sonda** medida (0x5A5A5A5A vs 0x0). Não repeti em 3 rodadas — é o próximo
   pré-requisito, não uma conclusão de 3 amostras.
4. `err=5` no `VirtualAllocEx` foi medido em 2 de 3 rodadas; nas demais o caminho nem chegou lá.

## 5. Refutações

- *"0 eventos capturados = VEH não dispara"* → **REFUTADO como leitura**: o VEH nem foi instalado
  (`VEH_INSTALLED ok=0`), logo "não disparou" nunca foi a questão.
- *"a seção compartilhada funciona (NtMapViewOfSection=0x00000000)"* → **REFUTADO**: status 0 só diz que
  o mapeamento foi criado; o marcador prova que as views **não são a mesma memória** (0x5A5A5A5A × 0x0).

## 6. Verificação canônica

`bash scripts/run_tests.sh --no-build` — ver fechamento do commit desta rodada.

## 7. Segunda ordem v1.32 (VM do cliente): Gate 0 reprovado; canário de âncora entregue e hipótese (a) refutada

### 7.1 D1 — Gate 0

```
CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1590 readable=80289792
rc=1
```
D2 (write no cliente), D5 (canário no cliente) e D6 (script externo) **não mediram**.

### 7.2 D4 — a premissa "canário contra bridge_target.exe" está REFUTADA por medição

`dumpbin /imports C:/hv/bridge_target.exe` → apenas `USER32.dll` e `KERNEL32.dll`; **0** símbolos
`lua*`. O alvo de bancada **não tem VM Luau** (é um DataModel falso), então um canário de `lua_State`
não tem onde rodar ali. A bancada que tem VM é o próprio host — o que é **Track A (fallback)** e assim
fica declarado, nunca vendido como D6.

### 7.3 D3 — hipótese escolhida: (a) troca de ponteiro em tabela gravável do `lua_State`
Pré-condição obrigatória: existir **âncora observável** do `lua_State`. Canário:
`roblox/tool/probes/vm_canary.py` (+ controle positivo `lua_anchor_ctl.c` → `C:/hv/lua_anchor_ctl.dll`).

**Controle positivo** (PE exportando `lua_gettop`, `lua_pcall`):
```
VM_CANARY file=C:/hv/lua_anchor_ctl.dll exports_lua=2 lua_gettop lua_pcall
VM_CANARY VERDICT ANCORA_OK (controle positivo)          rc=0
```
**Alvo real** (cliente, pid 27568):
```
VM_CANARY pid=27568 modulos=113 modulos_com_lua_no_nome=0
VM_CANARY pid=27568 modulo_principal=RobloxPlayerBeta.exe base=0x7FF7C6BC0000 size=0x9368000 (147.4 MB)
VM_CANARY pid=27568 ancora_exportada=0
VM_CANARY VERDICT SEM_ANCORA — hipotese (a) NAO testavel sem localizar o lua_State por assinatura  rc=3
```
E o mesmo critério aplicado aos NOSSOS binários:
```
VM_CANARY file=C:/hv/bridge_target.exe  exports_lua=0  VERDICT SEM_ANCORA   rc=3
VM_CANARY file=C:/hv/mo-rbx-host.exe    exports_lua=0  VERDICT SEM_ANCORA   rc=3
```
Consequência medida: **nenhum** binário do projeto (nem o host que comprovadamente contém Luau) exporta
`lua_*`, porque o Luau é ligado estaticamente. Logo a âncora da hipótese (a) **não existe por export** —
nem no cliente, nem em casa. O próximo passo é um localizador por assinatura dentro do módulo de 147 MB
sem símbolos, e só depois a troca de ponteiro.

### 7.4 Distância residual para "script externo rodando na VM do cliente" (medida, não estimada)

| # | pré-condição | estado medido | classe |
|---|---|---|---|
| 1 | Gate 0 (cliente em jogo) | rc=1, dm=0, 113 módulos | bloqueio externo |
| 2 | âncora do `lua_State` por evidência | `SEM_ANCORA` (0/113 módulos; detector provado) | engenharia |
| 3 | canário com efeito externo na bancada | premissa refutada (alvo sem VM) | engenharia |
| 4 | write pela API do cliente (D2) | não medido (Gate 0) | bloqueio externo |
| 5 | loader do nosso blob no cliente | não medido (Gate 0) | bloqueio externo |
| 6 | script rodando na VM do cliente (D6) | não medido (Gate 0) | bloqueio externo |

**0 de 6 verde = 100% de distância**. Do total, **4 pré-condições (67%)** estão travadas por ambiente
(`Gate 0`) e **2 (33%)** são trabalho de engenharia que não depende do cliente.

### 7.5 Pontos fracos auto-declarados (com número)

1. O canário mede a âncora **por nome de módulo/export**, não por assinatura de código: `0/113` prova que
   não há âncora exportada, **não** prova ausência de `lua_State` no processo.
2. O controle positivo é uma DLL de 2 KB com 2 exports triviais — prova que o detector lê exports, não
   que ele acharia um Luau embutido.
3. D4 não foi executado como o dono pediu (canário na bancada) porque a bancada não tem VM: é a própria
   refutação, mas significa que **nenhuma** execução de canário aconteceu nesta rodada (0 de 3 previstos).
4. Marcador de D2 e D5: 0 medições (Gate 0).

### 7.6 O que NÃO foi entregue

- D2 (write no cliente), D5 (canário no cliente), D6 (script externo na VM do cliente): **todos**
  bloqueados no Gate 0.
- D4 como especificado (3/3 na bancada): impossível — alvo sem VM (refutação acima).
- Bump: não feito (D6 não atingido).

### 7.7 Arquivos desta rodada

```
roblox/tool/probes/vm_canary.py          (novo, com --pid e --file, exit 3 = SEM_ANCORA)
roblox/tool/probes/lua_anchor_ctl.c      (novo, controle positivo)
C:/hv/lua_anchor_ctl.dll                 (2048 B, 2 exports lua_*)
```
