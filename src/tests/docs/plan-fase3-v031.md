# Plano de Implementacao — Fase 3: Stealth Hypervisor (v0.31)

## Objetivo
Tornar o HvCore_v2 invisivel como *hypervisor* ao software convidado sem depender de assinatura Microsoft: remover assinaturas sinteticas de hypervisor em CPUID, manter MSRs criticos (TSC/APIC_BASE/EFER) consistentes, e evitar terminar em LAUNCH_FAIL para MSRs interceptados inesperados.

## Escopo v0.31 (focado, sem creep)
1. **CPUID shadow hardening**
   - Limpar ECX[31] (hypervisor-present bit) na leaf 1.
   - Retornar zeros para leaves sinteticas de hypervisor 0x40000000-0x4000FFFF.
   - **Nao** esconder o proprio SVM: CPUID.80000001.ECX[2] e leaf 0x8000000A permanecem nativos, pois oculta-los quebrou a inicializacao do Vanguard (vgk retorna erro 647 quando nao consegue habilitar SVM).
2. **MSR shadow hardening**
   - Manter intercepts existentes: `MSR_IA32_TSC`, `MSR_IA32_APIC_BASE`, `MSR_AMD_EFER`.
   - Preservar comportamento v0.30 para `MSR_AMD_EFER`: writes do guest sao aplicados ao shadow, inclusive setar/clear `EFER.SVME`.  Forcar SVME=0 no shadow fez o vgk falhar.
   - **Nao** adicionar intercepts para MSRs SVM (VM_CR, HSAVE_PA, SVM_KEY_MSR, SMM_CTL, SEV_STATUS, HWCR) nesta release: pass-through nativo e consistente com SVM exposto.
3. **Fallback pass-through seguro**
   - Se um MSR interceptado nao for stealth e nao tiver identity rule, executar a operacao nativa dentro de SEH.  Se #GP, injetar #UD no guest em vez de dar `LAUNCH_FAIL`/`KeBugCheckEx`.
   - Remove o risco de BSOD `0x48565231` por MSR inesperado (ex: MSR KVM 0x4B564D00).
4. **Instrucoes SVM**
   - Manter intercept de `VMRUN`/`VMMCALL` existente.  Nao adicionar intercepts para `VMLOAD`/`VMSAVE`/`STGI`/`CLGI`/`SKINIT` nesta release (sao raras e podem gerar inconsistencias com SVM exposto).
5. **CR4 shadow**
   - Nao interceptar CR4 em SVM: nao ha bit de hypervisor em CR4 no AMD.
6. **TSC offset consistency**
   - Manter TSC offset monotonico (clamp ja existente).
7. **Hardware consistency checks (testes)**
   - Teste usermode `t_cpuid_stealth.exe` valida: CPUID.1.ECX[31]=0, CPUID.40000000=zeros; SVM e SVM-revision leaf podem ser nao-zero.
   - Teste kernel `t_stealth_hypervisor.c` valida as mesmas leituras em kernel (afinidade CPU1).

## Checklist
- [x] 1. Auditar estado atual de CPUID/MSR intercepts e regras default.
- [x] 2. Implementar sanitizacao de CPUID: limpar hypervisor bit e vendor leaves.
- [x] 3. Reescrever `SvmHandleMsrShadow` com fallback pass-through nativo + SEH.
- [x] 4. Manter intercepts existentes (TSC/APIC_BASE/EFER) sem quebrar comportamento v0.30.
- [x] 5. Criar testes kernel + usermode de stealth.
- [x] 6. Build local + testes com bootkit — PASS (CPUID stealth validado).
- [x] 7. Instalar/verificar bootkit v0.31 e reboot.
- [x] 8. Executar testes pos-boot — PASS, sem BSOD.
- [x] 9. Reinstalar Vanguard manualmente e testar coexistencia.
  - Vanguard reinstalado; `vgk`/`vgc` iniciam no boot.
  - Com M+O Vanguard **habilitado**, ativar hypervisor causou BSOD `0x139 (P1=4)` apos ~30s.
  - Raiz: offsets hard-coded de notify routines do M+O (`0xCEC360` etc.) sao maiores que `ntoskrnl.exe` (10.8 MB) no Win10 19045; escrita fora do modulo corrompe kernel.
  - **Mitigacao v0.31.1**: M+O Vanguard removido do build (`/DMO_VANGUARD_ENABLE=1` removido, objetos nao linkados, chamadas protegidas por `#if defined`).
  - Com M+O desabilitado, hypervisor v0.31 fica estavel (testado >2 min, launch resident OK, `t_cpuid_stealth.exe` PASS).
- [x] 10. Commit, tag v0.31.1, push, release com binaries.

## Riscos e mitigacoes
- **BSOD ao alterar EFER VMCB state**: revertido; `State.Efer` mantem SVME=1 (host necessita para VMRUN).
- **MSR intercept aumentando overhead**: TSC/APIC_BASE/EFER ja estavam interceptados; fallback pass-through so entra se o MSR for interceptado, o que e raro.
- **TSC offset negativo grande**: ja clampado; manter invariante.
- **Deteccao via CR4**: nao esperado; nao interceptado.

## Notas
- Nao alterar perfil via IOCTL nesta fase; hardening e fixo no kernel.
- Manter caminho bootkit v0.30 como base; apenas atualizar driver + scripts.
- Toda alteracao commitada deve manter build OK e estado funcional.
