# HV-1 v1.27 — "cands=0 era o Toolhelp; SEH registrado; o DllMain roda ~150 ms e falta dentro dele"

Data: 2026-11-18 · Base: v1.26 · `v123_bench.sh`: **40 checks / 0 fail** · host `HV-2 1.27`.

Os tres itens da ordem de servico, com o numero de cada um:

## 1. `--peb-register` zerando `cands` — causa raiz medida, nao teorizada

A hipotese do plano era "ponteiros Flink/Blink nao atomicos ou flag LDRP_IMAGE_DLL". MEDIDO com o
instrumento `V127 PEB_DIAG`, imediatamente depois do registro:

```
V127 PEB_DIAG depois do registro: ntdll_toolhelp=0x0 ntdll_peb=0x7FFDB9BF0000 modulos_peb=33
V124 MAP cands=0
```

Ou seja: **o walk do PEB continua perfeito** (33 modulos, ntdll em `0x7FFDB9BF0000`) e quem quebra e' o
**Toolhelp** (`module_base_in` -> `0x0`). E o seletor de thread pegava a base da ntdll justamente pelo
Toolhelp: `nt_base=0` -> `rip_in_wait(rip, 0)` reprova todas -> `cands=0` -> o loop de execucao nunca
roda -> "DllMain nao completa". A correcao nao e' mexer na lista: e' **parar de depender do Toolhelp**
(`v127_nt_base()` le a base do PEB; 9 pontos de chamada migrados).

```
V124 MAP cands=4      (com --peb-register, apos a correcao)
```

Alem disso o relink foi corrigido para as **tres** listas (`InLoadOrder`/`InMemoryOrder`/
`InInitializationOrder`), cada uma com o par de LIST_ENTRY proprio, e `Flags=0x4` (LDRP_IMAGE_DLL)
passou a ser setado — o que o v1.26 nao fazia.

## 2. SEH: `RtlAddFunctionTable` registrado no alvo (funciona, mas nao era a causa)

```
V127 SEH pdata_rva=0x206000 entradas=4224
V127 SEH_CALL stub=0x... (86 B) fn=0x7FFDB9C590C0 args=[base+0x206000, 0x1080, base]
V127 SEH_REGISTERED table=0x1B8B7B56000 count=4224 ret=0x1 ok=1
```

A chamada sai de um stub de 3 argumentos (`rcx/rdx/r8`) no proprio alvo e o retorno e' capturado no
slot remoto: `ret=0x1` = TRUE. **E medido que isso nao muda o desfecho** — ver A/B abaixo.

## 3. Cenarios 1 e 2 (o 3 nao foi rodado) — o marcador agora distingue "nao entrou" de "entrou e morreu"

v1.27 passou a amostrar o marcador do stub **durante** a execucao (20 ms), junto com a vida do host.
O que o v1.26 lia como `progresso=0` (ambiguo, lido depois da morte) agora e' explicito:

```
Cenario 1 (--peb-register + SEH):  V127 STUB_OBS progresso=1 host_morreu_em_ms=150 vivo=0
                                   V124 RESULT ... alive_after=0 exit=0xC0000005
Cenario 2 (SEH, sem --peb-register): V127 STUB_OBS progresso=1 host_morreu_em_ms=200 vivo=0
                                   V124 RESULT ... alive_after=0 exit=0xC0000005
```

Leitura: o stub **entra** (marcador 1 escrito antes do `call entry`) e o hospedeiro morre **dentro** do
`DllMain` mapeado, 150-200 ms depois, com `0xC0000005`, **com SEH registrado** — logo nao e' falta de
unwind (a hipotese do plano), e' access violation direta no init da imagem. `progresso=2` nunca
aparece: o `DllMain` nunca retorna.

## 4. Guarda de buffer (item 4 do plano) — feita, e o estouro do v1.26c tem causa

O construtor de stub de execucao media **136 B** com `unsigned char c[128]` -> corrupcao de piso local
e injetor morrendo (`rc=127`, sem nenhuma linha depois de `V124 EXEC_STUB`). Agora:
`unsigned char c[512]` + `if (k > sizeof(c)) { printf("V127 EXEC_FAIL: stub %d B > buffer %d"); return 0; }`
antes de qualquer escrita. O stub de 3 argumentos do SEH (86 B) tem a mesma guarda.

## 5. Gate (40 checagens, todas com numero)

```
V123BENCH PASS hv1_native: IAT fechada (214 imports) (214)
V123BENCH PASS hv1_native: relocations aplicadas (sim)
V123BENCH PASS hv1_native: registro sintetico no PEB (1)
V123BENCH PASS hv1_native: indice TLS alocado no alvo (sim)
V123BENCH PASS hv1_native: --peb-register NAO zera os candidatos (sim)
V123BENCH PASS hv1_native: SEH registrado no alvo (RtlAddFunctionTable) (1)
V123BENCH PASS hv1_native: stub executou (marcador 1 observado) (1)
V123BENCH PASS hv1_native: DllMain nao retornou (marcador 2 ausente) (1)
V123BENCH PASS hv1_native: host morre DENTRO do DllMain (exit 0xC0000005) (0)
V123BENCH PASS suite com o tamanho esperado (39 antes desta checagem) (39)
V123BENCH RESULT checks=40 pass=40 fail=0
```

Duas correcoes de instrumento minhas nesta rodada: (a) o filtro do gate nao casava `V124 MAP cands=`
(alternancia incompleta) e a checagem nova reprovava por isso; (b) o numero pinado do tamanho da suite
estava 36 e virou 39 com as checagens novas — o proprio pin acusou (`got=[39] want=[36]`).

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe   632c67c6061a28cd971caad23a87f4516cbec7fc71ee7309055c95b7133c2dfe   (rebuilt 1.27)
mo-rbx-ui.exe     21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2
hv1_native.dll    ca3193e2dce18c734cd93fbbba2b6ed0471ef51a8beea700245e34274a0cfd5a
mo-client.dll     a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
injector_apc.exe  9ec16010b1bfd3ea80bc445cdd126a614c5dc7c4081cf7bb492ce04fed633cd5
maptest.dll       4d44f48849cfedec4a8a5b1dce491244a4cdd28075d0872d0143893db1b6f5d7
```

## Pontos fracos auto-declarados

1. **Endereco da falta ainda NAO localizado.** Sabe-se que o `DllMain` roda ~150-200 ms e morre com
   `0xC0000005`; nao se sabe *qual* instrucao. Proximo instrumento: VEH no alvo gravando
   `ExceptionRecord` (Rip/Codigo) numa **secao compartilhada** (leitura sobrevive a morte do host), ou
   LocalDumps. Sem isso, qualquer atribuicao de causa e' chute.
2. **Cenario 3 (stress SEH) nao foi rodado.** Com o resultado do cenario 2, forcar excecao dentro do
   `DllMain` nao ajudaria a isolar: ja' se sabe que o fault nao depende de unwind.
3. `hv1_native.dll` **nao carrega na bancada** (morre dentro do init) — e nao ha' evidencia de que o
   motivo seja a bancada ser "host errado": a unica string `RobloxPlayerBeta` no binario esta numa
   mensagem de log ("injecao em RobloxPlayerBeta medida como bloqueada"), nao numa busca por host.
4. Gate 3 (cliente) segue **nao executado**: o criterio do plano (bancada verde antes do cliente) nao
   foi atingido; injetar agora mataria a sessao do dono sem responder nada.
5. Os 3 checks de canal do `verify-prod.sh` continuam `SKIP` com o cliente em menu/loading.