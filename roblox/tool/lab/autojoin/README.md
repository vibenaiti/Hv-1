# autojoin — instrumentalização do join do cliente (estado 2026-11-25)

Ciclo de join SEM clique humano + instrumentos de ambiente/detecção. Tudo dentro do arsenal
(`roblox/tool/...`), operável pelos fluxos do hv2mcp.

## Resultados medidos (25/11, cliente build pe-4F25C703-154566656)

- Join por software PROVADO: `place_id=70436455086277` atingido 3x (1 assistido + 2 E2E pelo script;
  61,7 s e 93,3 s; confirmação cruzada nos logs do Fishstrap: `Joining Game (70436455086277/<job>)`
  e em `hv2ctl dm`).
- `delivery_mode=background` (PostMessage) NÃO chega ao engine do Roblox (tela idêntica — cache do
  window-state engana; a verdade é `hv2ctl dm`). Só `foreground`/SendInput passa.
- Coords no espaço do PNG do `get_window_state` (janela 2560x1040 → PNG 1456x591):
  tile mmo2 = (241,557); botão Play do painel = topo (1175,152); barra grande = (1170,568)
  [a barra é o clique confiável nos 2 E2E]. Recalibrar se a janela mudar de tamanho.
- 1 cliente por vez: com um cliente aberto (gamelib OU em jogo), abrir outra sessão gera warning do
  Fishstrap que exige Yes/No do dono. Fluxo de troca: taskkill → confirmar morto → subir UM
  (`hv_client start`).

## Componentes

| arquivo | papel |
|---|---|
| `hv2_autojoin.py` | fluxo de join por software (cua-driver foreground): warm-up de renderização → tile → barra play → verificação por `hv2ctl dm`. Exit 0=JOIN_OK, 2=sem cliente/janela, 3=falha. |
| `join_auto.sh` | ponte: exige cliente vivo e chama o autojoin; ecoa `JOIN_OK pid=...`. |
| `corpus_recheck_loop2.sh` | loop de janelas: taskkill → start → autojoin → `sweep_corpus.py --resume` (nunca toca o results canônico). |
| `hv2_procwatch.py` | processos secundários (cliente/handlers/launcher) + órfãos + `PRONTO_PARA_START` + logs de erro/warning (Fishstrap, Player, CrashHandler). `--clean` mata só crash-handlers Roblox órfãos. |
| `wait_death2.py` | detecção de morte pelo processo em si (OpenProcess+WaitForSingleObject+exit code). Medido: tasklist atrasa +4,63 s; WFS0/hv_watch no ms exato. |

Requisito: cua-driver instalado (hermes computer-use; daemon com `cua-driver autostart kick`).

## Caminho vmclient (próxima fase — join in-process pelo nosso arsenal)

Ordem pedida pelo dono: o join deve evoluir para LER e EXECUTAR pela VM do cliente (via hv2mcp),
usando o cua-driver apenas para automatizar testes até lá.

- **Fase 1 — leitura/mapeamento (FEITA 25/11)**: `roblox/tool/probes/joinmap.py` varreu o módulo
  (147,4 MB, 16 068 regiões lidas, 0,6 s) e mediu as strings do fluxo de join (JSON em
  `C:/hv/hv2out/joinmap_33372.json`):
  `PlaceLauncher.ashx` RVA 0x718CD66 · `joinScriptUrl` RVAs 0x718C780/0x718E1C0 ·
  `[FLog::GameJoinUtil` RVA 0x74C25E0 · `gameinfo` inline em código RVA 0x14CA7A · `launchmode` 0x745AFE8.
- **Fase 2 — xref**: achar as referências RIP-relativas no `.text` para as RVAs acima → funções
  candidatas do fluxo (montagem da request do PlaceLauncher, parse do joinScript, launch).
- **Fase 3 — execução vmclient**: chamar a função de launch pela VM in-client (ou instrumentar
  leitura+execução via hv2mcp) = o join "sozinho" sem UI.

## Uso rápido

```bash
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
"$PY" roblox/tool/lab/autojoin/hv2_procwatch.py            # ambiente + logs (exit 0 = pronto)
"$PY" roblox/tool/lab/autojoin/hv2_autojoin.py            # join por software (cliente no gamelib)
bash roblox/tool/lab/autojoin/join_auto.sh                # ponte (JOIN_OK/FALHOU)
bash roblox/tool/lab/autojoin/corpus_recheck_loop2.sh 12  # ciclo completo de janelas
```
