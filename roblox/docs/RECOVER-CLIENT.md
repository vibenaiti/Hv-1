# DIRETIVA DE RECUPERAÇÃO — reabrir o cliente Roblox (HV-2)

Máquina: Windows x64 · autor: agente de recuperação HV-2.
Mecanismo = **LANÇAMENTO** (não escreve no processo do cliente).

## O que é
Reabre o cliente Roblox invocando o handler de protocolo registrado. O handler medido é:

```
HKCU\Software\Classes\roblox-player\shell\open\command
HKCU\Software\Classes\roblox\shell\open\command
  (Default) = "C:\Users\Administrator\AppData\Local\Fishstrap\Fishstrap.exe" -player "%1"
```

Comando literal que reabre:

```bat
"C:\Users\Administrator\AppData\Local\Fishstrap\Fishstrap.exe" -player "roblox-player:1+launchmode:play+launchtime:<ms>+placelauncherurl:<url-escapada>"
```

onde `placelauncherurl = https://www.roblox.com/Game/PlaceLauncher.ashx?request=<REQ>&placeId=<P>[&gameId=<G>]`
e `REQ = RequestGameJob` (com `--game-id`) ou `RequestPlay`/`RequestGame` (com `--no-job`).

## GUARDA DE 1 INSTÂNCIA (obrigatória)
Nesta conta **subir um segundo cliente derruba o primeiro**. Por isso, antes de lançar,
o script **conta** `RobloxPlayerBeta.exe` vivos por NOME (`tasklist`) e, se houver **≥ 1**,
**não lança**:

```
RECOVER_REFUSED: ja' existe cliente vivo (pid=<n> place_id=<n>) - subir outro derruba o primeiro
   -> exit 2
```

O único jeito de lançar com cliente vivo é o flag explícito **`--force`**, que imprime AVISO.
`--verify-only` nunca lança, então **não** é bloqueado pela guarda.

> **OPT-IN de lançamento:** lançar exige `--launch`. **Sem `--launch` o script NUNCA lança** —
> apenas detecta e sai com `RECOVER_NOOP: sem --launch nada foi lancado (clientes vivos=<n>)`
> (exit 3), sem efeito nenhum no host. A guarda de 1 instância só roda com `--launch`.

## Script
`roblox/tool/recover_client.py` (canônico, versionado). Ele:
1. aceita `--place-id` e opcional `--game-id` (ou `--no-job` / `--request`);
2. **sem `--launch` NUNCA lança**: detecta e sai com `RECOVER_NOOP ...` (exit 3);
3. com `--launch`, **aplica a guarda de 1 instância** (exit 2 se já houver cliente, salvo `--force`);
4. lança via `Fishstrap.exe -player "<uri>"`;
5. verifica por NOME (`tasklist`) e `aob_live.py <pid> dm`, exigindo `place_id != 0`;
6. imprime `RECOVER_OK place_id=<n> pid=<n>` (exit 0), `RECOVER_FAIL <motivo>` (exit 1),
   `RECOVER_REFUSED...` (exit 2) ou `RECOVER_NOOP...` (exit 3).

```bat
python roblox/tool/recover_client.py                                   # default = só detecta (exit 3)
python roblox/tool/recover_client.py --launch --place-id 137629355240872 --no-job --request RequestGame
python roblox/tool/recover_client.py --verify-only --timeout 10 --interval 5
```

## LIMITE CONHECIDO (leia antes de usar)
- **Reabrir o cliente: COMPROVADO.** Em duas tentativas o `RobloxPlayerBeta.exe` subiu.
- **Levar à PARTIDA sozinho: NÃO COMPROVADO.** O cliente abriu em `place_id = 0` (tela
  inicial) durante todo o health check. A junção é **não garantida**.
- A URI com `request=RequestGameJob&gameId=<guid>` aponta para um **job específico** que
  pode já estar morto. Se o cliente ficar na tela inicial, tente `--no-job`
  (`request=RequestPlay`, sem job id) — também não provado.
