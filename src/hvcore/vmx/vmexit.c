// ============================================================================
// vmexit.c — dispatcher de VM-exits (roda em VMX root, na stack dedicada).
// PHASE: DETERMINISTIC HOT-PATH
// PROIBIDO aqui: alocação, MmMapIoSpace, waits, APIs pagináveis, SSE/FP,
// chamadas pagináveis, telemetria no hot path.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_hot_path.h"
#include "ept_shadow.h"
#include "timing_comp.h"
#include "tpm_mask.h"  // P5d TPM Identity Masking
#include "nested_vmx.h"  // P5d Nested Virtualization
#include "vmm_transparency.h"  // P5d VMM Transparency
#include "shadow_branch.h"       // P5d Hardening: Shadow Branch Control (LBR/PT)
#include "hv_gatekeeper.h"       // Task 7 Gatekeeper Module
#include "sprint5/hv_identity_masking.h"
#include "hardware_identity.h"   // Phase 3 Hardware Identity Engine

// Telemetry no hot path foi removido para atingir determinismo de ciclos.
// Se necessário, reative via macro HV_HOT_PATH_TELEMETRY=1 (não recomendado).
#define HV_HOT_PATH_TELEMETRY 0

// ---------------------------------------------------------------------------
// TSC do guest: offset dinâmico (M3 + P5d Timing Compensator) + clamp de monotonicidade.
// rdmsr TSC, rdtsc e rdtscp usam o MESMO offset (attestation detecta divergência).
// ---------------------------------------------------------------------------
static UINT64 HvGuestTsc(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    INT64  raw  = (INT64)__rdtsc() + tc->TscOffset;
    UINT64 cand = (UINT64)raw;
    UINT64 last = tc->LastGuestTsc;

    // Monotonicidade branchless.
    UINT64 mask = HV_BRANCHLESS_MASK(cand < last);
    UINT64 tsc  = HV_SELECT(mask, last, cand);

    tc->LastGuestTsc = tsc;
    return tsc;
}

static VOID HvAdvanceRip(VOID)
{
    UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
    UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
    HvVmWrite(VMCS_GUEST_RIP, rip + len);
}

// ---------------------------------------------------------------------------
// CPUID (reason 10): mascarar bit hypervisor e VMX; zerar faixa 0x400000xx
// Phase 3: Use Hardware Identity Engine for CPUID emulation
// ---------------------------------------------------------------------------
static VOID HvHandleCpuid(PGUEST_REGS regs, PVCPU vcpu)
{
    // Phase 3: Hardware Identity Engine CPUID emulation
    if (vcpu->IdentityEngineInitialized) {
        UINT32 leaf = (UINT32)regs->Rax;
        UINT32 subleaf = (UINT32)regs->Rcx;
        HVP_CPUID_REGS identityRegs;
        HVP_IDENTITY_STATUS identityStatus;

        __cpuidex((int*)&identityRegs, (int)leaf, (int)subleaf);
        identityStatus = HvpIdentityCpuid(&vcpu->IdentityEngine, leaf, subleaf, &identityRegs);
        
        if (identityStatus == HVP_IDENTITY_OK) {
            regs->Rax = identityRegs.Eax;
            regs->Rbx = identityRegs.Ebx;
            regs->Rcx = identityRegs.Ecx;
            regs->Rdx = identityRegs.Edx;
            HvAdvanceRip();
            return;
        }
        
        // NATIVE/FAIL_CLOSED: preserve the existing CPUID handler path.
        // Fall through to original handler
    }

    // VMM Transparency handles CPUID first
    if (g_VmmTransparencyInitialized) {
        VmmHandleCpuid(regs, &g_VmmTransparency);
        return;
    }

    int out[4];
    int leaf    = (int)regs->Rax;
    int subleaf = (int)regs->Rcx;

    if (leaf >= 0x40000000 && leaf <= 0x400000FF) {
        out[0] = out[1] = out[2] = out[3] = 0;   // remove interface HV
    } else {
        __cpuidex(out, leaf, subleaf);
        if (leaf == 1)
            out[2] &= ~(int)(CPUID_ECX_HYPERVISOR | CPUID_ECX_VMX);
    }
    regs->Rax = (UINT32)out[0];
    regs->Rbx = (UINT32)out[1];
    regs->Rcx = (UINT32)out[2];
    regs->Rdx = (UINT32)out[3];
    HvAdvanceRip();
}

// ---------------------------------------------------------------------------
// RDTSC/RDTSCP (reasons 16/51) — usa TimingCompensator
// ---------------------------------------------------------------------------
static VOID HvHandleRdtsc(PGUEST_REGS regs, PVCPU vcpu, BOOLEAN withAux)
{
    UINT64 t = HvGuestTsc(vcpu);
    regs->Rax = (UINT32)t;
    regs->Rdx = (UINT32)(t >> 32);
    if (withAux)
        regs->Rcx = (UINT32)__readmsr(MSR_IA32_TSC_AUX);
    HvAdvanceRip();
}

// ---------------------------------------------------------------------------
// RDMSR/WRMSR (reasons 31/32): TSC trapado pelo bitmap; resto passthrough
// Phase 3: Hardware Identity Engine MSR emulation
// ---------------------------------------------------------------------------
static VOID HvHandleRdmsr(PGUEST_REGS regs, PVCPU vcpu)
{
    // Phase 3: Hardware Identity Engine MSR emulation
    if (vcpu->IdentityEngineInitialized) {
        // TODO: Add MSR identity engine call when available
    }

    // VMM Transparency handles MSR first
    if (g_VmmTransparencyInitialized) {
        if (VmmHandleMsr(vcpu, regs, &g_VmmTransparency, FALSE)) {
            return;
        }
    }

    UINT64 value;
    if ((UINT32)regs->Rcx == MSR_IA32_TSC)
        value = HvGuestTsc(vcpu);
    else
        value = __readmsr((UINT32)regs->Rcx);
    regs->Rax = (UINT32)value;
    regs->Rdx = (UINT32)(value >> 32);
    HvAdvanceRip();
}

static VOID HvHandleWrmsr(PGUEST_REGS regs, PVCPU vcpu)
{
    // Phase 3: Hardware Identity Engine MSR emulation
    if (vcpu->IdentityEngineInitialized) {
        // TODO: Add MSR identity engine call when available
    }

    // VMM Transparency handles MSR first
    if (g_VmmTransparencyInitialized) {
        if (VmmHandleMsr(vcpu, regs, &g_VmmTransparency, TRUE)) {
            return;
        }
    }

    UINT64 value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
    if ((UINT32)regs->Rcx == MSR_IA32_TSC) {
        // Guest escreveu TSC: re-ancorar o offset via TimingCompensator
        HvTimingCompOnGuestWriteTsc(vcpu, value);
    } else {
        __writemsr((UINT32)regs->Rcx, value);
    }
    HvAdvanceRip();
}

// ---------------------------------------------------------------------------
// I/O Instruction Handler (reason 0x1A) - Keyboard interception for Gatekeeper
// ---------------------------------------------------------------------------
static ULONG HvHandleIoInstruction(PGUEST_REGS regs, PVCPU vcpu)
{
    UINT16 port = (UINT16)(HvVmRead(VMCS_EXIT_QUALIFICATION) >> 16);
    BOOLEAN isWrite = (HvVmRead(VMCS_EXIT_QUALIFICATION) & (1ULL << 3)) != 0;
    UINT32 width = (UINT32)((HvVmRead(VMCS_EXIT_QUALIFICATION) >> 4) & 0x3);

    // Only handle keyboard ports 0x60 and 0x64 for Gatekeeper input
    if (port == 0x60 || port == 0x64) {
        if (!isWrite && port == 0x60) {
            // IN from port 0x60 - keyboard data read
            UINT8 scanCode = (UINT8)__inbyte(0x60);

            // Process through Gatekeeper if active
            if (HicGatekeeperIsListening(vcpu)) {
                BOOLEAN triggerMatched = HicGatekeeperProcessInputByte(vcpu, scanCode);
                if (triggerMatched) {
                    KdPrint(("HIC Gatekeeper: Trigger sequence matched via I/O port 0x60\n"));
                }
            }

            // Return the scan code to guest
            regs->Rax = scanCode;
            regs->Rdx = 0;
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }

        // For writes to 0x60/0x64 or reads from 0x64, pass through
        if (isWrite) {
            if (port == 0x60) {
                __outbyte(0x60, (UINT8)regs->Rax);
            } else if (port == 0x64) {
                __outbyte(0x64, (UINT8)regs->Rax);
            }
        } else if (port == 0x64) {
            // IN from 0x64 - status port
            regs->Rax = __inbyte(0x64);
            regs->Rdx = 0;
        }
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }

    BOOLEAN handled = FALSE;
    if (g_PeripheralSpoofState.Initialized) {
        handled = HicPeripheralSpoofDispatch(vcpu, regs, EXIT_REASON_IO_INSTRUCTION, 0, port);
    }

    if (!handled) {
        // Default: execute the I/O instruction on host
        switch (width | ((UINT32)isWrite << 2)) {
        case 0: regs->Rax = __inbyte(port);  regs->Rdx = 0; break;          // read 8
        case 1: regs->Rax = __inword(port);  regs->Rdx = 0; break;          // read 16
        case 3: regs->Rax = __indword(port); regs->Rdx = 0; break;          // read 32
        case 4: __outbyte(port,  (UINT8)regs->Rax);  break;                 // write 8
        case 5: __outword(port,  (UINT16)regs->Rax); break;                 // write 16
        case 7: __outdword(port, (UINT32)regs->Rax); break;                 // write 32
        }
    }

    HvAdvanceRip();
    return HV_ACTION_RESUME;
}

// ---------------------------------------------------------------------------
// MTF (reason 37): Stage B não shadowa — apenas desarma (Stage C usa a fila)
// EPT Shadow: processa fila de restauração pendente
// ---------------------------------------------------------------------------
static VOID HvHandleMtf(PVCPU vcpu)
{
    if (!vcpu->MtfArmed)
        return;

    // Process EPT Shadow restore queue if present
    if (vcpu->EptShadowState) {
        EptShadowHandleMtf(vcpu);
    }

    HvVmWrite(VMCS_CTRL_PROC_BASED,
              HvVmRead(VMCS_CTRL_PROC_BASED) & ~(UINT64)CPU_BASED_MONITOR_TRAP_FLAG);
    vcpu->MtfArmed = FALSE;
    vcpu->RestoreCount = 0;
}

// ---------------------------------------------------------------------------
// Exceção/NMI (reason 0): reinjetar no guest com o error code correspondente.
// Bitmap é zero, então só chega aqui o que o hardware entrega sem controle.
// ---------------------------------------------------------------------------
static VOID HvHandleException(VOID)
{
    UINT64 info = HvVmRead(VMCS_EXIT_INTR_INFO);
    UINT32 info32 = (UINT32)info;
    UINT32 type = (info32 >> 8) & 7;

    if (type == INTR_TYPE_NMI) {
        // NMI: respeitar blocking-by-NMI — reinjetar com bit válido;
        // o hardware entrega quando a janela abrir (entry com blocking limpa).
        HvVmWrite(VMCS_CTRL_ENTRY_INTR_INFO, info32 | INTR_INFO_VALID);
        return;
    }
    if (type == INTR_TYPE_HW_EXCEPTION || type == INTR_TYPE_EXT_INT) {
        HvVmWrite(VMCS_CTRL_ENTRY_INTR_INFO, info32 | INTR_INFO_VALID);
        if (info32 & INTR_INFO_DELIVER_ERROR) {
            UINT64 err = HvVmRead(VMCS_EXIT_INTR_ERROR_CODE);
            HvVmWrite(VMCS_CTRL_ENTRY_EXCEPT_ERROR, err);
        }
    }
    // Outros tipos: ignorar (não deveriam ocorrer com bitmap zero)
}

// ---------------------------------------------------------------------------
// EPT violation/misconfig: Stage B mapeia tudo — chegar aqui = bug nosso.
// Fatal com GPA/qual como parâmetros (nunca loop silencioso).
// ---------------------------------------------------------------------------
static VOID HvFatalEpt(ULONG reason)
{
    UINT64 gpa  = HvVmRead(VMCS_GUEST_PHYSICAL_ADDRESS);
    UINT64 qual = HvVmRead(VMCS_EXIT_QUALIFICATION);
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0xE970, reason, gpa, qual);
}

static VOID HvFatalUnknown(ULONG reason)
{
    UINT64 qual = HvVmRead(VMCS_EXIT_QUALIFICATION);
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0x4858, reason, qual,
                 HvCurrentCpuIndex());
}

// ---------------------------------------------------------------------------
// EPT Violation Handler for Shadow Pages (P5d)
// ---------------------------------------------------------------------------
static ULONG HvHandleEptViolation(PGUEST_REGS regs, PVCPU vcpu)
{
    UINT64 gpa  = HvVmRead(VMCS_GUEST_PHYSICAL_ADDRESS);
    UINT64 qual = HvVmRead(VMCS_EXIT_QUALIFICATION);

    // P5d: VMM Transparency - handle VBS/HVCI EPT violations first (highest priority)
    if (g_VmmTransparencyInitialized && VmmHandleVbsEptViolation(vcpu, (PGUEST_REGS)0, gpa, qual, &g_VmmTransparency)) {
        return HV_ACTION_RESUME;
    }

    // First check TPM MMIO interception (higher priority for TPM-specific handling)
    UINT32 tpmValue = 0;
    if (TpmMaskHandleMmioRead(vcpu, regs, gpa, qual, &tpmValue)) {
        // TPM handled the read - inject value and advance RIP
        regs->Rax = tpmValue;
        UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
        UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
        HvVmWrite(VMCS_GUEST_RIP, rip + len);
        return HV_ACTION_RESUME;
    }

    // Check for TPM MMIO write
    if (TpmMaskHandleMmioWrite(vcpu, regs, gpa, qual, (UINT32)regs->Rax)) {
        // TPM handled the write - advance RIP
        UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
        UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
        HvVmWrite(VMCS_GUEST_RIP, rip + len);
        return HV_ACTION_RESUME;
    }

    // Tentar resolver via shadow page (EPT Shadow Manager)
    BOOLEAN handled = EptShadowHandleViolation(vcpu, regs, gpa, qual);
    if (handled) {
        // Instrução já foi avançada dentro do handler
        return HV_ACTION_RESUME;
    }

    // P5d: Nested EPT - check if L1 has a mapping we need to sync
    if (g_NestedVmxInitialized && NestedEptHandleEptViolation(vcpu, gpa, qual)) {
        return HV_ACTION_RESUME;
    }

    // Não é nossa região - fatal (fail-closed)
    HvFatalEpt(EXIT_REASON_EPT_VIOLATION);
    return HV_ACTION_RESUME; // unreachable
}

// ---------------------------------------------------------------------------
// EPT Misconfig Handler
// ---------------------------------------------------------------------------
static VOID HvHandleEptMisconfig(VOID)
{
    HvFatalEpt(EXIT_REASON_EPT_MISCONFIG);
}

// ---------------------------------------------------------------------------
// HvDispatchExit — chamado pelo stub asm com o frame de GPRs e o PVCPU.
// Retorna HV_ACTION_*; o stub faz VMRESUME ou o caminho de ejeção.
//
// HOT-PATH CRÍTICO: zero alocação, zero FP/SSE, zero telemetria, zero logs.
// As próximas funções são compiladas com optimizações desligadas para evitar
// vetorização e variação de ciclos introduzida pelo compilador.
// ---------------------------------------------------------------------------
HV_HOT_PATH_PRAGMA_BEGIN
ULONG HvDispatchExit(PGUEST_REGS regs, PVCPU vcpu)
{
    // Shadow Branch Control: Mask VM-Exit branch transition
    HvShadowBranchOnVmExit(vcpu);

    // Timing: entry timestamp
    HvTimingCompOnEntry(vcpu);

    ULONG action = HV_ACTION_RESUME;

    ULONG reason = (ULONG)(HvVmRead(VMCS_EXIT_REASON) & 0xFFFF);
    vcpu->ExitCounts[reason & 63]++;

    switch (reason) {
    case EXIT_REASON_CPUID: {
        HvHandleCpuid(regs, vcpu);
        break;
    }
    case EXIT_REASON_RDMSR:
        HvHandleRdmsr(regs, vcpu);
        break;
    case EXIT_REASON_WRMSR:
        HvHandleWrmsr(regs, vcpu);
        break;
    case EXIT_REASON_CR_ACCESS:
        // Phase 3: Hardware Identity Engine CR access emulation
        if (vcpu->IdentityEngineInitialized) {
            // TODO: Add CR access emulation when available
        }
        if (g_VmmTransparencyInitialized) {
            VmmHandleCrAccess(vcpu, regs, &g_VmmTransparency);
        }
        break;
    case EXIT_REASON_DR_ACCESS:
        // DR access - let it pass through for now
        break;
    case EXIT_REASON_RDTSC:         HvHandleRdtsc(regs, vcpu, FALSE); break;
    case EXIT_REASON_RDTSCP:        HvHandleRdtsc(regs, vcpu, TRUE);  break;
    case EXIT_REASON_VMCALL:
        // P5d: HIC Hypercall Interface
        if (g_HicHypercallInitialized) {
            action = HicHypercallDispatch(vcpu, regs);
        } else {
            // Original behavior: auto-ejection
            if (!vcpu->Launched)
                return HV_ACTION_RESUME;
            vcpu->Launched = FALSE;
            return HV_ACTION_EJECT;
        }
        break;
    case EXIT_REASON_IO_INSTRUCTION:
        action = HvHandleIoInstruction(regs, vcpu);
        break;
    case EXIT_REASON_MTF:           HvHandleMtf(vcpu);              break;
    case EXIT_REASON_EXCEPTION_NMI: HvHandleException();            break;
    case EXIT_REASON_EPT_VIOLATION:
        action = HvHandleEptViolation(regs, vcpu);
        break;
    case EXIT_REASON_EPT_MISCONFIG:
        HvHandleEptMisconfig();
        break;
    // P5d: Nested Virtualization - VMX instruction exits
    case EXIT_REASON_VMX_INSTR:     // VMPTRLD, VMREAD, VMWRITE, VMCLEAR, VMPTRST
    case EXIT_REASON_VMXON:
    case EXIT_REASON_VMLAUNCH:
    case EXIT_REASON_VMRESUME:
    case EXIT_REASON_VMXOFF: {
        UINT64 qual = HvVmRead(VMCS_EXIT_QUALIFICATION);
        UINT64 vmxInstr = qual & 0xFFFFFFFFULL; // Bits 31:0 = VMX instruction
        action = NestedVmxHandleVmInstruction(vcpu, regs, vmxInstr);
        break;
    }
    case EXIT_REASON_TRIPLE_FAULT:
    default:                        HvFatalUnknown(reason);         break;
    }

    if (action == HV_ACTION_RESUME) {
        // Shadow Branch Control: Mask VM-Entry branch transition
        HvShadowBranchOnVmEntry(vcpu);

        // Timing: exit timestamp and cost accumulation
        HvTimingCompOnExit(vcpu);
    }
    return action;
}
HV_HOT_PATH_PRAGMA_END
