# HV-2 v3.5.10 — B1 fechado no cliente (execucao provada) + mecanismo da morte do alvo

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1` · sem mudanca de
compilacao dos tres binarios publicados (host/ui/dll com os mesmos hashes da v3.5.8).

## 1. Discriminador `data+0x30` no `hv_b1`

O detour passou a gravar, **antes de qualquer outra logica**:

```
data+0x30 = 0xDEADBEEF   (entrada)
data+0x38 += 1           (contador de dispatch)
data+0x40 = 0xFEEDFACE   (saida, antes do jmp de volta)
```

E o probe ganhou um monitor de 3 s que le `WaitForSingleObject` + `GetExitCodeProcess` + os carimbos
a cada 100 ms (post-mortem sem dump), mais o modo `--unhook <pid> --target <VA>` (restaura o
prologo original lendo os bytes da nossa copia do `user32`).

## 2. Medido — cliente vivo (pid 17856)

```
MEASURE wpm err=0 wrote=16/16 · rpm err=0 read=16/16 equal=sim
MEASURE patch.write err=0 wrote=14 · patch.readback_equal=sim
MEASURE windows=4
MEASURE t=0ms entry=0xDEADBEEF exit=0xFEEDFACE dispatch=3635 busy=0
MEASURE t=3000ms (idem) · MEASURE alvo_vivo_apos_3000ms=sim exit_code=STILL_ACTIVE(0x103)
MEASURE sum=0x3333 esperado=0x3333
MEASURE ret_eax=0x600D esperado=0x600D
MEASURE magic=0xB1B1B1B1B1 esperado=0xB1B1B1B1B1
B1=PASS (escrita=ok execucao=ok soma=ok retorno=ok)
```

**B1 fecha**: o nosso codigo executa no cliente (3.635 dispatches em 3 s), a ABI esta' correta
(soma e retorno exatos) e o alvo sobreviveu aos 3 s de medicao.

## 3. Mecanismo da morte (medido, nao deduzido)

O pid 17856 morreu **depois** da medicao (novo pid `24856`, start `15:36:22`), com o hook ainda
armado (`--keep`). Os dois carimbos estavam escritos (`0xDEADBEEF` e `0xFEEDFACE`) e o contador
`busy` estava zerado: o detour entrou **e voltou** — nenhuma excecao dentro do nosso codigo.

| corrida | patch removido? | morte | carimbo de entrada |
|---|---|---|---|
| pid 19588 | sim (~1,5 s depois) | ate' ~32 s depois da corrida | nao existia nesta versao |
| pid 17856 | nao (`--keep`) | ~30-60 s depois do probe | `0xDEADBEEF` presente |

Conclusao: a morte e' **externa e com latencia** (checagem periodica de integridade), nao falha no
dispatch. Bate com a hipotese 1 do `B1-EVIDENCIA-2026-11-15.md`. Duas sessoes de cliente foram
perdidas no total (19588 e 17856); Fishstrap reabriu o cliente sozinho nas duas vezes.

## 4. Caminho seguro para B2 (sem hook)

`hv_exec` continua funcionando no cliente e `loadstring` roda **bytecode cru do nosso compilador**
dentro dele:

```
[exec] ok (scheduler)
LOADSTRING ok=true val=2          # loadstring('return 1+1') -> f() == 2
```

Isso da' o veiculo de B2 sem tocar em `user32`: publicar os blobs do canario (`raw`, `w`, `o`) em
arquivo e executar `loadstring`/`loadfile` correspondente, comparando os tres resultados. Se `w`
devolver `CANARY_DIFF` e `raw`/`o` devolverem `CANARY_OK`, o decoder do cliente **nao** decodifica
AUX — e o veredito tem de ser medido no estado que o executor usa (a pergunta "qual `lua_State`"
segue aberta e e' o que separa esse teste de uma prova sobre o ScriptContext).

## 5. Regra operacional que fica

Nao armar hook em `user32` no cliente vivo sem uma janela de retirada **menor** que a deteccao
(medida: < 30 s) — e, para B2, preferir o canal do executor, que nao altera pagina de sistema.

## 6. Hashes (inalterados)

- `mo-rbx-host.exe` `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f`
- `mo-rbx-ui.exe` `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af`
- `mo-client.dll` `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3`

## 7. Pontos fracos declarados

- `--unhook` nao pode ser exercitado no cliente: nas duas corridas o processo ja' estava morto
  quando fui restaurar (`OpenProcess err=87` = pid inexistente).
- `hv_status` segue **obsoleto** (`pid=19588`, `attached=true`): o executor nao re-resolve pid, e a
  leitura do log nao distingue sessao viva de replay.
- O teste de `loadstring` prova que **algum** `lua_State` do executor aceita blob cru; nao prova que
  seja o do ScriptContext.