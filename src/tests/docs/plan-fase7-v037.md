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

## ADENDO (2026-10-23) — SB ON real: mapped path + PatchGuard vivo

Ambiente virou SB ON (firmware) — Vanguard exige. Consequencias:
- EfiGuard/bootkit morto com SB; HvCoreR15 BOOT_START unsigned = repair loop
  (winload 0xc0000428). Servico deixado start=disabled. Carga vigente:
  **kdu -prv 30 (AMDRyzenMasterDriver) -map**, funciona com SB ON (VBS off).
- **PatchGuard VIVO** (EfiGuard nao desarma mais): 0x109 Arg4=0x18 (notify
  callout modification) pegou PsSetLoadImageNotifyRoutine de imagem
  nao-listada ~26-40min pos-map (BSOD 15:27, dump 102326-13234-01).
- Fix v0.41: caminho mapeado NAO registra image-notify por default (gate
  StealthImageNotify=1 so p/ diagnostico). Soak validacao: 90min mapped-idle
  limpo, canal stealth vivo, zero dumps. Risco residual: hook MajorFunction
  do \Driver\Null pode dar 0x109/0x1c (driver-object corruption) — se
  ocorrer, canal migra p/ shared-memory polling (zero superficie PG).
- kdnet impossivel com SB (debug flag bloqueada). Diagnostico: dumps +
  probe-pull + canary.

## ADENDO 2 (2026-10-24) — B3: captura P0 vgk sob resident (probe-pull)

- Setup: v0.41 mapeado (kdu prv30) + resident 0xFFE wd=600 + NESTED_PROBE=1,
  vgk RUNNING (SB on). Sistema estavel durante toda a captura.
- CAPTURA: vgk sonda RDMSR 0x4B564D00 (KVM para-virt MSR base, "KVM\0" LE)
  de vgk+0x2E26B7, ~0.6/s continuo. Nosso fallback = #GP(0) = comportamento
  bare metal. Primeiro check de VM-detection do vgk verificado EM VIVO.
- OPEN: como o SVM_EXIT_MSR e' entregue para MSR fora das faixas da MSRPM.
- Detalhe completo no vault: BYOVD-evidence-gaps.md (captura 2026-10-24).

## ADENDO 3 (2026-10-24) — root cause 0x1E: SEH morto em imagem mapeada

Dumps 102226-9109-01 e 102226-12984-01 (10/22 noite, ctx VALORANT): 0x1E
KMODE_EXCEPTION_NOT_HANDLED em nt!ProbeForWrite/AV com retorno em imagem
NAO-listada (nossa, mapeada). Mecanismo: imagem mapeada via kdu nao entra na
PsLoadedModuleList/inverted function table -> RtlLookupFunctionTable falha
-> SEH nao despacha NEM sob __try/__except -> qualquer fault vira BSOD.
Fix v0.42: caminhos de memoria do CE e proberead migrados p/ MmCopyVirtual
Memory / MmCopyMemory(PHYSICAL) (NTSTATUS, sem excecao). Regra dura
documentada na skill hv-stack: SEH proibido no caminho mapeado.
IFT registration REJEITADA (tradeoff stealth: IFT enumeravel por AC).
Validacao runtime: src/tests/scripts/validate-v042.ps1 (bench sem jogo).

### d1 (102226-9109-01): call indireto para pagina nao-mapeada (escopo parcial)
Cadeia ffffc60f`9dcbd5dc -> ffffc60f`9dcbeb8f (mesma imagem nao-listada, ~5KB
de distancia, alvo unmapped) — nao e' vgk (listado, outro range). Regime de
ontem (pre-v0.41): multiplos maps encadeados + image-notify ativo. Hipotese:
elo de cadeia de hook stale entre instancias de map. Mitigacao vigente:
hv-load.ps1 impede map duplo (checa canal antes), image-notify fora do
mapeado (v0.41). Se recurrir sob v0.42+: reabrir com dump full.
