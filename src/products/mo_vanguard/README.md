# Hv-1 + M + O — Vanguard Edition

Branch: `feature/mo-vanguard`

Produtos:
- **M — Anti-cheat killer**: detecção/neutralização do Riot Vanguard (`vgk.sys`/`vgc.exe`) para permitir execução de código não autorizado.
- **O — Kernel-level cheat engine**: framework de memory editing protegido pelo hypervisor L0.

Foco inicial: **Riot Vanguard / Valorant** no target Windows 10 19041.

## Estrutura

```
src/products/mo_vanguard/
  inc/mo_vanguard.h         API pública e IOCTLs
  kernel/
    mo_vanguard.c           entry point, dispatch, lifecycle
    mo_ac_killer.c          módulo M: detecção de Vanguard + PE inspection
    mo_cheat_engine.c       módulo O: attach/read/write/scan/protect
    mo_secure_channel.c     canal autenticado / ping
    mo_pe_tools.h/c         parser PE em kernel-space
  client/mo_cli.c           CLI user-mode
  tests/                    planos e scripts de teste (futuro)
  docs/vanguard_architecture.md  intel sobre Vanguard
```

## Módulos kernel

| Arquivo | Produto | Função |
|---------|---------|--------|
| `mo_vanguard.c` | M+O | Entry point, dispatch IOCTLs, lifecycle |
| `mo_ac_killer.c` | M | Detecção de `vgk.sys`/`vgc.exe`/`VGTray.exe` e PE inspection |
| `mo_cheat_engine.c` | O | Attach, read/write, scan e protect de processo |
| `mo_secure_channel.c` | M+O | Ping + comunicação autenticada |
| `mo_pe_tools.c` | M+O | Parser PE para inspectionar drivers/processos |

## Build

Integrado em `src/build/build-phaseC-spoof.bat`:
- `/DMO_VANGUARD_ENABLE=1`
- compila objetos M+O e linka em `HvCore_v2.sys`
- compila `mo_cli.exe`

## CLI

```
mo_cli ping
mo_cli status <target>        # target 0 = Vanguard
mo_cli neutralize <target> <flags>
mo_cli attach <pid>
mo_cli read <pid> <addr> <size>
mo_cli write <pid> <addr> <hex...>
mo_cli scan <pid> <start> <end> <hex...>
```

## Estado

- [x] Branch criada
- [x] Estrutura de diretórios
- [x] Intel de Vanguard (`docs/vanguard_architecture.md`)
- [x] API pública e IOCTLs
- [x] Módulos kernel M+O (scaffolding funcional)
- [x] CLI user-mode
- [x] Parser PE em kernel-space
- [x] Build OK no Windows
- [ ] Testes de runtime em bancada (bloqueado: `testsigning` off para manter Vanguard)
- [ ] Neutralização real de callbacks (requer hypervisor ativo)
- [ ] Módulo O com NPT shadow/walk de page tables
