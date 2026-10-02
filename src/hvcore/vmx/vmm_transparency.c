// ============================================================================
// vmm_transparency.c — P5d: VMM Transparency Module Implementation
// Complete virtualization transparency for VBS/HVCI bypass
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "ept_shadow.h"
#include "timing_comp.h"
#include "nested_vmx.h"
#include "vmm_transparency.h"
#include "security_emulation.h"
#include "hv_resilience.h"
#include "ghost_mode_engine.h"
#include "stealth_comm.h"

// ============================================================================
// Global State
// ============================================================================
static VMM_TRANSPARENCY_STATE g_VmmTransparency = {0};
static BOOLEAN g_VmmTransparencyInitialized = FALSE;

// ============================================================================
// Helper: Bare-metal CPUID values (cached at init)
// ============================================================================
static VOID VmmCacheBaremetalCpuid(VOID) {
    int out[4];
    
    // CPUID.1 - Features
    __cpuidex(out, CPUID_LEAF_FEATURES, 0);
    g_VmmTransparency.CpuidCache.Leaf1[0] = out[0];
    g_VmmTransparency.CpuidCache.Leaf1[1] = out[1];
    g_VmmTransparency.CpuidCache.Leaf1[2] = out[2];
    g_VmmTransparency.CpuidCache.Leaf1[3] = out[3];
    
    // CPUID.7.0 - Extended Features
    __cpuidex(out, 0x7, 0);
    g_VmmTransparency.CpuidCache.Leaf7_0[0] = out[0];
    g_VmmTransparency.CpuidCache.Leaf7_0[1] = out[1];
    g_VmmTransparency.CpuidCache.Leaf7_0[2] = out[2];
    g_VmmTransparency.CpuidCache.Leaf7_0[3] = out[3];
    
    // CPUID.7.1 - Extended Features subleaf 1
    __cpuidex(out, 0x7, 1);
    g_VmmTransparency.CpuidCache.Leaf7_1[0] = out[0];
    g_VmmTransparency.CpuidCache.Leaf7_1[1] = out[1];
    g_VmmTransparency.CpuidCache.Leaf7_1[2] = out[2];
    g_VmmTransparency.CpuidCache.Leaf7_1[3] = out[3];
    
    // CPUID.0xD.0 - XSAVE features
    __cpuidex(out, 0xD, 0);
    g_VmmTransparency.CpuidCache.LeafD_0[0] = out[0];
    g_VmmTransparency.CpuidCache.LeafD_0[1] = out[1];
    g_VmmTransparency.CpuidCache.LeafD_0[2] = out[2];
    g_VmmTransparency.CpuidCache.LeafD_0[3] = out[3];
    
    // Extended CPUID.80000001 - Extended Features
    __cpuidex(out, CPUID_LEAF_EXT_FEATURES, 0);
    g_VmmTransparency.CpuidCache.ExtLeaf1[0] = out[0];
    g_VmmTransparency.CpuidCache.ExtLeaf1[1] = out[1];
    g_VmmTransparency.CpuidCache.ExtLeaf1[2] = out[2];
    g_VmmTransparency.CpuidCache.ExtLeaf1[3] = out[3];
    
    // Extended CPUID.80000007 - TSC/Perf
    __cpuidex(out, 0x80000007, 0);
    g_VmmTransparency.CpuidCache.ExtLeaf7[0] = out[0];
    g_VmmTransparency.CpuidCache.ExtLeaf7[1] = out[1];
    g_VmmTransparency.CpuidCache.ExtLeaf7[2] = out[2];
    g_VmmTransparency.CpuidCache.ExtLeaf7[3] = out[3];
    
    // Extended CPUID.80000008 - Address Size/Physical
    __cpuidex(out, 0x80000008, 0);
    g_VmmTransparency.CpuidCache.ExtLeaf8[0] = out[0];
    g_VmmTransparency.CpuidCache.ExtLeaf8[1] = out[1];
    g_VmmTransparency.CpuidCache.ExtLeaf8[2] = out[2];
    g_VmmTransparency.CpuidCache.ExtLeaf8[3] = out[3];
    
    g_VmmTransparency.CpuidCache.Cached = TRUE;
}

// ============================================================================
// Initialize VMM Transparency
// ============================================================================
NTSTATUS VmmTransparencyInit(PVMM_TRANSPARENCY_STATE state, PEPT_STATE ept) {
    if (!state || !ept) return STATUS_INVALID_PARAMETER;
    if (g_VmmTransparencyInitialized) return STATUS_SUCCESS;
    
    RtlZeroMemory(state, sizeof(VMM_TRANSPARENCY_STATE));
    
    // Cache bare-metal CPUID values
    VmmCacheBaremetalCpuid();
    
    // Initialize FEATURE_CONTROL emulation
    // Read actual hardware value as baseline
    UINT64 realFeatureControl = __readmsr(MSR_IA32_FEATURE_CONTROL);
    state->FeatureControlValue = realFeatureControl;
    state->FeatureControlLocked = (realFeatureControl & FEATURE_CONTROL_LOCK) != 0;
    
    // Ensure VMX is enabled in emulated value
    state->FeatureControlValue |= FEATURE_CONTROL_VMXON_OUTSIDE_SMX;
    state->FeatureControlValue |= FEATURE_CONTROL_LOCK;
    
    // Capture real CR/EFER state
    state->GuestCr0 = __readcr0();
    state->GuestCr4 = __readcr4();
    state->GuestEfer = __readmsr(MSR_IA32_EFER);
    
    // Create shadow EPT for VBS/HVCI code integrity bypass
    // This EPT will map guest code pages to our shadow pages containing
    // the original signed Windows code, while our patches remain hidden
    state->ShadowEpt = EptBuildIdentity();
    if (!state->ShadowEpt) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    g_VmmTransparencyInitialized = TRUE;
    KdPrint(("VMM Transparency: Initialized (FeatureControl=0x%llX, CR4=0x%llX, EFER=0x%llX)\n",
             state->FeatureControlValue, state->GuestCr4, state->GuestEfer));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Per-vCPU Initialization
// ============================================================================
NTSTATUS VmmTransparencyVcpuInit(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state) {
    if (!vcpu || !state) return STATUS_INVALID_PARAMETER;
    
    // Setup VMCS CR read shadows for CR0/CR4
    // This makes CR reads return our shadowed values
    HvVmWrite(VMCS_CTRL_CR0_GUEST_HOST_MASK, 0);  // No trap on CR0
    HvVmWrite(VMCS_CTRL_CR4_GUEST_HOST_MASK, CR4_VMXE);  // Trap CR4.VMXE changes
    HvVmWrite(VMCS_CTRL_CR0_READ_SHADOW, state->GuestCr0);
    HvVmWrite(VMCS_CTRL_CR4_READ_SHADOW, state->GuestCr4 | CR4_VMXE);  // Always show VMXE=1
    
    // Setup EFER shadowing
    HvVmWrite(VMCS_GUEST_EFER, state->GuestEfer);
    HvVmWrite(VMCS_HOST_EFER, state->GuestEfer);
    
    // Initialize VMCS Shadowing if supported
    if (g_NestedVmxConfig.VmcsShadowingEnabled) {
        VmmInitVmcsShadowing(vcpu, state);
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// CPUID Handler - Emulated bare-metal values with Security Emulation + Resilience + Ghost-Mode
// ============================================================================
VOID VmmHandleCpuid(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state) {
    UINT32 leaf = (UINT32)regs->Rax;
    UINT32 subleaf = (UINT32)regs->Rcx;
    UINT64 tscStart = __rdtsc();
    int out[4] = {0};

    state->CpuidIntercepts++;

    // Ghost-Mode: Record VMExit for stealth telemetry
    GhostModeOnVmExit(vcpu, EXIT_REASON_CPUID, __rdtsc() - tscStart);

    // First, check if Security Emulation wants to handle this CPUID
    if (SecurityEmulationHandleCpuid(vcpu, regs)) {
        // Record latency
        if (g_ResilienceState.TimingSmoothingEnabled) {
            HvResilienceRecordVmExitLatency(vcpu, 10, __rdtsc() - tscStart);
        }
        return; // Security emulation handled it
    }
        return; // Security emulation handled it
    }

    // Hypervisor interface range (0x40000000-0x400000FF) - ZERO OUT
    if (leaf >= CPUID_LEAF_HV_MIN && leaf <= CPUID_LEAF_HV_MAX) {
        out[0] = out[1] = out[2] = out[3] = 0;
    }
    // Standard leaves - use cached bare-metal values with masking
    else {
        switch (leaf) {
        case CPUID_LEAF_VENDOR:  // 0x0
            out[0] = state->CpuidCache.Leaf1[0];  // Max basic leaf
            out[1] = state->CpuidCache.Leaf1[1];  // Vendor "Genu"
            out[2] = state->CpuidCache.Leaf1[3];  // Vendor "ineI"
            out[3] = state->CpuidCache.Leaf1[2];  // Vendor "ntel"
            break;
            
        case CPUID_LEAF_FEATURES:  // 0x1
            out[0] = state->CpuidCache.Leaf1[0];
            out[1] = state->CpuidCache.Leaf1[1];
            // Mask hypervisor bit, keep VMX bit visible
            out[2] = state->CpuidCache.Leaf1[2] & ~CPUID_ECX_HYPERVISOR;
            out[3] = state->CpuidCache.Leaf1[3];
            break;
            
        case 0x7:  // Extended features
            if (subleaf == 0) {
                out[0] = state->CpuidCache.Leaf7_0[0];
                out[1] = state->CpuidCache.Leaf7_0[1];
                out[2] = state->CpuidCache.Leaf7_0[2];
                out[3] = state->CpuidCache.Leaf7_0[3];
            } else if (subleaf == 1) {
                out[0] = state->CpuidCache.Leaf7_1[0];
                out[1] = state->CpuidCache.Leaf7_1[1];
                out[2] = state->CpuidCache.Leaf7_1[2];
                out[3] = state->CpuidCache.Leaf7_1[3];
            } else {
                out[0] = out[1] = out[2] = out[3] = 0;
            }
            break;
            
        case 0xD:  // XSAVE features
            if (subleaf == 0) {
                out[0] = state->CpuidCache.LeafD_0[0];
                out[1] = state->CpuidCache.LeafD_0[1];
                out[2] = state->CpuidCache.LeafD_0[2];
                out[3] = state->CpuidCache.LeafD_0[3];
            } else {
                out[0] = out[1] = out[2] = out[3] = 0;
            }
            break;
            
        case CPUID_LEAF_EXT_FEATURES:  // 0x80000001
            out[0] = state->CpuidCache.ExtLeaf1[0];
            out[1] = state->CpuidCache.ExtLeaf1[1];
            out[2] = state->CpuidCache.ExtLeaf1[2];
            out[3] = state->CpuidCache.ExtLeaf1[3];
            break;
            
        case 0x80000007:  // TSC/Perf
            out[0] = state->CpuidCache.ExtLeaf7[0];
            out[1] = state->CpuidCache.ExtLeaf7[1];
            out[2] = state->CpuidCache.ExtLeaf7[2];
            out[3] = state->CpuidCache.ExtLeaf7[3];
            break;
            
        case 0x80000008:  // Address sizes
            out[0] = state->CpuidCache.ExtLeaf8[0];
            out[1] = state->CpuidCache.ExtLeaf8[1];
            out[2] = state->CpuidCache.ExtLeaf8[2];
            out[3] = state->CpuidCache.ExtLeaf8[3];
            break;
            
        default:
            // Execute natively for unhandled leaves
            __cpuidex(out, leaf, subleaf);
            break;
        }
    }
    
    regs->Rax = (UINT32)out[0];
    regs->Rbx = (UINT32)out[1];
    regs->Rcx = (UINT32)out[2];
    regs->Rdx = (UINT32)out[3];
    HvAdvanceRip();
    
    // Record latency for resilience
    if (g_ResilienceState.TimingSmoothingEnabled) {
        HvResilienceRecordVmExitLatency(vcpu, 10, __rdtsc() - tscStart);
    }
}

// ============================================================================
// MSR Handler - FEATURE_CONTROL and TSC emulation with Security Emulation + Resilience + Ghost-Mode
// ============================================================================
BOOLEAN VmmHandleMsr(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state, BOOLEAN isWrite) {
    UINT32 msr = (UINT32)regs->Rcx;
    UINT64 value;
    UINT64 tscStart = __rdtsc();

    state->MsrIntercepts++;

    // Ghost-Mode: Record VMExit for stealth telemetry
    GhostModeOnVmExit(vcpu, isWrite ? EXIT_REASON_MSR_WRITE : EXIT_REASON_MSR_READ, __rdtsc() - tscStart);

    // First, check if Security Emulation wants to handle this MSR
    if (SecurityEmulationHandleMsr(vcpu, regs, isWrite)) {
        // Record latency
        if (g_ResilienceState.TimingSmoothingEnabled) {
            HvResilienceRecordVmExitLatency(vcpu, isWrite ? 32 : 31, __rdtsc() - tscStart);
        }
        return TRUE; // Security emulation handled it
    }

    if (isWrite) {
        value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
        
        switch (msr) {
        case MSR_IA32_FEATURE_CONTROL:
            // Only allow setting if not locked yet
            if (state->FeatureControlLocked) {
                // Ignore write, keep our emulated value
                KdPrint(("VMM Trans: Ignored FEATURE_CONTROL write (locked)\n"));
            } else {
                state->FeatureControlValue = value;
                state->FeatureControlLocked = (value & FEATURE_CONTROL_LOCK) != 0;
                // Always ensure VMX is enabled
                state->FeatureControlValue |= FEATURE_CONTROL_VMXON_OUTSIDE_SMX;
                if (state->FeatureControlLocked) {
                    state->FeatureControlValue |= FEATURE_CONTROL_LOCK;
                }
                KdPrint(("VMM Trans: FEATURE_CONTROL written: 0x%llX\n", value));
            }
            break;
            
        case MSR_IA32_TSC:
            // Guest wrote TSC - use timing compensator
            HvTimingCompOnGuestWriteTsc(vcpu, value);
            break;
            
        case MSR_IA32_EFER:
            // Update our shadow EFER
            state->GuestEfer = value;
            HvVmWrite(VMCS_GUEST_EFER, value);
            break;
            
        case MSR_IA32_PAT:
            // Allow PAT writes (needed for memory type changes)
            __writemsr(msr, value);
            break;
            
        default:
            // Passthrough for other MSRs
            __writemsr(msr, value);
            break;
        }
    } else {
        // Read MSR
        switch (msr) {
        case MSR_IA32_FEATURE_CONTROL:
            // Return our emulated value
            value = state->FeatureControlValue;
            break;
            
        case MSR_IA32_TSC:
            // Return virtualized TSC
            value = HvTimingCompGuestTscWithJitter(vcpu);
            break;
            
        case MSR_IA32_EFER:
            // Return shadowed EFER
            value = state->GuestEfer;
            break;
            
        case MSR_IA32_VMX_BASIC:
        case MSR_IA32_VMX_PINBASED_CTLS:
        case MSR_IA32_VMX_PROCBASED_CTLS:
        case MSR_IA32_VMX_EXIT_CTLS:
        case MSR_IA32_VMX_ENTRY_CTLS:
        case MSR_IA32_VMX_MISC:
        case MSR_IA32_VMX_EPT_VPID_CAP:
        case MSR_IA32_VMX_PROCBASED_CTLS2:
        case MSR_IA32_VMX_TRUE_PINBASED:
        case MSR_IA32_VMX_TRUE_PROCBASED:
        case MSR_IA32_VMX_TRUE_EXIT:
        case MSR_IA32_VMX_TRUE_ENTRY:
            // Return real VMX capability MSRs
            value = __readmsr(msr);
            break;
            
        default:
            // Passthrough
            value = __readmsr(msr);
            break;
        }
        
        regs->Rax = (UINT32)value;
        regs->Rdx = (UINT32)(value >> 32);
    }
    
    HvAdvanceRip();
    
    // Record latency for resilience
    if (g_ResilienceState.TimingSmoothingEnabled) {
        HvResilienceRecordVmExitLatency(vcpu, isWrite ? 32 : 31, __rdtsc() - tscStart);
    }
    return TRUE;
}

// ============================================================================
// CR Access Handler - Shadow CR0/CR4 reads with Ghost-Mode
// ============================================================================
BOOLEAN VmmHandleCrAccess(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state) {
    state->CrAccessIntercepts++;
    
    // Ghost-Mode: Record VMExit for stealth telemetry
    GhostModeOnVmExit(vcpu, EXIT_REASON_CR_ACCESS, 0);

    // VMCS read shadows handle most CR0/CR4 reads transparently
    // We only need to handle writes that change VMXE bit

    // For CR4 writes: ensure VMXE bit is always visible as 1 to guest
    UINT64 cr4 = __readcr4();
    if ((cr4 & CR4_VMXE) == 0) {
        // Host doesn't have VMXE but guest should see it as 1
        HvVmWrite(VMCS_CTRL_CR4_READ_SHADOW, state->GuestCr4 | CR4_VMXE);
    }

    return TRUE;
}

// ============================================================================
// VBS/HVCI EPT Violation Handler
// ============================================================================
BOOLEAN VmmHandleVbsEptViolation(PVCPU vcpu, UINT64 gpa, UINT64 qual, PVMM_TRANSPARENCY_STATE state) {
    state->VbsIntercepts++;

    // Ghost-Mode: Check for memory scanning detection
    GhostModeOnMemoryScanDetected(vcpu, gpa);

    // Check if this is a VBS/HVCI code integrity check
    // HVCI validates kernel code pages by reading them
    // We must return the ORIGINAL signed code, not our patches


    if (EptShadowHandleViolation(vcpu, (PGUEST_REGS)0, gpa, qual)) {
        return TRUE;
    }

    // Check if this is in our VBS shadow EPT region
    if (state->ShadowEpt && state->VbsEnabled) {
        UINT64* shadowPte = EptGetPte(state->ShadowEpt, gpa & ~0xFFFULL);
        if (shadowPte && (*shadowPte & 1)) {
            // This page is mapped in our shadow EPT
            // Return the original code page via shadow
            PVMX_VCPU p = VMX_PRIV(vcpu);
            UINT64* l0Pte = EptGetPte(p->Ept, gpa & ~0xFFFULL);
            if (l0Pte) {
                *l0Pte = *shadowPte;
                EptInvalidate(p->Eptp);
                return TRUE;
            }
        }
    }

    // Apply HVCI emulation to EPT (P5d: Security Emulation)
    // This masks page permissions to be consistent with HVCI expectations
    PVMX_VCPU p = VMX_PRIV(vcpu);
    UINT64* l0Pte = EptGetPte(p->Ept, gpa & ~0xFFFULL);
    if (l0Pte) {
        SecurityEmulationApplyHvciToEpt(vcpu, gpa, l0Pte);

        // Also apply Resilience memory stealth (Anti-Memory Scanning)
        if (g_ResilienceState.MemoryStealthEnabled) {
            HvResilienceHandleEptViolation(vcpu, gpa, qual, l0Pte);
        }
    }

    // Not a VBS integrity check - let normal EPT handler deal with it
    return FALSE;
}

// ============================================================================
// VMCS Shadowing Operations
// ============================================================================
BOOLEAN VmmInitVmcsShadowing(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state) {
    // Allocate Shadow VMCS region (vmcs12) for L1
    UINT64 vmcsPa = 0;
    PVOID vmcsVa = HvHalAllocPage(&vmcsPa, HV_TAG_NPT);
    if (!vmcsVa) return FALSE;
    
    RtlZeroMemory(vmcsVa, PAGE_SIZE);
    
    // Write VMCS revision ID
    UINT64 vmcsRevision = __readmsr(MSR_IA32_VMX_BASIC) & 0x7FFFFFFF;
    *(UINT32*)vmcsVa = (UINT32)vmcsRevision;
    
    state->ShadowVmcsPa = vmcsPa;
    state->VmcsShadowingActive = TRUE;
    
    // Enable VMCS Shadowing in VMCS01 (our VMCS for L1)
    UINT32 procCtls2 = (UINT32)HvVmRead(VMCS_CTRL_SECONDARY_PROC);
    procCtls2 |= (1ULL << 14);  // VMCS Shadowing
    HvVmWrite(VMCS_CTRL_SECONDARY_PROC, procCtls2);
    
    // Set VMCS Shadowing address
    HvVmWrite(0x00002034, vmcsPa);  // VMCS_SHADOWING_ADDRESS
    
    KdPrint(("VMM Trans: VMCS Shadowing enabled for vCPU %u (ShadowVMCS=0x%llX)\n",
             HvCurrentCpuIndex(), vmcsPa));
    
    return TRUE;
}

VOID VmmSyncVmcs12ToVmcs02(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state) {
    if (!state->VmcsShadowingActive) return;
    
    // When L1 executes VMLAUNCH/VMRESUME, we need to merge
    // vmcs12 (L1's VMCS for L2) with our vmcs01 to create vmcs02
    // This is handled by the nested VMX logic
}

VOID VmmSyncVmcs02ToVmcs12(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state) {
    if (!state->VmcsShadowingActive) return;
    
    // After L2 VM-exit, sync relevant fields back to vmcs12
    // so L1 sees correct state
}

// ============================================================================
// Cleanup
// ============================================================================
VOID VmmTransparencyCleanup(PVMM_TRANSPARENCY_STATE state) {
    if (!g_VmmTransparencyInitialized) return;
    
    if (state->ShadowEpt) {
        EptDestroy(state->ShadowEpt);
        state->ShadowEpt = NULL;
    }
    
    g_VmmTransparencyInitialized = FALSE;
    KdPrint(("VMM Transparency: Cleaned up\n"));
}

// ============================================================================
// Statistics/Debug
// ============================================================================
VOID VmmTransparencyDumpState(PVMM_TRANSPARENCY_STATE state) {
    KdPrint(("=== VMM Transparency State ===\n"));
    KdPrint(("  Initialized: %s\n", g_VmmTransparencyInitialized ? "YES" : "NO"));
    KdPrint(("  VBS Enabled: %s\n", state->VbsEnabled ? "YES" : "NO"));
    KdPrint(("  HVCI Enabled: %s\n", state->HvciEnabled ? "YES" : "NO"));
    KdPrint(("  VMCS Shadowing: %s\n", state->VmcsShadowingActive ? "YES" : "NO"));
    KdPrint(("  FeatureControl: 0x%llX (Locked: %s)\n", 
             state->FeatureControlValue, state->FeatureControlLocked ? "YES" : "NO"));
    KdPrint(("  Guest CR4: 0x%llX, EFER: 0x%llX\n", state->GuestCr4, state->GuestEfer));
    KdPrint(("  Intercepts - CPUID: %llu, MSR: %llu, CR: %llu, VBS: %llu\n",
             state->CpuidIntercepts, state->MsrIntercepts,
             state->CrAccessIntercepts, state->VbsIntercepts));
}

// ============================================================================
// P5d Hardening: Zero-Trace Memory & Cache-Line Alignment
// ============================================================================

// Cache-line aligned VCPU structure extension
typedef struct _VCPU_ALIGNED_EXT {
    // Cache-line aligned critical structures (64-byte aligned)
    UINT64  VmExitCount        __declspec(align(64));
    UINT64  VmEntryCount       __declspec(align(64));
    INT64   TscOffset          __declspec(align(64));
    UINT64  LastGuestTsc       __declspec(align(64));
    
    // EPT state - accessed on every EPT violation
    PEPT_STATE Ept             __declspec(align(64));
    UINT64   Eptp              __declspec(align(64));
    
    // Timing compensator
    TIMING_COMPENSATOR TimingComp __declspec(align(64));
    
    // VMM Transparency state
    PVMM_TRANSPARENCY_STATE VmmState __declspec(align(64));
    
} VCPU_ALIGNED_EXT, *PVCPU_ALIGNED_EXT;

// Memory scrubbing for zero-trace
VOID HvZeroTraceMemory(PVOID address, SIZE_T size)
{
    if (!address || size == 0) return;
    
    // Use volatile to prevent compiler optimization
    volatile UINT8* ptr = (volatile UINT8*)address;
    for (SIZE_T i = 0; i < size; i++) {
        ptr[i] = 0;
    }
    
    // Memory barrier to ensure writes complete
    _mm_mfence();
}

// Scrub initialization-only structures after setup
VOID HvScrubInitializationMemory(PVCPU vcpu)
{
    if (!vcpu) return;
    
    PVMX_VCPU vmx = VMX_PRIV(vcpu);
    if (!vmx) return;
    
    // Scrub MSR bitmap areas after VMCS setup (no longer needed at runtime)
    if (vmx->MsrBitmap) {
        // Keep the bitmap but zero the non-critical areas
        // The bitmap itself must stay for MSR intercepts
    }
    
    // Scrub temporary build structures
    // ... additional scrubbing as needed
    
    _mm_mfence();
}

// Stealth-mode shutdown: Anti-forensics cleanup
VOID HvStealthModeShutdown(VOID)
{
    KdPrint(("HvCore: STEALTH MODE SHUTDOWN INITIATED\n"));
    
    // 1. Disable all vCPUs - stop accepting new exits
    InterlockedExchange(&g_Hv.State, HvStateStopping);
    
    // 2. Broadcast IPI to all CPUs for synchronized cleanup
    KeIpiGenericCall(HvStealthShutdownWorker, 0);
    
    // 3. Wait for all guests to eject
    while (InterlockedCompareExchange(&g_Hv.GuestCount, 0, 0) > 0) {
        __pause();
    }
    
    // 4. Clean up VMM Transparency
    if (g_VmmTransparencyInitialized) {
        VmmTransparencyCleanup(&g_VmmTransparency);
    }
    
    // 5. Clean up Timing Compensator state
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            PTIMING_COMPENSATOR tc = &g_Hv.Vcpus[i]->TimingComp;
            HvZeroTraceMemory(&tc->JitterSeed, sizeof(tc->JitterSeed));
            HvZeroTraceMemory(&tc->JitterBaseLatency, sizeof(tc->JitterBaseLatency));
            HvZeroTraceMemory(&tc->JitterStdDev, sizeof(tc->JitterStdDev));
        }
    }
    
    // 6. Clean up Stress Test Framework
    HvStressTestCleanup();
    
    // 7. VMXOFF on all CPUs
    KeIpiGenericCall(HvVmOffWorker, 0);
    
    // 8. Clear CR4.VMXE
    KeIpiGenericCall(HvClearVmxBitWorker, 0);
    
    // 9. Zero out all VCPU structures
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i]) {
            HvZeroTraceMemory(g_Hv.Vcpus[i], sizeof(VCPU));
            HvFreeVcpu(g_Hv.Vcpus[i]);
            g_Hv.Vcpus[i] = NULL;
        }
    }
    
    // 10. Zero out global state
    HvZeroTraceMemory(&g_Hv, sizeof(HV_GLOBAL));
    
    // 11. Write fail-closed log asynchronously (non-blocking)
    // This is done by HwDiagEnterFailClosed which uses its own buffer
    
    KdPrint(("HvCore: STEALTH MODE SHUTDOWN COMPLETE\n"));
}

// Worker functions for IPI broadcast
VOID HvStealthShutdownWorker(ULONG_PTR context)
{
    UNREFERENCED_PARAMETER(context);
    
    // Eject current guest if any
    if (HvAsmEject(HvGetCurrentVcpu())) {
        InterlockedDecrement(&g_Hv.GuestCount);
    }
}

VOID HvVmOffWorker(ULONG_PTR context)
{
    UNREFERENCED_PARAMETER(context);
    __vmx_off();
}

VOID HvClearVmxBitWorker(ULONG_PTR context)
{
    UNREFERENCED_PARAMETER(context);
    UINT64 cr4 = __readcr4();
    cr4 &= ~CR4_VMXE;
    __writecr4(cr4);
}

PVCPU HvGetCurrentVcpu(VOID)
{
    ULONG idx = HvCurrentCpuIndex();
    if (idx < HV_MAX_CPUS) {
        return g_Hv.Vcpus[idx];
    }
    return NULL;
}

#endif // VMM_TRANSPARENCY_C