# HV-1 v1.33 — Gate 0 reprovado (F1/F2/F3 não medem); P1 EXECUTADO e a premissa "sanitização" sai enfraquecida

**Sem bump.** S1 != 0 → F1, F2 e F3 não podem ser medidos. O que a rodada entrega é a premissa P1
medida (que era pré-requisito de qualquer técnica de contexto) e a higiene.

## S0/S1 — estado medido

```
S1  client_ready.sh 3 10 -> rc=1
    CLIENT_READY tentativa=3 pid=27568 ok=False place_id=None datamodel=0 regions=1572 readable=81162240
S0  canonico foreground: ver fechamento do commit (EXIT=0), tree limpa, HEAD==origin/main
```

## P1 — "Rip truncado = sanitização de contexto"? NÃO SUSTENTADO como afirmação

Binário: `C:/hv/p1_ctx.exe` (fonte `roblox/tool/probes/p1_context_layout.c`), processo **sem protetor**,
3 execuções, thread suspensa do início ao fim (nada executa).

```
P1 pid=1968 (processo sem protetor)
run=1 ALINHADO get1=1 rip_get=00007FFDB9C3CC70 set_same=1 get2=1 rip_same=00007FFDB9C3CC70 iguais=1
        | set_want=1 get3=1 rip_want=00007FF687AA1430 want=00007FF687AA1430 match=1
run=1 DESALINHADO ptr=...1A8 mod16=8 get=0 err=998 rip=0000000000000000
run=2 .. idem ..   run=3 .. idem ..
P1 RESULT alinhado_roundtrip_fail=0/3
```

Leitura dura:
1. **Alinhado (mod16=0, CONTEXT_FULL): round-trip EXATO em 3/3**, inclusive trocando `Rip` para um alvo
   conhecido (00007FF687AA1430 → readback idêntico). Em processo sem protetor, `Rip` **não trunca**.
2. **Desalinhado (+8, mod16=8): `GetThreadContext` retorna FALSE com err=998 (ERROR_NOACCESS) e o campo
   `Rip` fica 0x0000000000000000**, em 3/3 — exatamente o sintoma que vinha sendo chamado de
   "sanitização" (`Rip=0`).

Consequência lógica: o sintoma `Rip=0` tem uma causa barata e verificável (layout/alinhamento errado, com
leitura do buffer mesmo depois de FALSE). Portanto **"sanitização de contexto" não pode ser afirmada** —
nem como explicação do `Rip=0`.

Ressalva declarada: o caso desalinhado produz **FALSE + err=998**, não "sucesso com Rip truncado". A
telemetria v1.16-v1.21 registrava `NTSTATUS 0x00000000` com Rip truncado — isso **não** é explicado só
pelo desalinhamento. Fica nomeado como **mecanismo A (medido, explica Rip=0 lido após falha)** e
**mecanismo B (não medido, explicaria sucesso + bits altos zerados: leitura de campo com largura errada /
struct divergente)**. P1 derruba a conclusão anterior, não instala uma nova.

## P2/P3/P4 — premissas já refutadas (citadas, não reinterpretadas)

- **P2** (seção compartilhada): `marcador_local=0x5A5A5A5A` x `marcador_via_RPM=0x0` → views não coerentes.
- **P3** (âncora exportada): 0/113 módulos com lua; `vm_canary.py` com controle positivo → `SEM_ANCORA`
  no cliente **e** no nosso host (Luau estático).
- **P4** (Part do bait gera evento do alvo): `INSTANCE_CREATED … heap=host`, `childadded=0`.

## F1/F2/F3 — não medidos (S1 != 0)

| feature | critério | estado |
|---|---|---|
| F1 bridge vivo | bait 4/4 client + `--profile client` 6/0 | **não medido** (Gate 0) |
| F2 read/write coerente | PlaceId==sonda, W=Workspace, C=1, write 2 Parts 3/3 | **não medido** (README do menu: workspace nil) |
| F3 execução externa | script na VM do cliente + fnv1a igual + sem RX nova | **não medido**; bloqueio duplo: Gate 0 **e** S4 sem localizador |

## Distância residual (medida, 6 pré-condições)

| # | pré-condição | estado | classe |
|---|---|---|---|
| 1 | Gate 0 (cliente em jogo) | rc=1 dm=0 | ambiente |
| 2 | âncora de VM | `SEM_ANCORA` (0/113) | engenharia |
| 3 | canário com efeito externo | não executado (alvo de bancada sem VM) | engenharia |
| 4 | write no cliente | não medido | ambiente |
| 5 | loader aceita o blob | não medido | ambiente |
| 6 | script na VM do cliente | não medido | ambiente |

**0/6 = 100%**. 4 (67%) ambiente, 2 (33%) engenharia. O que mudou nesta rodada **não** foi essa
contagem: foi a **qualidade** da barreira 2 — agora sabemos que a técnica de contexto tem um pré-requisito
medível (alinhamento/BOOL) antes de qualquer conclusão sobre protetor.

## Pontos fracos auto-declarados (com número)

1. P1 usou **thread própria suspensa** (3/3), não uma thread de terceiro: não cobre o caso de
   `NtGetContextThread` em thread de outro processo com handle de direitos reduzidos.
2. Testei **um** desalinhamento (+8). Não varri +1..+15, então não sei se algum offset produz "sucesso com
   truncamento" (o mecanismo B segue aberto).
3. P1 mede **CONTEXT próprio** (mesmo processo). A conclusão vale como refutação de "sanitização provada",
   não como prova de que o protetor não existe.
4. Nenhuma etapa de F1/F2/F3 rodou: 0 de 3 features com qualquer medição nesta rodada.

## O que NÃO foi entregue

- F1, F2, F3 (nenhuma medição — S1 != 0).
- S4 (localizador de VM), S5 (canário), S6 (loader), S7 (paridade Wave): não iniciados.
- Bump e consolidação v1.28-v1.33.

## Arquivos desta rodada

```
roblox/tool/probes/p1_context_layout.c   (novo)
C:/hv/p1_ctx.exe                         (148992 B)
```
