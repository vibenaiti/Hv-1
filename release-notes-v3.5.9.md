# HV-2 v3.5.9 — B1: prova de escrita/execucao in-process (instrumento + resultado medido)

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1` · sem mudanca de
compilacao dos tres binarios publicados (host/ui/dll com os mesmos hashes da v3.5.8); entra um
**probe novo** (`hv_b1.exe`, fora do verify-all) e a evidencia de B1.

## 1. O que entrou

`roblox/tool/probes/hv_b1.cpp` + linha de build em `roblox/build/build-probe.bat`. Ele mede, com o
codigo de erro de cada chamada:

1. legibilidade **pagina a pagina** (4 paginas na regiao do loader) — `ReadProcessMemory` e'
   tudo-ou-nada entre paginas, entao leitura grande nao diz QUAL pagina falhou;
2. `VirtualAllocEx` + `WPM` de 16 bytes conhecidos + `RPM` de volta, comparados byte a byte;
3. execucao com **resultado calculado**: o stub soma dois operandos que ele le da pagina de dados
   (`0x1111 + 0x2222`), grava em `data+0x10` e devolve `0x600D` em `EAX`; o detour grava o retorno
   em `data+0x20` e um magic em `data+0x18`. Constante nao serve: passa ate com copia errada;
4. retirada do patch **so' com o detour ocioso**, por contador de reentrancia em `data+0x28`.

## 2. Medido

| alvo | escrita | execucao | soma | retorno | veredito |
|---|---|---|---|---|---|
| `victim.exe spinw` (controle) | `wpm err=0 16/16`, `rpm equal=sim` | magic `0xB1B1B1B1B1` | `0x3333` == esperado | `0x600D` == esperado | **B1=PASS** |
| `RobloxPlayerBeta.exe` pid 19588 | `wpm err=0 16/16`, `rpm equal=sim`, patch readback `sim`, 4/4 paginas legiveis | magic **`0x0`** | `0x0` | `0x0` | **B1=FAIL** (execucao) |

O processo 19588 **morreu** nessa corrida (novo pid `17856`, start `15:29:54`; ultimo log
`18:29:39Z`, sem erro de Luau, sem `.dmp` novo). `hv_status` ficou **obsoleto** (`pid=19588`,
`attached=true`) — o executor nao re-resolve pid.

Descartado por medicao: o detour nao e' a causa (mesmo blob passa no controle) e a race de retirada
foi fechada com o contador de reentrancia (`idle_ok=sim` no controle). Restam duas hipoteses, ambas
declaradas em `roblox/docs/B1-EVIDENCIA-2026-11-15.md` §2: deteccao com latencia (Hyperion) ou
falha no primeiro dispatch sem log.

## 3. Proximo passo (com o instrumento ja' pronto)

Carimbar `data+0x30` na ENTRADA do detour, antes de qualquer chamada; rodar `--keep` no controle e
depois no cliente. Stamp zerado = o detour nao rodou (hipotese 1); stamp != 0 = rodou e falhou
adiante (hipotese 2). Nenhuma medicao no cliente antes disso.

## 4. Hashes (iguais aos da v3.5.8: nenhum fonte dos tres binarios mudou)

- `mo-rbx-host.exe` `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f`
- `mo-rbx-ui.exe` `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af`
- `mo-client.dll` `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3`

## 5. Ponto fraco declarado

B1 **nao** esta' fechado: a escrita no cliente esta' provada, a execucao do NOSSO codigo no cliente
nao. E o custo foi real — a sessao de jogo do pid 19588 (place `137629355240872`, 18 jogadores) foi
perdida nessa medicao.