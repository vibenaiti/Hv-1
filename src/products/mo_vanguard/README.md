# Hv-1 + M + O — Vanguard Edition

Branch: `feature/mo-vanguard`

Produtos:
- **M — Anti-cheat killer**: neutralização do Riot Vanguard (vgk.sys/vgc.exe) para permitir execução de código não autorizado.
- **O — Kernel-level cheat engine**: framework de memory editing/ESP/aimbot protegido pelo hypervisor L0.

Foco inicial: **Riot Vanguard / Valorant** no target Windows 10 19041.

## Estrutura

```
src/products/mo_vanguard/
  inc/              headers públicos e internos
  kernel/           módulos kernel compilados dentro do HvCore_v2.sys
  client/           ferramentas user-mode (CLI/GUI futuro)
  tests/            planos e scripts de teste
  docs/             intel/reversing sobre Vanguard
```

## Módulos kernel

| Arquivo | Produto | Função |
|---------|---------|--------|
| `mo_vanguard.c` | M+O | Entry point, dispatch IOCTLs, lifecycle |
| `mo_ac_killer.c` | M | Neutralização de vgk/vgc |
| `mo_cheat_engine.c` | O | Memory introspection, read/write game memory |
| `mo_memory_engine.c` | O | Scan físico, pattern match, GPA↔VA |
| `mo_vanguard_recon.c` | M | Mapear vgk.sys, callbacks, hooks, regiões |
| `mo_secure_channel.c` | M+O | Comunicação autenticada user↔kernel |
| `mo_anti_tamper.c` | M+O | Proteger o próprio produto |

## Build

Novos objetos já estão integrados em `src/build/build-phaseC-spoof.bat`.
Flag de compilação: `/DMO_VANGUARD_ENABLE=1`.

## Estado

- [x] Branch criada
- [x] Estrutura de diretórios
- [x] Intel de Vanguard arquitetura (docs/vanguard_architecture.md)
- [ ] Módulos stub
- [ ] IOCTls M+O
- [ ] Client CLI
- [ ] Testes em bancada
