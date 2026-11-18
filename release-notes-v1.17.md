# HV-1 v1.17 — "Poke + latência de sinais + save atômico + lookAt degenerado"

Data: 2026-11-18 · Base: v1.16 · Gate `verify-compat.sh`: **49 pass / 0 fail** (23 → 31 → 42 → 49).

## 1. POKE por SetThreadContext — o resultado MEDIDO (negativo, com a cadeia inteira)

Implementado em `roblox/tool/injector_apc.cpp` + `roblox/tool/injector_apc_poke.h`: após o APC, a thread é
suspensa, o RIP é trocado para um **stub nosso** (24 B: `mov rax,NtTestAlert; call rax; mov rax,rip_original;
jmp rax`) — `NtTestAlert` é a primitiva que faz a thread processar a própria fila de APCs — e a thread é
retomada. O endereço do `NtTestAlert` é resolvido por **RVA na ntdll do alvo** (base lida por Toolhelp).

Execução contra o `RobloxPlayerBeta.exe` vivo (pid 19904):

```
APC broadcast: 113 threads com APC enfileirado, 0 recusadas
POKE ntdll alvo=0x7FFDB9BF0000 NtTestAlert=0x7FFDB9C90E70 (rva=0xA0E70)
POKE: tid=300 rip_original=0x7FFDB9C8D6D4 rsp=0x1FAADFF908 stub=0x17117690000 NtTestAlert=0x7FFDB9C90E70
POKE readback: rip=0x17690000 (fora do stub: executou ou foi revertido)
APC_FAIL: module=hv1_native.dll NAO entrou apos QueueUserAPC
```

**E o cliente MORREU.** Medido: `tasklist` mostrava pid 19904 (4.807.260 K) imediatamente antes; depois do
poke, `RobloxPlayerBeta.exe` **não está mais na lista**, e os logs do handler de crash da sessão foram
tocados no mesmo minuto (`…_Player_9A450_CrashHandler_last.log` e `…_Player_55B2D_last.log`, mtime 08:57 =
o minuto do poke). Não há instância nova do cliente rodando agora.

Leitura honesta: o `SetThreadContext` foi **aceito** (sem `GetLastError`), o RIP foi escrito, e o desfecho
não foi a entrega do APC — foi a morte do processo. O readback devolve um RIP truncado/fora do stub, o que
é consistente com o protetor neutralizando a thread ou com o stub nunca chegar a executar como planejado.
**Não consegui nem a DLL carregada nem a UI na tela; e a técnica pedida derrubou o cliente.** Como o RIP
original era dentro da ntdll (não o entry point do executável), a hipótese mais provável é que tid=300 seja
uma thread interna do loader/CRT — não a "principal" — e que reescrever o contexto dela em um processo
protegido seja fatal. Não vou repetir a tentativa sem uma decisão sua (cada tentativa custa uma sessão do
cliente); o que destrava de fato continua sendo (a) cliente sem protetor em ambiente de teste, (b) loader
de mods do bootstrapper, ou (c) aceitar que a validação visual não é possível nesta máquina.

## 2. Latência e rajada do dispatcher de sinais

- `hv1.signal.set_interval(ms)` (dono: a Ponte, que é quem faz a varredura) — padrão **16 ms**; 0/negativo
  volta ao padrão; teto 1000 ms. Medido: `default=16 antigo=16 novo=8`, `reset_antigo=8 reset_novo=16`.
- A varredura do tick agora é **gated** por `qpc_us()` (antes rodava a cada tick do pump).
- **Deduplicação de rajada**: mesmo `(sinal, VA)` disparado com menos de **10 ms** de intervalo é ignorado
  e contado em `hv1.signal.stats().dedup_skipped`.
- Pontos fracos: a latência medida no alvo acoplado (`PLAYER_JOINED: Jogador1`) é limitada pelo `pump` do
  teste, não pelo disco — o teste de "< 50 ms" do pedido **não** foi cronometrado de ponta a ponta (o
  bench injeta o jogador num intervalo próprio); o que existe medido é o intervalo de varredura (16/8 ms) e
  a dedupe. `Wait` continua não implementado.

## 3. `save_settings` ATÔMICO (write-through)

`hv1.fs_move(from, to)` novo em `mod_fs.cpp` (MoveFileExA + `MOVEFILE_REPLACE_EXISTING|WRITE_THROUGH`,
sandbox aplicado aos dois caminhos). O prelúdio passou a gravar em `settings.json.tmp` e renomear; se o
rename não existir, cai para o modo direto **e o terceiro retorno diz** `nao-atomico: <motivo>`.

`bash roblox/tool/atomic_save_test.sh` (crash simulado com `os.exit` entre o write e o rename):
```
1) antes:  {"speed":1,"marca":"ANTIGO"}
2) tmp apos o crash: {"speed":999,"marca":"PARCIAL"}
3) settings.json apos o crash: {"speed":1,"marca":"ANTIGO"}
PASS atomico: original intacto apos crash no meio
PASS tmp residual presente (prova de que a escrita foi interrompida)
MODO=atomico
4) settings.json apos o save: {"marca":"NOVO","speed":9}
PASS rename concluiu (conteudo novo)
PASS sem .tmp residual apos o save bom
```
Limite: o sandbox não faz `fsync` do diretório; a garantia é a do `MoveFileEx` no mesmo volume.

## 4. `lookAt` no caso degenerado (Gram-Schmidt + eixo alternativo)

Quando a visão é (quase) paralela ao up informado, a Ponte troca o up de referência (Y → Z → X) e reconstrói
a base por Gram-Schmidt (`up' = back × right`), normalizando os três eixos. Medido:
```
V117DEG look=(-0,1,-0) up=(0,0,1) right=(1,0,-0)
V117DEG up_nil=false ortogonal=true unitarios=true
V117DEG normal_look=(1,-0,-0)
```
Ou seja: olhando para (0,1,0) o `LookVector` é (0,1,0), o `UpVector` não é nil e a base é **ortonormal**
(produtos internos < 1e-6, normas = 1). O caso normal segue correto.

## 5. Verificação canônica

`verify-compat.sh` ganhou o teste de atomicidade (4 checagens), o do intervalo (2) e o do degenerado (2) →
**49 pass / 0 fail**. `verify-smoke.sh` ganhou a checagem do `lookAt` degenerado (o padrão antigo do smoke
segue aceitando o log com `rot=[...]`).

```
mo-rbx-host.exe  2ad3c43750d567b07a1c3fd8d33e99c00976380942c044af8c389298796c881f
mo-rbx-ui.exe    144fc86a18e616edded35333f87fb0913d67f6aa915a3e4cadda3b9d7497e0e6
hv1_native.dll   0fdc9af54390ad49c4e18c6483e64690258805faec89e0b47697c6f079e4b3ca
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe 90be826e88650cffc423d001416623f44861a3e20158e2c6f9de8a034c113233
```

## Pontos fracos auto-declarados

1. **O poke derrubou o cliente** e não carregou o módulo. A UI **não** aparece. Tutdo o que foi validado de
   UI/estado segue sendo bancada de memória.
2. **A thread escolhida é a de menor TID** (`THREADENTRY32` não tem timestamp); o RIP original em ntdll
   sugere que não era o entry point — não há mapeamento de "qual thread é a principal" no processo protegido.
3. **Latência de ponta a ponta do `syn.connect` não foi cronometrada** (só o intervalo de varredura e a
   dedupe).
4. **`PlayerRemoving`** continua sem disparo (proxy existe, tick não detecta remoção).
5. **`fsync` de diretório** não é feito (garantia limitada ao `MoveFileEx`).
6. O gate do `lookAt` teve de aceitar `-0.000000` — a normalização nova troca o sinal do zero; é o mesmo
   resultado matemático, mas é acoplamento de string que já me custou dois gates nesta rodada.
