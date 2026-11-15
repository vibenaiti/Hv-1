# EVIDENCIA — B1 (escrita + execucao no processo) — 2026-11-15

Instrumento novo: `roblox/tool/probes/hv_b1.cpp` (build em `roblox/build/build-probe.bat` →
`C:\hv\hv_b1.exe`). Ele mede, nessa ordem, com o codigo de erro de cada chamada:

1. legibilidade **por pagina** de 4 paginas na regiao do loader do alvo;
2. `VirtualAllocEx` + `WriteProcessMemory` de 16 bytes conhecidos + `ReadProcessMemory` de volta
   comparados byte a byte;
3. execucao com **resultado calculado**: o stub le dois operandos da pagina de dados
   (`0x1111`, `0x2222`), soma, grava em `data+0x10` e devolve `0x600D` em `EAX`; o detour grava o
   retorno em `data+0x20` e um magic em `data+0x18`;
4. retirada do patch **so' com o detour ocioso** (contador de reentrancia em `data+0x28`).

Vetor de execucao: inline hook de 14 bytes (`FF 25`) em `user32!PeekMessageW` — o unico que a
bancada mediu funcionar (thread remota morre `0xC000071C`; `SetContextThread` cross-process trunca
`RIP`).

## 1. Alvo de controle (`victim.exe spinw`) — B1 completo

```
MEASURE wpm err=0 wrote=16/16
MEASURE rpm err=0 read=16/16 equal=sim
MEASURE stub bytes=27 data=0x22195470000
MEASURE hook target=0x7FFDB81BA150 stolen=15
MEASURE patch.write err=0 wrote=14
MEASURE patch.readback_equal=sim
MEASURE sum=0x3333 esperado=0x3333
MEASURE ret_eax=0x600D esperado=0x600D
MEASURE magic=0xB1B1B1B1B1 esperado=0xB1B1B1B1B1
MEASURE detour_busy_last=0 idle_ok=sim
MEASURE patch.removed=1
B1=PASS (escrita=ok execucao=ok soma=ok retorno=ok)
```

`0x3333` e' aritmetica sobre os operandos, nao constante: um `mov [x], k` copiado errado nao passa.

## 2. Cliente vivo (pid 19588, build `4ea8e854…`) — escrita OK, execucao FALHOU

```
MEASURE openprocess err=0 pid=19588
MEASURE module=RobloxPlayerBeta.exe base=0x7FF7E0950000 size=155983872
MEASURE page.loader.0..3 got=4096 err=0 (4/4 paginas legiveis)
MEASURE valloc code=0x288F5EC0000 data=0x288F5ED0000 err=0
MEASURE wpm err=0 wrote=16/16
MEASURE rpm err=0 read=16/16 equal=sim
MEASURE patch.write err=0 wrote=14 · patch.readback_equal=sim
MEASURE windows=2
MEASURE sum=0x0 · ret_eax=0x0 · magic=0x0
B1=FAIL (escrita=ok execucao=nao soma=nao retorno=nao)
```

**O processo 19588 morreu durante/implicitamente apos essa corrida** (novo pid `17856`, start
`15:29:54`; ultimo log do 19588 em `18:29:39Z`, sem mensagem de erro do Luau). Nao houve minidump
(`logs/crashes` sem `.dmp` novo; `hv_crash` lista o ultimo de 2026-11-14). O executor HV-2 ficou
com estado **obsoleto**: `hv_status` ainda reporta `pid=19588, attached=true, place_id=0` — o
executor nao re-resolve pid.

### O que ja' foi descartado por medicao

- **Detour errado**: o MESMO blob, no alvo de controle, produz soma/retorno/magic corretos e a
  vitima sobrevive a retirada do patch. O codigo do detour nao e' a causa.
- **Race na retirada do patch**: era a hipotese principal (o `hv_patch` documenta congelamento
  quando uma thread esta' dentro do trampolim). Agora a retirada espera `data+0x28` (reentrancia)
  ficar zerado; no controle, `idle_ok=sim`. Mesmo assim, no cliente o magic **nunca** foi escrito:
  o detour nao chegou a rodar antes da morte.

### Hipoteses restantes (nenhuma aceita sem medida)

1. **Deteccao com latencia (Hyperion).** A morte ocorreu ate' ~15 s depois da retirada do patch —
   compatavel com varredura periodica de integridade de `user32` (protecao/bytes), nao com falta
   imediata no dispatch. `hv_patch` (detour de 60 B, mesmo alvo) sobreviveu 3x hoje; a diferenca e'
   o `call` para uma segunda pagina nossa.
2. **Falha no primeiro dispatch do detour no cliente** (excecao nao tratada nao deixa log do Luau).

## 3. Proximo passo seguro (antes de tocar o cliente de novo)

- instrumentar o detour para gravar um "entry stamp" em `data+0x30` **antes** de qualquer chamada:
  se o cliente morrer com o stamp zerado, o detour nao rodou (hipotese 1); com stamp != 0, rodou e
  a falha esta' no caminho (hipotese 2);
- rodar o mesmo `hv_b1.exe` no controle com `--keep` e conferir que o stamp/idle funcionam;
- so' depois repetir no cliente **com `--keep`** (sem retirada) e decidir com o stamp.

## 4. Nota de custo

O pid 19588 estava em jogo (place `137629355240872`, 18 jogadores). A sessao dele foi perdida por
esta medicao. O cliente atual (`17856`) esta' na tela inicial e o executor nao esta' re-attachado.