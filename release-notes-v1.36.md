# HV-1 v1.36 — R1 (contexto de thread, read-only) executado com controle positivo; 49 rótulos fracos, 0 fortes

**Sem bump.** Rodada de leitura de contexto. Gate 0 continua `dm=0` (R4 depende do dono).

## Tabela de rotas

| rota | classe | tentativas | resultado | número | controle positivo | próxima |
|---|---|---|---|---|---|---|
| **R1** contexto de thread (read-only) | leitura de registradores | 1 | **49 rótulos fracos, 0 fortes** | 49 `campo+0x80=…`; 0 `TSTRING:`; 0 `ESTADO` | **PASSEI** | refinar rótulo |
| R2 donos da tabela (192 ponteiros) | varrer holders | 0 | não executada | — | pendente | executar |
| R3 assinatura de código em memória | xref de memória a partir de `0x2584460` | 0 | não executada | — | pendente | executar |
| R4 escapar do menu | ambiente | 0 | **bloqueada (dono)** | Gate 0 = 1, `dm=0`, `--mode scripts` = 0 | — | dono entrar no place |

## R1 — controle positivo ANTES da corrida no cliente (exigência da ordem)

`vm_thread_ctx.py` lê contexto com `SuspendThread → GetThreadContext(CONTEXT_FULL) → ResumeThread`
(**nenhuma escrita**; `SetContextThread` não é usado em nenhum caminho do arquivo).

```
SYNTH pid=21444 ... tstring_texto=0x294C4CC0041
CONTROLE positivo: TCTX pid=21444 CONTROL va=0x294C4CC0041 classes=['TSTRING:Signal'] -> CONTROLE_PASSOU
CONTROLE negativo: TCTX pid=21444 CONTROL va=0x1           classes=[]                -> CONTROLE_FALHOU
```

O controle negativo **tem** de falhar, e falhou: o classificador não inventa conteúdo onde não há.

## R1 no cliente — os números

```
TCTX pid=28696 registradores_classificados=49
TCTX pid=28696 VERDICT REGISTRADORES_COM_CONTEUDO n=49
exemplos:
  tid=23900 rip=0x7FFDB9C8DCD4 rdx=0x1406FFFB00 -> ['campo+0x80=0x1EFAF6D2460']
  tid=12068 rip=0x7FFDB9C8D6D4 r9=0x14093FF250  -> ['campo+0x80=0x14093FF3E0']
  tid=30496 rip=0x7FFDB9C91084 rsp=0x14087FF1D8 -> ['campo+0x80=0x1F700000000']
  tid=29812 rip=0x7FFDB9C910E4 rsp=0x1406BFF5D8 -> ['campo+0x80=0x1FE79C59D40']
```

Três leituras honestas:

1. **0 rótulos fortes**: nenhum registrador apontou para um `TString` validado (`TSTRING:`), e nenhum para
   uma estrutura autorreferente (`ESTADO(l_G volta)`). Os 49 são todos do tipo fraco `campo+0x80=0x…`.
2. **O rótulo fraco é fraco por construção**: qualquer ponteiro para heap tem *algo* legível em `+0x80`.
   Ou seja, ele não discrimina — e isso é um defeito do meu classificador, do mesmo tipo que o P5 já pegou
   duas vezes (`len` de TString, `tag ≤ 9`). **Vou tratar `campo+0x80` como rótulo inválido** até exigir
   autorreferência, e o `n=49` não deve ser lido como "49 candidatos".
3. **Todos os RIPs estão em `ntdll` (`0x7FFDB9C8…`)**: as threads capturadas estavam em espera/alerta no
   momento da leitura — coerente com o cliente parado na tela inicial. Não houve nenhuma thread com RIP em
   código do módulo principal ou com registrador apontando para a VM.

## Distância residual

| # | pré-condição | estado |
|---|---|---|
| 1 | Gate 0 | 0 (rc=1, dm=0) |
| 2 | localização da VM | 0 (R1 sem rótulo forte; 12–15 candidatos anteriores sem prova temporal) |
| 3 | canário com efeito externo | 0 |
| 4 | write no cliente | 0 |
| 5 | loader aceita o blob | 0 |
| 6 | script na VM do cliente | 0 |

**0/6 = 100%.** R1 não moveu a pré-condição 2, mas produziu um resultado utilizável: o rótulo fraco está
identificado e deve ser substituído por autorreferência antes de qualquer nova varredura.

## Sobre autorizar R4 (entrar no place)

A ordem pede que eu autorize R4 se puder autorizar uma só coisa. **R4 não é minha para autorizar**: entrar
no place é ação da sua sessão Roblox. Concordo com sua avaliação e registro o motivo em números: das 6
pré-condições, **4 dependem do Gate 0** (write no cliente, loader, script na VM, e a invariante
"nome de script real"), e o `--mode scripts` já medido em **0** destrava no momento em que o cliente entrar.
Enquanto isso, R2 e R3 são as duas que eu posso executar sem você — e são exatamente onde a cadeia quebrou.
