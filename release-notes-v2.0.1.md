# v2.0.1 — recalibração para o client 0.747 + correção do bundle

A 2.0 saiu com offsets pinados em 0.745 e o client vivo já era **0.747.0.7471481**
(`version-4ea8e85481e34f46`). Resultado medido na 2.0: `attach` OK e `PROBE FAIL datamodel`.
Esta release recalibra com o dump oficial da build viva e corrige um bug do bundler.

## Validado (bancada C:\hv, client 0.747 em partida real)

- `mo-rbx.exe 0 probe` depois da recalibração: `DM`, `PlaceId`, `GameId`, `ServerIP|port`,
  `JobId`, `Workspace`, `Players`, `LocalPlayer`, nome, `UserId`, `Character`, posição do
  HRP, `Health`, `WalkSpeed`, `JumpPower` — todos lidos. Evidência completa em
  `roblox/docs/OFFSETS.md`.
- `hv-up.bat` → `[OK] HV Stack ativo` (canal mapeado neste boot, sem double-map).
- `mo-rbx-host.exe --selftest` → **51 pass / 0 fail em 4016 ms**.
- `mo-rbx-host.exe --status` → 17 módulos / 99 nomes (versão reportada `HV-2 2.0.1`).
- Diff completo 0.745 → 0.747 (14 símbolos mudaram) em `roblox/docs/OFFSETS.md`; os dois
  dumps ficam versionados em `roblox/docs/offsets-version-*.json`.

## Mudanças

- `include/rbx_offsets.h`: atualizado para `version-4ea8e85481e34f46`, com os símbolos que a
  UI antes usava como número mágico (GuiObject Visible/Text/Enabled, TaskScheduler,
  ModuleScript::ByteCode, Primitive::Size/Flags/Velocity) agora nomeados.
- `src/mo-rbx-ui.cpp`: 16 números mágicos trocados por constantes do header
  (`OFF_HUM_*`, `OFF_GUI_*`, `OFF_CAM_*`, `OFF_PRIM_*`, `OFF_TS_*`).
- `src/mo-rbx.c`: o bloco de 27 `#define` local foi removido; passa a incluir
  `rbx_offsets.h` (a duplicação era justamente o defeito apontado na auditoria da 2.0).
- Bug real: o bundler do painel escrevia o script em `%TEMP%`, então `require("./mod")`
  resolvia relativo ao temp e falhava. Agora escreve em `C:\hv\rbx-scripts\_ui_exec.luau`
  e empacota dali.
- `RBX_VERSION` = 2.0.1 (selftest atualizado).

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| mo-rbx-host.exe | 1412096 | `1AE38BC7390ABB6C9B37B0BB5B6C7575A4F8E76D4C29FB1F0F500CA40449F00E` |
| mo-rbx-ui.exe | 1443840 | `64F1BD7315869DF1CD8B1BBBD62E7BFFD79BB90BFE467C6A4BE0437E4FE46989` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

## Known issues

- Validação in-game completa (Writing/Drawing/scripts/bundle pelo painel) está **em
  andamento pelo dono** com `C:\hv\CHECKLIST-v2.0.md`. O que está provado aqui é o canal,
  a leitura da cadeia e o selftest offline.
- `OFF_GUI_ABSSIZE` (0xfc) não consta no dump 0.747 — pendente de verificação com GUI real.
- `OFF_SCR_BC_SZ` (tamanho do blob de bytecode) continua sendo sonda local, não offset de dump.
- Absent por desenho: `hookfunction`, `newcclosure`, `getrawmetatable`, `hookmetamethod`,
  `getconnections`, `firesignal`, `decompile`, `WebSocket`, `Instance.new`.
- Overlay/painel continuam sem teste headless automatizado.

## Commits incluídos

Diff de `v2.0..v2.0.1` em `main`.