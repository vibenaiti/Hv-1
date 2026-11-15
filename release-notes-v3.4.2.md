# HV-2 v3.4.2 — o projeto Wave do dono chega à criação da GUI (bundle + tags consertados)

Data: 2026-11-15 · cliente 0.747.0.7471481 (pid 13664) · repo `vibenaiti/Hv-1`

## Objetivo desta release

Fazer o **projeto Wave do dono** (`%LOCALAPPDATA%\Wave\Projects\123\src`, 9 módulos, 80 KB) rodar.
Antes: morria em duas falhas nossas. Depois: chega ao **único bloqueio que resta** — `Instance.new`.

## Fix 1 — bundle rodava na pasta errada (bloqueio real, medido)

O painel copiava o chunk para `C:\hv\rbx-scripts` e chamava `rbxcc bundle` lá. `require("./script.luau")`
não resolve nesse diretório → `[build] bundle falhou (rbxcc rc!=0)`. Manualmente, na pasta certa, o
bundle sempre funcionou (54.839 B, rc=0).

- `ui_pipe.inc` passa a guardar o caminho do `execfile` (`g_execSrcPath`);
- `maybe_bundle` grava entrada/saída **na pasta do próprio script** e aceita separador `/` ou `\`
  (o caminho do pipe vem com barra normal — primeira tentativa falhou por isso).

Medido depois: `[build] bundle ok (54839 bytes)` — byte-idêntico ao bundle manual.

## Fix 2 — `CollectionService` existia como porta de falha

`main.luau:224` usa `CollectionService:GetTagged(UI_TAG)` para remover a GUI antiga e `AddTag` na nova.
Registro **local** implementado em `mod_instance.cpp`: `AddTag`, `RemoveTag`, `GetTagged`, `GetTags`,
`HasTag` (256 entradas). Limite declarado no log uma vez:
`[gap] CollectionService: registro LOCAL (tags do jogo nao sao visiveis daqui)` — as tags criadas pelo
próprio script funcionam; as do jogo não são legíveis por leitura de ponteiro.

Medido: `CS:AddTag(p,'teste')=true · GetTagged=1 · HasTag=true · GetTags=1`.

## Onde o projeto para agora

```
[build] bundle ok (54839 bytes)
[exec] ok (scheduler)
[gap] CollectionService: registro LOCAL (...)
[gap] Instance.new(ScreenGui) indisponivel: requer o heap do cliente (in-process)
[erro] chunk:1076: Instance.new indisponivel neste desenho (in-process): ScreenGui
```

Ou seja: carregamento de módulos, tags, serviços e a leitura do jogo estão resolvidos; falta
**criar instância no cliente**, que é o mesmo bloqueio do `Highlight` do ESP (v3.4.1).

## Corpus e ledger

- Projeto do dono adicionado ao corpus: `C:\hv\corpus\wave123\` (10 arquivos) — corpus agora
  **38 scripts** / 6.554.215 B.
- `verdict.py freeze` passou a aceitar `.luau` (projetos Wave usam `.luau`; antes só `.lua`).
- Ledger: 38 scripts — `nao_roda 14`, `roda_sem_feature 13`, `sem_veredito 11`, `FUNCIONA 0`.
  `wave123/main.luau` = `ran=no` com evidência do erro acima.

## Known issues

1. `Instance.new`/`Highlight`/`GetObjects`: porta de falha nomeada (heap do cliente). É o bloqueio
   único que resta para o projeto do dono e para o ESP-`Highlight`.
2. `BrickColor.Color` sintético; `CFrame` sem rotação; `Enum` sintético.
3. `CollectionService` só vê tags criadas por nós.

## Hashes (emitidos pelas próprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `8877ea20aa4f0cadb2bc446163e7641c71ecbf44d7f87596f06f6933501cc210` |
| `C:\hv\mo-rbx-ui.exe` | `f2d36fa4dba4478948b17c2a2d07bcd86902055cf069d052a2e1095eb8ae0a94` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificação: `bash roblox/tool/verify-all.sh` com `NOTES=release-notes-v3.4.2.md`.
