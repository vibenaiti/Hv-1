# HV-1 v1.44 — ROTA B (bc → Proto → lua_State): cadeia medida até a página protegida, 0 Proto alcançável, instrumento validado

Ordem v1.44, plano escolhido pelo dono: **(b)** — seguir o elo já provado da cadeia por `bc` até o objeto de
bytecode e testar se ele contém `code`/Proto, publicando a funilagem e **lendo o conteúdo de cada salto**.

Estado re-medido: `client_ready rc=0 VERDICT jogando (pid=30500)`; `hv2ctl scripts=14`;
`aob_live dm ok=true` (dm=0x276AA809EC0, ws=0x27A20FE00D0 nesta sessão); módulo `[0x7FF7C6BC0000,0x7FF7CFF28000)`.

## 1. Instrumento primeiro: o teste de Proto tinha controle positivo QUEBRADO (declarado)

A 1ª versão do `d1_bc_proto.py` deu `proto_plantado -> []` — ou seja, **o próprio controle positivo reprovava
o fixture**. Causa medida: o controle plantado na memória do probe era lido por `ReadProcessMemory` (que só
fala com o alvo). Corrigido com reader direto; agora:

```
BCP CONTROLE proto_plantado em 0x18067EFFDD0 -> [('0x8', '0x18067effe50', 7, '0x18067effe60', 42)]
    (esperado 1 com base 0x0; aceito com base 0x8 — a varredura de base cobre 0/8/0x10/0x18)
BCP CONTRA outra_classe(Workspace=0x27A20FE00D0) teste_proto -> NENHUM (esperado)
BCP CONTRA bc+1 'Boot.client' -> elos=0 (esperado 0)
BCP CONTRA bc+1 'WeaponController' -> elos=0 (esperado 0)
```

Sem isso, o "0 candidatos" que vem abaixo seria INSTRUMENTO_INVALIDO.

## 2. O que a cadeia faz, salto por salto (conteúdo lido)

`roblox/tool/probes/d1_bc_proto.py` (read-only; **3 execuções idênticas**):

```
BCP 'Boot.client' inst=0x276D6993050 bc=0x276BCB6E000 hdr_censo=F86DB8CDF77F0000
  ELO1 [inst+0x120]=0x276BCB6E000 == bc -> True
  FUNIL_ELO2 VAs_na_imagem=32 legiveis=31 com_2o_salto_na_imagem=31
  ELO2 [bc+0x0]  = 0x7FF7CDB86DF8  rva=0x6FC6DF8  protect=0x2 type=0x40000   (.rdata RW-off)
  ELO3 [0x7FF7CDB86DF8] = 0x7FF7C7A4BE40 rva=0xE8BE40 protect=0x1 type=0x40000  (PAGE_NOACCESS)
  CONTEUDO elo3 (0x7FF7C7A4BE40): ILEGIVEL          <- o protetor esconde a primeira entrada
  ELO4 [0x7FF7C7A4BE40]=0x0 -> fim da cadeia
  CLASSE C objetos=4  (bc+0x08, bc+0x10, bc+0x50, ... -> [+0] na imagem) proto=(nenhum) em todos
BCP 'WeaponController' inst=0x276DB898FA0 bc=0x276DBA699F0 hdr_censo=40998615505F4B06
  ELO1 [inst+0x120]=0x276DBA699F0 == bc -> True
  FUNIL_ELO2 VAs_na_imagem=0 legiveis=0 com_2o_salto_na_imagem=0
  ELO2 SEM_LINK (funil publicado)
BCP CANDIDATOS_COM_PROTO=0 leituras_ok=57 falhas=6 bytes_lidos=4824
```

Leitura honesta de cada número:

1. **Boot.client chega a `.rdata` e morre numa página `PAGE_NOACCESS`** (protect=0x1): a cadeia de 3 elos
   fecha; o 4º salto é o protetor, não a minha busca. Nenhum conteúdo é legível ali — e é o próprio achado.
2. **WeaponController não tem mais elo 2** nesta sessão: **0** VAs na imagem dentro de `bc+0..0x400`
   (na rodada v1.39 havia **1**, em `bc+0x1B8` = `0x7FF7CECA0840`). O objeto `bc` de um `ModuleScript` do
   jogo **muda de forma entre sessões** (o cliente já passou por 3 rejoins nesta conversa). O funil está
   publicado (0/0/0) em vez de um "0 candidatos" cego.
3. **Teste de Proto: 0 candidatos** em todas as hastes alcançáveis e nos 4 objetos da classe C; a contraprova
   de outra classe (Workspace) também dá 0 — o teste discrimina e a assinatura de Proto (`k/sizek/code/`
   `sizecode` em 4 bases) **não aparece em nada alcançável a partir do `bc`**.
4. Mesmo que aparecesse, **um Proto não leva ao `lua_State`** (ele tem `code`/constantes, não o estado): a
   rota (b) não é uma rota para a VM — é uma rota para o código. Fica declarado, não maquiado.

## 3. D3 (amostra completa de threads, 117 × 3 instantes)

```
RIPB CONTROLE positivo(propria_thread) ret=1 err=18 rip=0x7ffdb9c8f4a4 esperado_ok=True   (nas 3)
RIPB threads_do_alvo=117 -> FUNIL contextos=117 sem_contexto=0 RIP_no_modulo=0 RIP_fora_do_modulo=117
```

**0 RIPs no módulo** nas 3 rajadas (o VM não apareceu executando código do módulo em nenhum instante
amostrado), com o instrumento validado (positivo `ret=1`; contra `buffer+8` → `ret=0 err=998`, v1.41 §2).

## 4. Tabela de rotas (v1.44)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1 ROTA B (bc → Proto)** | **REFUTADA** | Boot.client: 3 elos OK e 4º salto em `PAGE_NOACCESS`; WeaponController: **0** VAs na imagem em `bc+0..0x400` (era 1 na v1.39); **0 Proto** em 4 bases × todas as hastes; 3 execuções idênticas; `57` leituras ok / `6` falhas | **PASSEI** (plantado aceito; Workspace → 0; `bc+1` → 0 elos nas duas cadeias) |
| **D2** temporal | **NÃO EXECUTÁVEL** (sem L) | — | **PASSEI** (do predicado, v1.39) |
| **D3** threads 117 × 3 | **0 no módulo** | `117/117` contextos por instante; `RIP_no_modulo=0`; positivo `ret=1` | **PASSEI** |
| **D4** E3 data-only | **NÃO ENTREGUE** (depende de D2) | — | — |
| **D5** higiene | manter verde + declarar o bloqueio do foreground | (números abaixo) | — |

## 5. D5 — higiene

- O comando canônico em **um só passo** não cabe no foreground deste shell: wall medido **399–693 s**
  (7 execuções) contra teto de **420 s**; a evidência vem do processo em background, lido linha a linha.
- Guarda de ordem do `bridge_target` mantido (binário mais novo que a nota → SKIP **com o motivo**) e pin
  re-gravado.
- Coletores de higiene desta rodada (foreground, exit code por comando): `verify-all.sh --no-build rc=0`,
  `verify-prod.sh --no-build rc=0 (224/0/2)`, `verify-compat.sh --no-build rc=0 (53/0/0)`,
  `py_compile` do probe `rc=0`.

## 6. Mapa de proteção (re-publicado; agregado por `(Type, Protect)`)

```
regioes=5699
Type=0x0       Protect=0x1    regioes=191   MB=134153889.3  <- MEM_FREE (espaco livre; NAO e' heap)
Type=0x20000   Protect=0x0    regioes=411   MB=61054.9      <- MEM_PRIVATE sem acesso (o que o protetor esconde)
Type=0x20000   Protect=0x4    regioes=677   MB=1816.5       <- MEM_PRIVATE RW (heap do cliente)
Type=0x40000   Protect=0x4    regioes=63    MB=413.2        <- MEM_MAPPED RW
Type=0x1000000 Protect=0x20   regioes=104   MB=146.7        <- imagem executavel
Type=0x1000000 Protect=0x2    regioes=316   MB=103.7
Type=0x40000   Protect=0x1    regioes=1593  MB=74.2
```

## 7. Pontos fracos numerados

1. **A ROTA B não tem contraprova de outra classe sobre um `L`** — porque não elegeu `L`. O que existe é o
   controle positivo do teste de Proto + as contraprovas (`Workspace` → 0, `bc+1` → 0) e o funil do elo 2.
2. **O 4º salto do Boot.client morre em `PAGE_NOACCESS`**: a rota está bloqueada pelo protetor, não pela
   busca — e eu não posso (nem devo) furar isso nesta ordem (read-only, sem RX nova).
3. **O `bc` do `WeaponController` mudou de forma entre sessões** (1 VA na imagem em v1.39, 0 agora). Qualquer
   laudo que dependa do layout dele precisa re-medir a cada sessão — está anotado.
4. **0 Proto alcançável ≠ "não existe Proto"**: significa "não é alcançável por esta cadeia". A assinatura
   foi procurada em 4 bases de deslocamento e em todos os objetos da classe C; a ausência é da rota.
5. **A rota (b) leva a CÓDIGO, não ao `lua_State`** — declarado antes de qualquer conclusão otimista.
6. **D2/D4 bloqueados**; a VM acumula **7 classes refutadas** em duas rodadas (tt==9; agulha reversa;
   predicado de 3 saltos; DataModel como valor adjacente; threads/RIP; TString interned; bc→Proto).

## 8. O que NÃO foi entregue

- `lua_State` localizado (rota B refutada; 7 classes no total) → **D1 vermelho**.
- D2 (sem sujeito) e D4/E3 (depende de D2).
- A rota (a) do oráculo próprio e a rota (c) com desenrolar de pilha por `.pdata` (o dono escolheu B).
- Bump de versão: **não** (sem aceite).

## 9. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida: (a) custa a sua sessão e não move o vermelho (a VM).
