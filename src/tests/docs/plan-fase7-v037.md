# Plano/Registro - Fase 7: coexistencia Vanguard (v0.37)

## Problema (descoberto 2026-10-22)
vgc (userspace Vanguard) falhava com exit 128 desde >=10/17 — Valorant VAN -79.
Cadeia de bissecao em bancada (vgk 1.19.1-18):
1. Stock (sem bootkit): vgc RUNNING, Valorant abre.
2. EfiGuard ativo SEM HvCore (servico disabled): vgc RUNNING. EfiGuard inocente.
3. EfiGuard + HvCore boot-start: vgc exit 128. HvCore visivel = vetor.
4. HvCore carregado + chave de servico deletada: vgc exit 128. Registry/SCM inocente.
=> Deteccao = modulo HvCore na PsLoadedModuleList (driver nao-WHQL listado).

## Fix v0.37
HvStealthUnlinkModuleList() no fim do HvCoreDriverEntry: unlink das 3 listas
(InLoadOrder/InMemoryOrder/InInitializationOrder) via DriverSection.
Gate: Parameters!StealthModuleUnlink (DWORD, default 1; 0 desliga).
PatchGuard nao verifica a lista de modulos — seguro em 19045.

## Validacao (bancada, 2026-10-22 ~11:25 UTC)
- Boot com v0.37 (sha256 926885b79e0238555c128d2b6a912e4fb230bc4b5ac111de43f0cd5fde4e83cc):
  HvCoreR15 RUNNING, vgk RUNNING, **vgc RUNNING**, **VALORANT abriu** (confirmado
  pelo Felipe). Primeira coexistencia completa da historia do projeto.
- driverquery nao lista HvCoreR15.

## NAO testado ainda (proximos gates)
- Resident (SVM launch) com jogo aberto — vgk/vgc podem detectar o hypervisor
  por timing/CPUID mesmo com o modulo escondido.
- MoKiller neutralize (ARM) com vgc saudavel — vgk neutralizado pode se
  auto-reportar pro vgc se tiver self-check.
- Objetos remanescentes visiveis: \Driver\HvCoreR15 (Object Manager), device
  + symlink, notify routine registrada. Se o vgk enumerar isso, proxima camada.
- MoAutoNeutralizeArm segue 0 nesta bancada.
