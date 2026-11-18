# HV-1 v1.5 — "Wave Platform" (Native UI, Wave API, Marketplace)

Data: 2026-11-17
Base: v1.4 (228/39/30/35/32 + 15). **Sem regressão:** as cinco suítes anteriores seguem verdes;
gate novo `verify-integ.sh` **33 pass / 0 fail / 0 skip**.

## O que entra

### 1. Native UI (Panel)
- `hv_dr --panel` abre a janela Win32/GDI do editor: nodes desenhados, arestas, arrasto com mouse real,
  dialogo de parametro (EDIT + OK/Cancelar), botao salvar e captura BMP da janela.
- Medido (modo `--script`, determinista, 3/3 execucoes):
  `PANEL_OK: native window created, 3 nodes rendered (edges=2 drag=1 edit=1 saved=1)`,
  node 1 arrastado de x=40 para x=180, intervalo do node afk editado de 5 para 2.5, wave salvo.
- API: `hv1.panel.script()` — o painel entra na Wave API (janela real + mesmos handlers).
- **PREMISSA REFUTADA:** "usar ImGui" não é possível nesta bancada — não existe um único arquivo
  `imgui*` no repo nem em `C:\hv` (medido). Vendorar ~10k linhas numa rodada não é entrega honesta;
  a função pedida (ver, arrastar, editar, salvar) foi implementada com UI nativa e medida.

### 2. Wave API (SDK)
- `hv1.cloud.sync_async(root, origin)` roda a sincronização em **thread própria**; o script continua
  executando (`hv1.cloud.status()` diz idle/running/done). Medido: **1128 voltas** de trabalho com o VM
  ativo durante a sync, `1 wave uploaded`.
- `hv1.editor.*`, `hv1.analytics.*`, `hv1.telemetry.publish`, `hv1.marketplace.*` e `hv1.panel.*`
  formam o SDK; `hv1.env(name)` traz config de processo (o Luau não tem `os.getenv`).
- Segundo `sync_async` concorrente devolve BUSY (não enfileira) — medido no gate.

### 3. Marketplace público com versão
- `hv1.marketplace.publish(nome, "1.0", fonte)` → `MARKETPLACE_OK: <nome>@1.0 published to global hub`,
  blob + sha no hub e índice de versões (`<nome>.index`).
- `hv1.marketplace.versions(nome)` → `1.0,1.1`; `hv1.marketplace.install(nome, versao)` baixa,
  **confere o sha antes de gravar** e cacheia em `C:\hv\marketplace\<nome>@<versao>.luau`.
- "Outra conta" = cache limpo + mesmo hub: medido (install de 1.1 vindo do hub, 3947 B).
- Fail-closed: versão fora de MAJOR.MINOR → `MARKETPLACE_BAD_VERSION`; versão inexistente →
  `MARKETPLACE_DOWNLOAD_FAIL`.

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.5 `verify-integ.sh` | **33 pass / 0 fail / 0 skip** |
| Gate v1.4 `verify-dist.sh` | 32 pass / 0 fail |
| Gate v1.3 `verify-secure.sh` | 35 pass / 0 fail |
| Gate v1.2 `verify-composer.sh` | 30 pass / 0 fail |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Painel | 3 nodes, 2 arestas, drag dx=140, edit 5→2.5, saved=1, BMP 1.010.466 B |
| Sync assíncrona | 1128 voltas de VM durante a transferência; 1 wave enviada |
| Marketplace | 2 versões publicadas (1.0 e 1.1), install verificado por sha |
| Ace v1.5 | 18 PASS / 0 FAIL (blob 4554 B) |

## Correções nascidas da medição

1. **`http_fetch` dereferenciava out-params incondicionalmente** → `publish` (que passa NULL para não
   receber corpo) morria com **exit 139**. Guardas + caminho PUT validado por status 2xx.
2. **JSON do painel inválido**: `save_path` saía com backslash cru (`json.load`: "Invalid \escape").
   Helper `json_esc` no emissor.
3. **Roteiro do painel parava em edit=0**: dialogo modal com laço aninhado travava o roteiro; separado
   em `dlg_open` (modeless) + `dlg_wait` (só no caminho interativo).
4. **`--seconds/--demo` não chegavam ao painel** (parseados depois do pre-scan) → janela que não fechava.
5. **`os.getenv` inexistente no Luau** → `hv1.env(name)`.

## Limites declarados

1. **Sem ImGui** (não vendorado): a UI é GDI nativa. Arrasto/edição/salvamento medidos; o que não existe
   é o framework citado no briefing.
2. **O arrasto por mouse real é flaky no desktop desta bancada** (medido: 1 de 3 execuções sem evento,
   janela sem foco). O gate usa o caminho determinista (mesmos handlers por mensagem) e o relatório diz
   qual dos dois foi usado (`drag_src`).
3. **Marketplace sem auth/conta/TLS**: "outra conta" = outro cache com o mesmo hub; um hub hostil serve
   qualquer blob cujo sha ele mesmo publicou.
4. **Sync é de arquivos `.luau`** por manifesto; conflito simultâneo (dois autores na mesma wave) não tem
   merge — o último publish vence.
5. **`hv_dr.exe` não é bit-reproduzível** (sem `/Brepro`): o hash é informativo.
6. **`mo-client.dll` não reconstruída** (fonte inalterada; `C1083: MinHook.h` ausente na bancada).

## Binários

```
mo-rbx-host.exe  192fc6f0a3f2725ac2a49fcb596d91f9d39d79d6e626277b2a1932b8faacc1ac
mo-rbx-ui.exe    e1f7cbee803fe9e3be7dc417666bc6c0271d858b9d89069f40b4fd3cda7b8228
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        20024d034faccc34f5b13e8195cedfa710631e79298f3e1046e6f0f0bf70641b   (informativo)
```

## Arquivos

```
roblox/src/rbx_panel.cpp        (novo)  janela Win32/GDI: nodes, arestas, arrasto, dialogo, salvar, BMP
roblox/include/rbx_panel.h      (novo)  PanelReport + panel_run / panel_run_script
roblox/src/rbx_platform_lua.cpp          hv1.panel.* / hv1.cloud.sync_async|status / analytics
roblox/src/rbx_market.cpp                publish/versions/install com versao + fix dos out-params
roblox/src/rbx_cloud.cpp                 job assincrono (thread + estado)
roblox/src/mod_env.cpp                   hv1.env(name)
roblox/tool/probes/hv_dr.cpp             --panel / --script / --demo + JSON escapado
roblox/tool/baits/test_wave_integrated.luau (novo) Ace v1.5
roblox/tool/verify-integ.sh     (novo)  gate v1.5
scripts/run_tests.sh                     roda as 7 suítes
roblox/docs/WAVE-INTEGRATION-v1.5.md (novo) laudo
```

## Upgrade

```
bash roblox/tool/verify-integ.sh      # 33/0/0
bash roblox/tool/verify-dist.sh       # 32/0/0
bash roblox/tool/verify-secure.sh     # 35/0/0
bash roblox/tool/verify-composer.sh   # 30/0/0
bash roblox/tool/verify-wave.sh       # 39/0/1
bash roblox/tool/verify-prod.sh       # 228/0/0
```
