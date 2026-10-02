// ============================================================================
// hv_interceptor.c — Hardware Interception & Timing Smoothing Engine
// MSR interception, TSC offset/scaling, coherence validation (Fail-Closed)
// Hardware Profile Integration: Shadow MSR injection from HIC_HARDWARE_PROFILE
// ============================================================================
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"
#include "timing_comp.h"
#include "vmm_transparency.h"
#include "hw_self_diagnostic.h"

// ============================================================================
// MSR Definitions (Intel SDM Vol 4)
// ============================================================================
#define MSR_IA32_TSC                  0x00000010
#define MSR_IA32_EFER                 0xC0000080
#define MSR_IA32_FEATURE_CONTROL      0x0000003A
#define MSR_IA32_TSC_AUX              0x00000C03
#define MSR_IA32_TSC_DEADLINE         0x000006E0
#define MSR_IA32_TSC_ADJUST           0x0000003B
#define MSR_IA32_APIC_BASE            0x0000001B
#define MSR_IA32_PERF_GLOBAL_CTRL     0x0000038F
#define MSR_IA32_DEBUGCTL             0x000001D9
#define MSR_IA32_MISC_ENABLE          0x000001A0
#define MSR_IA32_PLATFORM_ID          0x00000017
#define MSR_IA32_BIOS_SIGN_ID         0x0000008B

// AMD-specific MSRs
#define MSR_AMD_HWCR                  0xC0010015
#define MSR_AMD_L2TSC                 0xC0000082

// ============================================================================
// EFER / FEATURE_CONTROL Bit Definitions
// ============================================================================
#define EFER_SCE                   (1ULL << 0)
#define EFER_LME                   (1ULL << 8)
#define EFER_LMA                   (1ULL << 10)
#define EFER_NXE                   (1ULL << 11)
#define EFER_SVME                  (1ULL << 12)
#define EFER_LMSLE                 (1ULL << 13)
#define EFER_FFXSR                 (1ULL << 14)
#define EFER_TCE                   (1ULL << 15)

#define FEATURE_CONTROL_LOCK       (1ULL << 0)
#define FEATURE_CONTROL_VMXON_SMX  (1ULL << 1)
#define FEATURE_CONTROL_VMXON_OUTSIDE_SMX (1ULL << 2)
#define FEATURE_CONTROL_SGX        (1ULL << 18)
#define FEATURE_CONTROL_LMCE       (1ULL << 20)

// ============================================================================
// VMX Exit Reasons (subset)
// ============================================================================
#ifndef VMX_EXIT_MSR_READ
#define VMX_EXIT_MSR_READ           0x1F
#define VMX_EXIT_MSR_WRITE          0x20
#endif

// ============================================================================
// Interceptor Configuration
// ============================================================================
typedef struct _HIC_INTERCEPTOR_CONFIG {
    BOOLEAN EnableMsrInterception;        // Enable RDMSR/WRMSR handlers
    BOOLEAN EnableTscSmoothing;           // Enable TSC offset/scaling
    BOOLEAN EnableCoherenceValidation;    // Enable consistency checks
    BOOLEAN EnableFailClosed;             // Trigger fail-closed on violation
    BOOLEAN EnableTimingCoherence;        // NEW: Validate timing matches era

    // Timing Smoothing Parameters
    UINT64  TscOffsetBase;                // Base TSC offset (cycles)
    UINT64  TscOffsetJitter;              // Max jitter (cycles)
    UINT32  TscScaleNumerator;            // TSC scaling numerator (default 1000)
    UINT32  TscScaleDenominator;          // TSC scaling denominator (default 1000)

    // VM-Exit Latency Compensation
    UINT64  VmExitLatencyCycles;          // Measured VM-exit cost
    UINT64  VmExitLatencyVariance;        // Variance for jitter

    // Coherence Validation
    UINT32  ValidationInterval;           // Check every N intercepts
    UINT32  MaxValidationFailures;        // Before fail-closed
} HIC_INTERCEPTOR_CONFIG, *PHIC_INTERCEPTOR_CONFIG;

// ============================================================================
// Per-vCPU Interceptor State
// ============================================================================
typedef struct _HIC_VCPU_INTERCEPTOR_STATE {
    // TSC Emulation
    UINT64  GuestTscOffset;               // Current TSC_OFFSET (VMCS)
    UINT64  HostTscAtLastSync;            // Host TSC at last sync
    UINT64  GuestTscAtLastSync;           // Guest TSC at last sync
    UINT64  AccumulatedTscDrift;          // Drift compensation
    UINT32  TscScaleNumerator;            // Per-vCPU scaling
    UINT32  TscScaleDenominator;          // Per-vCPU scaling

    // MSR Shadow Values (populated from HIC_HARDWARE_PROFILE)
    UINT64  ShadowEfer;                   // Shadow IA32_EFER
    UINT64  ShadowFeatureControl;         // Shadow IA32_FEATURE_CONTROL
    UINT64  ShadowTscAux;                 // Shadow IA32_TSC_AUX
    UINT64  ShadowApicBase;               // Shadow IA32_APIC_BASE
    UINT64  ShadowPlatformId;             // Shadow IA32_PLATFORM_ID
    UINT64  ShadowBiosSignId;             // Shadow IA32_BIOS_SIGN_ID

    // Timing Coherence (Level 2 Validation)
    UINT64  LastVmExitStartTsc;           // TSC at VM-exit entry
    UINT64  LastVmExitEndTsc;             // TSC at VM-exit return
    UINT64  AvgVmExitLatencyCycles;       // Running average
    UINT64  MinVmExitLatencyCycles;       // Minimum observed
    UINT64  MaxVmExitLatencyCycles;       // Maximum observed
    UINT32  VmExitSampleCount;            // Samples for average

    // Interception Statistics
    UINT64  RdmsrIntercepts;
    UINT64  WrmsrIntercepts;
    UINT64  TscReadIntercepts;
    UINT64  TscWriteIntercepts;
    UINT64  CoherenceViolations;
    UINT64  FailClosedTriggers;
    UINT64  TimingViolations;

    // Validation State
    UINT32  InterceptsSinceValidation;
    UINT32  ValidationFailureCount;

    // Configuration
    HIC_INTERCEPTOR_CONFIG Config;

} HIC_VCPU_INTERCEPTOR_STATE, *PHIC_VCPU_INTERCEPTOR_STATE;

// ============================================================================
// Global Interceptor State
// ============================================================================
static HIC_INTERCEPTOR_CONFIG g_GlobalInterceptorConfig = {0};
static BOOLEAN g_InterceptorGlobalInitialized = FALSE;

// ============================================================================
// Default Configuration (Era-agnostic defaults)
// ============================================================================
static CONST HIC_INTERCEPTOR_CONFIG g_DefaultInterceptorConfig = {
    .EnableMsrInterception      = TRUE,
    .EnableTscSmoothing         = TRUE,
    .EnableCoherenceValidation  = TRUE,
    .EnableFailClosed           = TRUE,
    .EnableTimingCoherence      = TRUE,         // NEW: timing-aware validation
    .TscOffsetBase              = 0,
    .TscOffsetJitter            = 1000,
    .TscScaleNumerator          = 1000,
    .TscScaleDenominator        = 1000,
    .VmExitLatencyCycles        = 5000,
    .VmExitLatencyVariance      = 2000,
    .ValidationInterval         = 1000,
    .MaxValidationFailures      = 3
};

// ============================================================================
// Era-Specific Timing Profiles (Expected VM-exit latency ranges)
// ============================================================================
typedef struct _HIC_ERA_TIMING_PROFILE {
    UINT64  ExpectedVmExitMinCycles;      // Min expected latency for era
    UINT64  ExpectedVmExitMaxCycles;      // Max expected latency for era
    UINT64  ExpectedVmExitAvgCycles;      // Average expected latency
    UINT32  ExpectedTscFrequencyMHz;      // Expected TSC frequency
    UINT32  ExpectedTscInvariant;         // Expected invariant TSC (0/1)
    BOOLEAN RequireTscSmoothing;          // Whether era needs TSC smoothing
} HIC_ERA_TIMING_PROFILE;

// Era timing profiles - calibrated for realistic hardware behavior
static CONST HIC_ERA_TIMING_PROFILE g_EraTimingProfiles[] = {
    [HIC_ERA_LEGACY_2010] = {
        .ExpectedVmExitMinCycles = 8000,
        .ExpectedVmExitMaxCycles = 25000,
        .ExpectedVmExitAvgCycles = 15000,
        .ExpectedTscFrequencyMHz = 3200,
        .ExpectedTscInvariant = 0,  // Nehalem: non-invariant TSC
        .RequireTscSmoothing = TRUE
    },
    [HIC_ERA_MIDRANGE_2015] = {
        .ExpectedVmExitMinCycles = 5000,
        .ExpectedVmExitMaxCycles = 15000,
        .ExpectedVmExitAvgCycles = 10000,
        .ExpectedTscFrequencyMHz = 3500,
        .ExpectedTscInvariant = 1,  // Skylake: invariant TSC
        .RequireTscSmoothing = TRUE
    },
    [HIC_ERA_HIGH_END_2018] = {
        .ExpectedVmExitMinCycles = 3000,
        .ExpectedVmExitMaxCycles = 10000,
        .ExpectedVmExitAvgCycles = 6000,
        .ExpectedTscFrequencyMHz = 3700,
        .ExpectedTscInvariant = 1,
        .RequireTscSmoothing = TRUE
    },
    [HIC_ERA_MODERN_HIGH_END_2022] = {
        .ExpectedVmExitMinCycles = 2000,
        .ExpectedVmExitMaxCycles = 8000,
        .ExpectedVmExitAvgCycles = 5000,
        .ExpectedTscFrequencyMHz = 5000,
        .ExpectedTscInvariant = 1,
        .RequireTscSmoothing = TRUE
    },
    [HIC_ERA_WORKSTATION_2020] = {
        .ExpectedVmExitMinCycles = 3000,
        .ExpectedVmExitMaxCycles = 12000,
        .ExpectedVmExitAvgCycles = 7000,
        .ExpectedTscFrequencyMHz = 3700,
        .ExpectedTscInvariant = 1,
        .RequireTscSmoothing = TRUE
    },
    [HIC_ERA_LAPTOP_2021] = {
        .ExpectedVmExitMinCycles = 4000,
        .ExpectedVmExitMaxCycles = 20000,
        .ExpectedVmExitAvgCycles = 10000,
        .ExpectedTscFrequencyMHz = 3200,
        .ExpectedTscInvariant = 1,
        .RequireTscSmoothing = TRUE
    }
};

// ============================================================================
// Forward Declarations
// ============================================================================
static NTSTATUS HicInterceptorInitializeVcpu(PVCPU vcpu);
static VOID HicInterceptorCleanupVcpu(PVCPU vcpu);
static BOOLEAN HicHandleRdmsr(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state);
static BOOLEAN HicHandleWrmsr(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state);
static BOOLEAN HicHandleTscRead(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state);
static BOOLEAN HicHandleTscWrite(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state);
static VOID HicApplyTscSmoothing(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state);
static NTSTATUS HicValidateCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state);
static NTSTATUS HicValidateTimingCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state);
static VOID HicTriggerFailClosed(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state, UINT32 failureCode);
static NTSTATUS HicInitializeShadowMsrsFromProfile(PHIC_VCPU_INTERCEPTOR_STATE state, PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicGetActiveProfileSafe(PHIC_HARDWARE_PROFILE* outProfile);

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicInterceptorGlobalInit(VOID)
{
    if (g_InterceptorGlobalInitialized) {
        return STATUS_SUCCESS;
    }

    KdPrint(("HIC Interceptor: Global initialization...\n"));

    // Copy default config
    g_GlobalInterceptorConfig = g_DefaultInterceptorConfig;

    // Override from active hardware profile if available
    PHIC_HARDWARE_PROFILE profile = NULL;
    if (NT_SUCCESS(HicGetActiveProfileSafe(&profile)) && profile) {
        // Configure timing based on CPU profile
        if (profile->Cpu.TscFrequencyHz > 0) {
            g_GlobalInterceptorConfig.TscScaleNumerator = profile->Cpu.TscFrequencyHz;
            g_GlobalInterceptorConfig.TscScaleDenominator = 1000000;
        }

        // Configure from era timing profile
        if (profile->Era < ARRAYSIZE(g_EraTimingProfiles)) {
            CONST HIC_ERA_TIMING_PROFILE* eraTiming = &g_EraTimingProfiles[profile->Era];
            g_GlobalInterceptorConfig.VmExitLatencyCycles = eraTiming->ExpectedVmExitAvgCycles;
            g_GlobalInterceptorConfig.TscOffsetJitter = eraTiming->ExpectedVmExitAvgCycles / 10;
            g_GlobalInterceptorConfig.EnableTimingCoherence = eraTiming->RequireTscSmoothing;
        }
    }

    g_InterceptorGlobalInitialized = TRUE;
    KdPrint(("HIC Interceptor: Global init complete (TSC scale=%u/%u, jitter=%llu, timingCoherence=%d)\n",
             g_GlobalInterceptorConfig.TscScaleNumerator,
             g_GlobalInterceptorConfig.TscScaleDenominator,
             g_GlobalInterceptorConfig.TscOffsetJitter,
             g_GlobalInterceptorConfig.EnableTimingCoherence));

    return STATUS_SUCCESS;
}

VOID HicInterceptorGlobalCleanup(VOID)
{
    if (!g_InterceptorGlobalInitialized) return;

    KdPrint(("HIC Interceptor: Global cleanup...\n"));
    RtlZeroMemory(&g_GlobalInterceptorConfig, sizeof(g_GlobalInterceptorConfig));
    g_InterceptorGlobalInitialized = FALSE;
}

// ============================================================================
// Helper: Safe Active Profile Retrieval
// ============================================================================
static NTSTATUS HicGetActiveProfileSafe(PHIC_HARDWARE_PROFILE* outProfile)
{
    if (!outProfile) return STATUS_INVALID_PARAMETER;
    
    if (!g_HicState.Initialized) {
        return STATUS_NOT_INITIALIZED;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);
    
    if (!g_HicState.ProfileActive || g_HicState.ActiveProfileIndex >= g_HicState.ProfileCount) {
        KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);
        return STATUS_NOT_FOUND;
    }
    
    *outProfile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Shadow MSR Initialization from Hardware Profile
// ============================================================================
static NTSTATUS HicInitializeShadowMsrsFromProfile(PHIC_VCPU_INTERCEPTOR_STATE state, PHIC_HARDWARE_PROFILE profile)
{
    if (!state || !profile) return STATUS_INVALID_PARAMETER;

    // ===== IA32_EFER =====
    // Base: Long Mode + NX + SCE (standard x64)
    UINT64 efer = EFER_LME | EFER_LMA | EFER_NXE | EFER_SCE;
    
    // AMD profiles get SVME bit
    if (profile->Cpu.VendorString[0] == 'A') { // "AuthenticAMD"
        efer |= EFER_SVME;
    }
    
    // Legacy eras (pre-2010) might not have NXE - but our earliest is 2010 which has it
    if (profile->Era == HIC_ERA_LEGACY_2010) {
        // Nehalem has NX, keep it
    }
    
    state->ShadowEfer = efer;

    // ===== IA32_FEATURE_CONTROL =====
    // Standard locked configuration with VMXON enabled outside SMX
    UINT64 featCtrl = FEATURE_CONTROL_LOCK | 
                      FEATURE_CONTROL_VMXON_OUTSIDE_SMX |
                      FEATURE_CONTROL_VMXON_SMX;
    
    // Modern eras (2018+) may have SGX - advertise if CPU supports
    if (profile->Era >= HIC_ERA_HIGH_END_2018) {
        // Check if CPU profile indicates SGX support via CPUID
        // For now, leave disabled for stealth
    }
    
    state->ShadowFeatureControl = featCtrl;

    // ===== IA32_APIC_BASE =====
    // Standard local APIC base + BSP bit for vCPU 0
    // In real implementation, only vCPU 0 gets BSP bit
    state->ShadowApicBase = 0xFEE00000 | (1 << 11); // BSP=1

    // ===== IA32_PLATFORM_ID =====
    // Platform ID indicates microcode update revision / platform
    // Derive from CPU profile family/model
    UINT64 platformId = 0;
    switch (profile->Cpu.Family) {
        case 6:
            // Intel Core series: Platform ID typically 0x4000000000000 + model-specific
            platformId = 0x4000000000000ULL | ((UINT64)profile->Cpu.Model << 8);
            break;
        case 23: // AMD Zen (Family 17h = 23 decimal)
            platformId = 0x6000000000000ULL | ((UINT64)profile->Cpu.Model << 8);
            break;
        default:
            platformId = 0x4000000000000ULL;
    }
    state->ShadowPlatformId = platformId;

    // ===== IA32_BIOS_SIGN_ID =====
    // Microcode signature - use a plausible value based on era
    UINT64 biosSignId = 0;
    switch (profile->Era) {
        case HIC_ERA_LEGACY_2010:
            biosSignId = 0x000206A700000000ULL; // Nehalem microcode
            break;
        case HIC_ERA_MIDRANGE_2015:
            biosSignId = 0x000506E300000000ULL; // Skylake microcode
            break;
        case HIC_ERA_HIGH_END_2018:
            biosSignId = 0x000906EA00000000ULL; // Coffee Lake microcode
            break;
        case HIC_ERA_MODERN_HIGH_END_2022:
            biosSignId = 0x000A067100000000ULL; // Alder Lake microcode
            break;
        case HIC_ERA_WORKSTATION_2020:
            biosSignId = 0x0008008200000000ULL; // Threadripper microcode
            break;
        case HIC_ERA_LAPTOP_2021:
            biosSignId = 0x000A201000000000ULL; // Zen 3 mobile microcode
            break;
        default:
            biosSignId = 0x000506E300000000ULL;
    }
    state->ShadowBiosSignId = biosSignId;

    // ===== TSC_AUX =====
    // Initialize to 0 (guest will set via WRMSR)
    state->ShadowTscAux = 0;

    KdPrint(("HIC Interceptor: Shadow MSRs initialized from profile '%s' (Era=%d)\n",
             profile->ProfileName, profile->Era));
    KdPrint(("  EFER=0x%llX, FEATURE_CONTROL=0x%llX, APIC_BASE=0x%llX\n",
             state->ShadowEfer, state->ShadowFeatureControl, state->ShadowApicBase));
    KdPrint(("  PLATFORM_ID=0x%llX, BIOS_SIGN_ID=0x%llX\n",
             state->ShadowPlatformId, state->ShadowBiosSignId));

    return STATUS_SUCCESS;
}

// ============================================================================
// Per-vCPU Initialization
// ============================================================================
NTSTATUS HicInterceptorVcpuInit(PVCPU vcpu)
{
    if (!vcpu) return STATUS_INVALID_PARAMETER;

    PHIC_VCPU_INTERCEPTOR_STATE state = ExAllocatePoolWithTag(NonPagedPoolNx,
                                                               sizeof(HIC_VCPU_INTERCEPTOR_STATE),
                                                               HIC_TAG_INTERCEPTOR);
    if (!state) return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(state, sizeof(HIC_VCPU_INTERCEPTOR_STATE));
    state->Config = g_GlobalInterceptorConfig;

    // Initialize shadow MSRs from active hardware profile
    PHIC_HARDWARE_PROFILE profile = NULL;
    if (NT_SUCCESS(HicGetActiveProfileSafe(&profile)) && profile) {
        NTSTATUS status = HicInitializeShadowMsrsFromProfile(state, profile);
        if (!NT_SUCCESS(status)) {
            ExFreePoolWithTag(state, HIC_TAG_INTERCEPTOR);
            return status;
        }
    } else {
        // Fallback defaults if no profile loaded
        state->ShadowEfer = EFER_LME | EFER_LMA | EFER_NXE | EFER_SCE;
        state->ShadowFeatureControl = FEATURE_CONTROL_LOCK | 
                                      FEATURE_CONTROL_VMXON_OUTSIDE_SMX |
                                      FEATURE_CONTROL_VMXON_SMX;
        state->ShadowApicBase = 0xFEE00000 | (1 << 11);
        state->ShadowPlatformId = 0x4000000000000ULL;
        state->ShadowBiosSignId = 0x000506E300000000ULL;
        state->ShadowTscAux = 0;
    }

    // Initialize TSC synchronization
    state->HostTscAtLastSync = __rdtsc();
    state->GuestTscAtLastSync = 0;
    state->GuestTscOffset = 0;
    state->TscScaleNumerator = state->Config.TscScaleNumerator;
    state->TscScaleDenominator = state->Config.TscScaleDenominator;
    
    // Initialize timing tracking
    state->MinVmExitLatencyCycles = MAXULONG64;
    state->AvgVmExitLatencyCycles = state->Config.VmExitLatencyCycles;

    // Store in VCPU extension
    vcpu->HicInterceptorState = state;

    KdPrint(("HIC Interceptor: vCPU %u initialized\n", vcpu->VcpuId));
    return STATUS_SUCCESS;
}

VOID HicInterceptorVcpuCleanup(PVCPU vcpu)
{
    if (!vcpu || !vcpu->HicInterceptorState) return;

    ExFreePoolWithTag(vcpu->HicInterceptorState, HIC_TAG_INTERCEPTOR);
    vcpu->HicInterceptorState = NULL;
}

// ============================================================================
// Public API: Re-sync Shadow MSRs when Profile Changes
// ============================================================================
NTSTATUS HicInterceptorSyncProfile(PVCPU vcpu)
{
    if (!vcpu || !vcpu->HicInterceptorState) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_VCPU_INTERCEPTOR_STATE state = vcpu->HicInterceptorState;
    PHIC_HARDWARE_PROFILE profile = NULL;

    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        KdPrint(("HIC Interceptor: SyncProfile - no active profile\n"));
        return STATUS_NOT_FOUND;
    }

    KdPrint(("HIC Interceptor: Syncing shadow MSRs to profile '%s'\n", profile->ProfileName));

    // Re-initialize shadow MSRs from new profile
    NTSTATUS status = HicInitializeShadowMsrsFromProfile(state, profile);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Update timing configuration from era
    if (profile->Era < ARRAYSIZE(g_EraTimingProfiles)) {
        CONST HIC_ERA_TIMING_PROFILE* eraTiming = &g_EraTimingProfiles[profile->Era];
        state->Config.VmExitLatencyCycles = eraTiming->ExpectedVmExitAvgCycles;
        state->Config.TscOffsetJitter = eraTiming->ExpectedVmExitAvgCycles / 10;
        state->Config.EnableTimingCoherence = eraTiming->RequireTscSmoothing;
        
        // Update TSC scaling from CPU profile
        if (profile->Cpu.TscFrequencyHz > 0) {
            state->TscScaleNumerator = profile->Cpu.TscFrequencyHz;
            state->TscScaleDenominator = 1000000;
            state->Config.TscScaleNumerator = state->TscScaleNumerator;
            state->Config.TscScaleDenominator = state->TscScaleDenominator;
        }
    }

    // Reset timing statistics for new era
    state->AvgVmExitLatencyCycles = state->Config.VmExitLatencyCycles;
    state->MinVmExitLatencyCycles = MAXULONG64;
    state->MaxVmExitLatencyCycles = 0;
    state->VmExitSampleCount = 0;

    // Reset validation state
    state->ValidationFailureCount = 0;
    state->InterceptsSinceValidation = 0;

    return STATUS_SUCCESS;
}

// ============================================================================
// MSR Interception Handler (Main Entry Point)
// ============================================================================
BOOLEAN HicInterceptorHandleMsr(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite)
{
    if (!vcpu || !regs || !vcpu->HicInterceptorState) {
        return FALSE;
    }

    PHIC_VCPU_INTERCEPTOR_STATE state = vcpu->HicInterceptorState;

    if (!state->Config.EnableMsrInterception) {
        return FALSE;
    }

    UINT32 msr = (UINT32)regs->Rcx;

    // Update statistics
    if (isWrite) {
        state->WrmsrIntercepts++;
    } else {
        state->RdmsrIntercepts++;
    }

    BOOLEAN handled = FALSE;

    if (isWrite) {
        handled = HicHandleWrmsr(vcpu, regs, state);
    } else {
        handled = HicHandleRdmsr(vcpu, regs, state);
    }

    // Periodic coherence validation (Level 1 + Level 2)
    if (state->Config.EnableCoherenceValidation) {
        state->InterceptsSinceValidation++;
        if (state->InterceptsSinceValidation >= state->Config.ValidationInterval) {
            state->InterceptsSinceValidation = 0;
            
            // Level 1: Structural coherence
            NTSTATUS valStatus = HicValidateCoherence(vcpu, state);
            
            // Level 2: Timing coherence (NEW)
            if (NT_SUCCESS(valStatus) && state->Config.EnableTimingCoherence) {
                valStatus = HicValidateTimingCoherence(vcpu, state);
            }
            
            if (!NT_SUCCESS(valStatus)) {
                state->ValidationFailureCount++;
                if (state->ValidationFailureCount >= state->Config.MaxValidationFailures) {
                    HicTriggerFailClosed(vcpu, state, HW_DIAG_FAIL_COHERENCE_VIOLATION);
                }
            } else {
                state->ValidationFailureCount = 0;
            }
        }
    }

    return handled;
}

// ============================================================================
// RDMSR Handler - Profile-Aware Shadow Register Injection
// ============================================================================
static BOOLEAN HicHandleRdmsr(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    UINT32 msr = (UINT32)regs->Rcx;
    UINT64 value = 0;
    BOOLEAN handled = FALSE;

    PHIC_HARDWARE_PROFILE profile = NULL;
    HicGetActiveProfileSafe(&profile); // Best effort - may be NULL if no profile

    // Start timing measurement for Level 2 validation
    state->LastVmExitStartTsc = __rdtsc();

    switch (msr) {
        case MSR_IA32_TSC: {
            state->TscReadIntercepts++;
            handled = HicHandleTscRead(vcpu, regs, state);
            break;
        }

        case MSR_IA32_EFER: {
            // Return profile-derived EFER shadow value
            // The shadow already contains era-appropriate bits from HicInitializeShadowMsrsFromProfile
            value = state->ShadowEfer;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            KdPrint(("HIC Interceptor: RDMSR IA32_EFER = 0x%llX (profile shadow)\n", value));
            break;
        }

        case MSR_IA32_FEATURE_CONTROL: {
            // Return profile-derived FEATURE_CONTROL shadow
            value = state->ShadowFeatureControl;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            KdPrint(("HIC Interceptor: RDMSR IA32_FEATURE_CONTROL = 0x%llX (profile shadow)\n", value));
            break;
        }

        case MSR_IA32_TSC_AUX: {
            // TSC_AUX is guest-controlled, return shadow
            value = state->ShadowTscAux;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            break;
        }

        case MSR_IA32_APIC_BASE: {
            // Return profile-derived APIC_BASE shadow
            value = state->ShadowApicBase;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            KdPrint(("HIC Interceptor: RDMSR IA32_APIC_BASE = 0x%llX (profile shadow)\n", value));
            break;
        }

        case MSR_IA32_PLATFORM_ID: {
            // NEW: Return profile-derived PLATFORM_ID
            value = state->ShadowPlatformId;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            KdPrint(("HIC Interceptor: RDMSR IA32_PLATFORM_ID = 0x%llX (profile shadow)\n", value));
            break;
        }

        case MSR_IA32_BIOS_SIGN_ID: {
            // NEW: Return profile-derived BIOS_SIGN_ID (microcode revision)
            value = state->ShadowBiosSignId;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            KdPrint(("HIC Interceptor: RDMSR IA32_BIOS_SIGN_ID = 0x%llX (profile shadow)\n", value));
            break;
        }

        case MSR_IA32_TSC_ADJUST: {
            // TSC_ADJUST should be 0 for consistent TSC across cores
            value = state->GuestTscOffset;
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            handled = TRUE;
            break;
        }

        case MSR_IA32_PERF_GLOBAL_CTRL: {
            // Return 0 (performance monitoring disabled) for stealth
            regs->Rax = 0;
            regs->Rdx = 0;
            handled = TRUE;
            break;
        }

        case MSR_IA32_DEBUGCTL: {
            // Return 0 (no debug features enabled)
            regs->Rax = 0;
            regs->Rdx = 0;
            handled = TRUE;
            break;
        }

        case MSR_IA32_MISC_ENABLE: {
            // Return profile-appropriate MISC_ENABLE
            // Base: Fast strings (bit 0), Thermal monitor (bit 3), EIST (bit 16)
            UINT64 miscEnable = 0x850089; 
            
            // Adjust for era - older CPUs have fewer features
            if (profile && profile->Era == HIC_ERA_LEGACY_2010) {
                // Nehalem: no HWP, no XSAVE extensions
                miscEnable &= ~(1ULL << 16); // Clear EIST if not in profile
            }
            
            regs->Rax = (UINT32)miscEnable;
            regs->Rdx = (UINT32)(miscEnable >> 32);
            handled = TRUE;
            break;
        }
    }

    // End timing measurement
    state->LastVmExitEndTsc = __rdtsc();

    // If not handled by us, check VMM Transparency layer
    if (!handled) {
        handled = VmmHandleMsr(vcpu, regs, &g_HicState.VmmTransparency, FALSE);
    }

    // If still not handled, check Security Emulation
    if (!handled) {
        handled = SecurityEmulationHandleMsr(vcpu, regs, FALSE);
    }

    return handled;
}

// ============================================================================
// WRMSR Handler - Shadow Register Updates with Validation
// ============================================================================
static BOOLEAN HicHandleWrmsr(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    UINT32 msr = (UINT32)regs->Rcx;
    UINT64 value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
    BOOLEAN handled = FALSE;

    PHIC_HARDWARE_PROFILE profile = NULL;
    HicGetActiveProfileSafe(&profile);

    // Start timing measurement
    state->LastVmExitStartTsc = __rdtsc();

    switch (msr) {
        case MSR_IA32_TSC: {
            state->TscWriteIntercepts++;
            handled = HicHandleTscWrite(vcpu, regs, state);
            break;
        }

        case MSR_IA32_EFER: {
            // Guest writing EFER - validate against profile expectations
            UINT64 allowedBits = EFER_SCE | EFER_LME | EFER_LMA | EFER_NXE | 
                                 EFER_LMSLE | EFER_FFXSR | EFER_TCE;
            
            // AMD profiles allow SVME
            if (profile && profile->Cpu.VendorString[0] == 'A') {
                allowedBits |= EFER_SVME;
            }
            
            UINT64 requestedBits = value & allowedBits;
            UINT64 rejectedBits = value & ~allowedBits;

            if (rejectedBits) {
                KdPrint(("HIC Interceptor: WRMSR IA32_EFER rejected bits 0x%llX\n", rejectedBits));
                if (state->Config.EnableFailClosed) {
                    state->CoherenceViolations++;
                    HicTriggerFailClosed(vcpu, state, HW_DIAG_FAIL_MSR_VIOLATION);
                }
            }

            // Update shadow with validated bits
            state->ShadowEfer = requestedBits;
            handled = TRUE;
            KdPrint(("HIC Interceptor: WRMSR IA32_EFER = 0x%llX (shadowed, accepted=0x%llX)\n", value, requestedBits));
            break;
        }

        case MSR_IA32_FEATURE_CONTROL: {
            // Guest writing FEATURE_CONTROL - only allow if not locked
            if (!(state->ShadowFeatureControl & FEATURE_CONTROL_LOCK)) {
                // Validate against profile: don't allow clearing VMXON bits if profile expects them
                UINT64 requiredBits = FEATURE_CONTROL_VMXON_OUTSIDE_SMX | FEATURE_CONTROL_VMXON_SMX;
                if ((value & requiredBits) != requiredBits) {
                    KdPrint(("HIC Interceptor: WRMSR FEATURE_CONTROL missing required VMXON bits\n"));
                    if (state->Config.EnableFailClosed) {
                        state->CoherenceViolations++;
                        HicTriggerFailClosed(vcpu, state, HW_DIAG_FAIL_MSR_VIOLATION);
                    }
                }
                state->ShadowFeatureControl = value;
                handled = TRUE;
                KdPrint(("HIC Interceptor: WRMSR IA32_FEATURE_CONTROL = 0x%llX\n", value));
            } else {
                // Locked - ignore write (real hardware behavior)
                KdPrint(("HIC Interceptor: WRMSR IA32_FEATURE_CONTROL ignored (locked)\n"));
                handled = TRUE;
            }
            break;
        }

        case MSR_IA32_TSC_AUX: {
            // Allow TSC_AUX writes (used by OS for RDTSCP)
            state->ShadowTscAux = value;
            handled = TRUE;
            break;
        }

        case MSR_IA32_APIC_BASE: {
            // Allow APIC_BASE writes but preserve profile-derived bits where appropriate
            // Guest can change base address and BSP bit
            state->ShadowApicBase = value & 0xFFFFF000;
            handled = TRUE;
            break;
        }

        case MSR_IA32_TSC_DEADLINE: {
            // TSC Deadline timer - pass through for now
            handled = FALSE;
            break;
        }

        case MSR_IA32_TSC_ADJUST: {
            // TSC_ADJUST write - update our offset tracking
            state->GuestTscOffset = value;
            handled = TRUE;
            break;
        }
    }

    // End timing measurement
    state->LastVmExitEndTsc = __rdtsc();

    // If not handled, check VMM Transparency
    if (!handled) {
        handled = VmmHandleMsr(vcpu, regs, &g_HicState.VmmTransparency, TRUE);
    }

    // If still not handled, check Security Emulation
    if (!handled) {
        handled = SecurityEmulationHandleMsr(vcpu, regs, TRUE);
    }

    return handled;
}

// ============================================================================
// TSC Read Handler (with Smoothing & Profile-Aware Latency)
// ============================================================================
static BOOLEAN HicHandleTscRead(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    if (!state->Config.EnableTscSmoothing) {
        return FALSE;
    }

    UINT64 hostTscNow = __rdtsc();
    
    // Calculate elapsed host cycles since last sync
    UINT64 hostElapsed = hostTscNow - state->HostTscAtLastSync;
    
    // Apply scaling: guest_elapsed = host_elapsed * numerator / denominator
    UINT64 guestElapsed = 0;
    if (state->TscScaleDenominator != 0) {
        guestElapsed = (hostElapsed * state->TscScaleNumerator) / state->TscScaleDenominator;
    } else {
        guestElapsed = hostElapsed;
    }

    // Calculate guest TSC: base + elapsed + offset
    UINT64 guestTsc = state->GuestTscAtLastSync + guestElapsed + state->GuestTscOffset;

    // Add controlled jitter for anti-detection
    if (state->Config.TscOffsetJitter > 0) {
        UINT64 jitterSeed = hostTscNow ^ (hostTscNow >> 32);
        UINT64 jitter = (jitterSeed % (state->Config.TscOffsetJitter * 2)) - state->Config.TscOffsetJitter;
        guestTsc += jitter;
    }

    // Compensate for VM-exit latency (era-appropriate)
    guestTsc += state->Config.VmExitLatencyCycles;

    // Return to guest
    regs->Rax = (UINT32)guestTsc;
    regs->Rdx = (UINT32)(guestTsc >> 32);

    // Update last sync for next interpolation
    state->HostTscAtLastSync = hostTscNow;
    state->GuestTscAtLastSync = guestTsc;

    KdPrint(("HIC Interceptor: RDMSR TSC = 0x%llX (host=0x%llX, elapsed=%llu, scaled=%llu, latencyComp=%llu)\n",
             guestTsc, hostTscNow, hostElapsed, guestElapsed, state->Config.VmExitLatencyCycles));

    return TRUE;
}

// ============================================================================
// TSC Write Handler
// ============================================================================
static BOOLEAN HicHandleTscWrite(PVCPU vcpu, PGUEST_REGS regs, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    UINT64 guestTsc = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
    UINT64 hostTscNow = __rdtsc();

    // Guest is setting TSC - resynchronize our tracking
    state->GuestTscAtLastSync = guestTsc;
    state->HostTscAtLastSync = hostTscNow;
    state->GuestTscOffset = 0;

    KdPrint(("HIC Interceptor: WRMSR TSC = 0x%llX (resynced)\n", guestTsc));
    return TRUE;
}

// ============================================================================
// TSC Smoothing: Apply Dynamic Adjustments
// ============================================================================
static VOID HicApplyTscSmoothing(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    if (!state->Config.EnableTscSmoothing) return;

    UINT64 hostTscNow = __rdtsc();
    UINT64 hostElapsed = hostTscNow - state->HostTscAtLastSync;
    
    UINT64 expectedGuestElapsed = (hostElapsed * state->TscScaleNumerator) / state->TscScaleDenominator;
    
    // Placeholder for PI controller - real impl would use HPET/PM timer reference
}

// ============================================================================
// Coherence Validation (Level 1: Structural)
// ============================================================================
static NTSTATUS HicValidateCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    if (!g_HicState.Initialized || !g_HicState.ActiveProfile) {
        return STATUS_SUCCESS;
    }

    PHIC_HARDWARE_PROFILE profile = g_HicState.ActiveProfile;
    BOOLEAN consistent = TRUE;

    // 1. Validate EFER matches profile expectations
    UINT64 currentEfer = __readmsr(MSR_IA32_EFER);
    UINT64 expectedEfer = state->ShadowEfer;
    
    if ((currentEfer & EFER_LME) != (expectedEfer & EFER_LME) ||
        (currentEfer & EFER_NXE) != (expectedEfer & EFER_NXE)) {
        KdPrint(("HIC Validation: EFER mismatch! Host=0x%llX, Expected=0x%llX\n",
                 currentEfer, expectedEfer));
        consistent = FALSE;
    }

    // 2. Validate TSC scaling matches profile
    if (state->TscScaleNumerator != state->Config.TscScaleNumerator ||
        state->TscScaleDenominator != state->Config.TscScaleDenominator) {
        KdPrint(("HIC Validation: TSC scaling drift detected\n"));
        consistent = FALSE;
    }

    // 3. Validate FEATURE_CONTROL lock state
    UINT64 featCtrl = __readmsr(MSR_IA32_FEATURE_CONTROL);
    if ((featCtrl & FEATURE_CONTROL_LOCK) != 
        (state->ShadowFeatureControl & FEATURE_CONTROL_LOCK)) {
        KdPrint(("HIC Validation: FEATURE_CONTROL lock mismatch\n"));
        consistent = FALSE;
    }

    // 4. Cross-check with VMM Transparency
    if (g_HicState.VmmTransparencyInitialized) {
        PVMM_TRANSPARENCY_STATE vmm = &g_HicState.VmmTransparency;
        
        if (vmm->GuestEfer != state->ShadowEfer) {
            KdPrint(("HIC Validation: VMM Transparency EFER divergence\n"));
            consistent = FALSE;
        }
        
        if (vmm->GuestFeatureControl != state->ShadowFeatureControl) {
            KdPrint(("HIC Validation: VMM Transparency FEATURE_CONTROL divergence\n"));
            consistent = FALSE;
        }
    }

    // 5. Cross-check with Security Emulation
    if (g_SecurityEmulationInitialized) {
        if (g_SecurityState.SecureBoot.SecureBootEnabled != 
            (profile->Era >= HIC_ERA_MODERN_HIGH_END_2022 ? TRUE : FALSE)) {
            KdPrint(("HIC Validation: Secure Boot inconsistency with era\n"));
            consistent = FALSE;
        }
    }

    if (!consistent) {
        state->CoherenceViolations++;
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// Coherence Validation (Level 2: Timing Consistency with Era)
// ============================================================================
static NTSTATUS HicValidateTimingCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state)
{
    PHIC_HARDWARE_PROFILE profile = NULL;
    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        return STATUS_SUCCESS; // No profile to validate against
    }

    if (profile->Era >= ARRAYSIZE(g_EraTimingProfiles)) {
        return STATUS_SUCCESS; // Unknown era
    }

    CONST HIC_ERA_TIMING_PROFILE* eraTiming = &g_EraTimingProfiles[profile->Era];
    BOOLEAN consistent = TRUE;

    // Measure this VM-exit latency
    if (state->LastVmExitEndTsc > state->LastVmExitStartTsc) {
        UINT64 measuredLatency = state->LastVmExitEndTsc - state->LastVmExitStartTsc;
        
        // Update running statistics
        state->VmExitSampleCount++;
        if (measuredLatency < state->MinVmExitLatencyCycles) {
            state->MinVmExitLatencyCycles = measuredLatency;
        }
        if (measuredLatency > state->MaxVmExitLatencyCycles) {
            state->MaxVmExitLatencyCycles = measuredLatency;
        }
        
        // Running average (exponential moving average, alpha=0.1)
        if (state->VmExitSampleCount == 1) {
            state->AvgVmExitLatencyCycles = measuredLatency;
        } else {
            state->AvgVmExitLatencyCycles = (state->AvgVmExitLatencyCycles * 9 + measuredLatency) / 10;
        }

        // Check if measured latency is within era-appropriate bounds
        // If too FAST -> we're on modern hardware emulating legacy (suspicious)
        // If too SLOW -> excessive overhead (detectable)
        if (measuredLatency < eraTiming->ExpectedVmExitMinCycles) {
            KdPrint(("HIC Timing Validation: LATENCY TOO LOW! Measured=%llu, EraMin=%llu (Era=%d)\n",
                     measuredLatency, eraTiming->ExpectedVmExitMinCycles, profile->Era));
            state->TimingViolations++;
            consistent = FALSE;
        }
        
        if (measuredLatency > eraTiming->ExpectedVmExitMaxCycles) {
            KdPrint(("HIC Timing Validation: LATENCY TOO HIGH! Measured=%llu, EraMax=%llu (Era=%d)\n",
                     measuredLatency, eraTiming->ExpectedVmExitMaxCycles, profile->Era));
            state->TimingViolations++;
            consistent = FALSE;
        }

        // Check TSC frequency consistency
        if (profile->Cpu.TscFrequencyHz > 0) {
            UINT32 expectedFreqMHz = profile->Cpu.TscFrequencyHz / 1000000;
            UINT32 actualFreqMHz = (UINT32)(state->TscScaleNumerator / 1000000);
            
            // Allow 10% tolerance
            if (actualFreqMHz > expectedFreqMHz * 11 / 10 || 
                actualFreqMHz < expectedFreqMHz * 9 / 10) {
                KdPrint(("HIC Timing Validation: TSC FREQUENCY MISMATCH! Expected~%uMHz, Got~%uMHz\n",
                         expectedFreqMHz, actualFreqMHz));
                state->TimingViolations++;
                consistent = FALSE;
            }
        }

        // Check invariant TSC expectation
        if (eraTiming->ExpectedTscInvariant) {
            // Verify we're advertising invariant TSC
            UINT64 currentEfer = __readmsr(MSR_IA32_EFER);
            // Invariant TSC is CPUID.80000007:EDX[8], not in EFER
            // But we can check our scaling is 1:1 for invariant TSC eras
            if (state->TscScaleNumerator != state->TscScaleDenominator) {
                KdPrint(("HIC Timing Validation: Invariant TSC era but scaling != 1:1\n"));
                consistent = FALSE;
            }
        }
    }

    if (!consistent) {
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// Fail-Closed Trigger
// ============================================================================
static VOID HicTriggerFailClosed(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state, UINT32 failureCode)
{
    state->FailClosedTriggers++;

    KdPrint(("HIC Interceptor: FAIL-CLOSED TRIGGERED (code=0x%X, vcpu=%u, coherence=%llu, timing=%llu)\n",
             failureCode, vcpu->VcpuId, state->CoherenceViolations, state->TimingViolations));

    HwDiagEnterFailClosed("HIC Interceptor: Hardware coherence violation");
}

// ============================================================================
// Public API: Get/Set Interceptor Configuration
// ============================================================================
NTSTATUS HicInterceptorGetConfig(PHIC_INTERCEPTOR_CONFIG config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    if (g_InterceptorGlobalInitialized) {
        *config = g_GlobalInterceptorConfig;
    } else {
        *config = g_DefaultInterceptorConfig;
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptorSetConfig(PHIC_INTERCEPTOR_CONFIG config)
{
    if (!config) return STATUS_INVALID_PARAMETER;

    g_GlobalInterceptorConfig = *config;
    
    KdPrint(("HIC Interceptor: Config updated (TSC smooth=%d, validation=%d, timingCoherence=%d, failClosed=%d)\n",
             config->EnableTscSmoothing, config->EnableCoherenceValidation,
             config->EnableTimingCoherence, config->EnableFailClosed));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: TSC Scaling Control
// ============================================================================
NTSTATUS HicInterceptorSetTscScaling(PVCPU vcpu, UINT32 numerator, UINT32 denominator)
{
    if (!vcpu || !vcpu->HicInterceptorState || denominator == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_VCPU_INTERCEPTOR_STATE state = vcpu->HicInterceptorState;
    
    if (numerator > denominator * 2 || numerator < denominator / 2) {
        return STATUS_INVALID_PARAMETER;
    }

    state->TscScaleNumerator = numerator;
    state->TscScaleDenominator = denominator;

    KdPrint(("HIC Interceptor: vCPU %u TSC scaling set to %u/%u\n",
             vcpu->VcpuId, numerator, denominator));

    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptorSetTscOffset(PVCPU vcpu, INT64 offset)
{
    if (!vcpu || !vcpu->HicInterceptorState) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_VCPU_INTERCEPTOR_STATE state = vcpu->HicInterceptorState;
    state->GuestTscOffset = (UINT64)offset;

    KdPrint(("HIC Interceptor: vCPU %u TSC offset set to %lld\n",
             vcpu->VcpuId, offset));

    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: Statistics & Diagnostics
// ============================================================================
VOID HicInterceptorGetStatistics(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE stats)
{
    if (!vcpu || !vcpu->HicInterceptorState || !stats) return;
    
    *stats = *vcpu->HicInterceptorState;
}

VOID HicInterceptorDumpState(PVCPU vcpu)
{
    if (!vcpu || !vcpu->HicInterceptorState) return;

    PHIC_VCPU_INTERCEPTOR_STATE state = vcpu->HicInterceptorState;

    KdPrint(("=== HIC Interceptor State (vCPU %u) ===\n", vcpu->VcpuId));
    KdPrint(("  RDMSR intercepts:       %llu\n", state->RdmsrIntercepts));
    KdPrint(("  WRMSR intercepts:       %llu\n", state->WrmsrIntercepts));
    KdPrint(("  TSC read intercepts:    %llu\n", state->TscReadIntercepts));
    KdPrint(("  TSC write intercepts:   %llu\n", state->TscWriteIntercepts));
    KdPrint(("  Coherence violations:   %llu\n", state->CoherenceViolations));
    KdPrint(("  Timing violations:      %llu\n", state->TimingViolations));
    KdPrint(("  Fail-closed triggers:   %llu\n", state->FailClosedTriggers));
    KdPrint(("  Validation failures:    %u\n", state->ValidationFailureCount));
    KdPrint(("  Shadow EFER:            0x%llX\n", state->ShadowEfer));
    KdPrint(("  Shadow FeatCtrl:        0x%llX\n", state->ShadowFeatureControl));
    KdPrint(("  Shadow APIC_BASE:       0x%llX\n", state->ShadowApicBase));
    KdPrint(("  Shadow PLATFORM_ID:     0x%llX\n", state->ShadowPlatformId));
    KdPrint(("  Shadow BIOS_SIGN_ID:    0x%llX\n", state->ShadowBiosSignId));
    KdPrint(("  TSC Scale:              %u/%u\n", state->TscScaleNumerator, state->TscScaleDenominator));
    KdPrint(("  TSC Offset:             0x%llX\n", state->GuestTscOffset));
    KdPrint(("  Avg VM-exit latency:    %llu cycles\n", state->AvgVmExitLatencyCycles));
    KdPrint(("  Min/Max VM-exit:        %llu / %llu\n", 
             state->MinVmExitLatencyCycles == MAXULONG64 ? 0 : state->MinVmExitLatencyCycles,
             state->MaxVmExitLatencyCycles));
    KdPrint(("  Config: TSC smooth=%d, Validation=%d, TimingCoherence=%d, FailClosed=%d\n",
             state->Config.EnableTscSmoothing,
             state->Config.EnableCoherenceValidation,
             state->Config.EnableTimingCoherence,
             state->Config.EnableFailClosed));
}

// ============================================================================
// Integration: Called from VM-Exit Handler
// ============================================================================
BOOLEAN HicInterceptorDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason)
{
    if (!vcpu || !regs || !vcpu->HicInterceptorState) {
        return FALSE;
    }

    // Handle MSR exits
    if (exitReason == VMX_EXIT_MSR_READ || exitReason == VMX_EXIT_MSR_WRITE) {
        return HicInterceptorHandleMsr(vcpu, regs, exitReason == VMX_EXIT_MSR_WRITE);
    }

    return FALSE;
}

#endif // HV_INTERCEPTOR_C