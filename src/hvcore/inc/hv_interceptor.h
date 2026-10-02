// ============================================================================
// hv_interceptor.h — Hardware Interception & Timing Smoothing Engine
// Public API for MSR interception, TSC smoothing, coherence validation
// Hardware Profile Integration
// ============================================================================
#pragma once

#include "hv_types.h"
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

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

// AMD-specific MSRs
#define MSR_AMD_HWCR                  0xC0010015
#define MSR_AMD_L2TSC                 0xC0000082

// ============================================================================
// Interceptor Configuration
// ============================================================================
typedef struct _HIC_INTERCEPTOR_CONFIG {
    BOOLEAN EnableMsrInterception;        // Enable RDMSR/WRMSR handlers
    BOOLEAN EnableTscSmoothing;           // Enable TSC offset/scaling
    BOOLEAN EnableCoherenceValidation;    // Enable consistency checks (Level 1)
    BOOLEAN EnableFailClosed;             // Trigger fail-closed on violation
    BOOLEAN EnableTimingCoherence;        // Enable timing-era validation (Level 2)

    // Timing Smoothing Parameters
    UINT64  TscOffsetBase;                // Base TSC offset (cycles)
    UINT64  TscOffsetJitter;              // Max jitter (cycles)
    UINT32  TscScaleNumerator;            // TSC scaling numerator
    UINT32  TscScaleDenominator;          // TSC scaling denominator

    // VM-Exit Latency Compensation
    UINT64  VmExitLatencyCycles;          // Measured VM-exit cost
    UINT64  VmExitLatencyVariance;        // Variance for jitter

    // Coherence Validation
    UINT32  ValidationInterval;           // Check every N intercepts
    UINT32  MaxValidationFailures;        // Before fail-closed
} HIC_INTERCEPTOR_CONFIG, *PHIC_INTERCEPTOR_CONFIG;

// ============================================================================
// Per-vCPU Interceptor State (for diagnostics)
// ============================================================================
typedef struct _HIC_VCPU_INTERCEPTOR_STATE {
    // Shadow MSR Values (populated from HIC_HARDWARE_PROFILE)
    UINT64  ShadowEfer;
    UINT64  ShadowFeatureControl;
    UINT64  ShadowTscAux;
    UINT64  ShadowApicBase;
    UINT64  ShadowPlatformId;
    UINT64  ShadowBiosSignId;

    // TSC Emulation State
    UINT64  GuestTscOffset;
    UINT64  HostTscAtLastSync;
    UINT64  GuestTscAtLastSync;
    UINT64  AccumulatedTscDrift;
    UINT32  TscScaleNumerator;
    UINT32  TscScaleDenominator;

    // Timing Coherence Statistics
    UINT64  LastVmExitStartTsc;
    UINT64  LastVmExitEndTsc;
    UINT64  AvgVmExitLatencyCycles;
    UINT64  MinVmExitLatencyCycles;
    UINT64  MaxVmExitLatencyCycles;
    UINT32  VmExitSampleCount;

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
// Era Timing Profiles (for timing coherence validation)
// ============================================================================
typedef struct _HIC_ERA_TIMING_PROFILE {
    UINT64  ExpectedVmExitMinCycles;
    UINT64  ExpectedVmExitMaxCycles;
    UINT64  ExpectedVmExitAvgCycles;
    UINT32  ExpectedTscFrequencyMHz;
    UINT32  ExpectedTscInvariant;
    BOOLEAN RequireTscSmoothing;
} HIC_ERA_TIMING_PROFILE;

// ============================================================================
// Public API
// ============================================================================

// Global initialization
NTSTATUS HicInterceptorGlobalInit(VOID);
VOID HicInterceptorGlobalCleanup(VOID);

// Per-vCPU initialization
NTSTATUS HicInterceptorVcpuInit(PVCPU vcpu);
VOID HicInterceptorVcpuCleanup(PVCPU vcpu);

// Profile synchronization (call after HicLoadProfile)
NTSTATUS HicInterceptorSyncProfile(PVCPU vcpu);

// Main dispatch entry point (call from VM-exit handler)
BOOLEAN HicInterceptorDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason);

// Configuration
NTSTATUS HicInterceptorGetConfig(PHIC_INTERCEPTOR_CONFIG config);
NTSTATUS HicInterceptorSetConfig(PHIC_INTERCEPTOR_CONFIG config);

// TSC control
NTSTATUS HicInterceptorSetTscScaling(PVCPU vcpu, UINT32 numerator, UINT32 denominator);
NTSTATUS HicInterceptorSetTscOffset(PVCPU vcpu, INT64 offset);

// Statistics & Diagnostics
VOID HicInterceptorGetStatistics(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE stats);
VOID HicInterceptorDumpState(PVCPU vcpu);

// ============================================================================
// Integration Constants
// ============================================================================
#define HIC_TAG_INTERCEPTOR 'rctI'

// VMX Exit Reasons (if not defined elsewhere)
#ifndef VMX_EXIT_MSR_READ
#define VMX_EXIT_MSR_READ           0x1F
#define VMX_EXIT_MSR_WRITE          0x20
#endif

// ============================================================================
// Internal Helpers (exported for integration testing)
// ============================================================================
NTSTATUS HicInitializeShadowMsrsFromProfile(
    PHIC_VCPU_INTERCEPTOR_STATE state,
    PHIC_HARDWARE_PROFILE profile
);

NTSTATUS HicValidateCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state);
NTSTATUS HicValidateTimingCoherence(PVCPU vcpu, PHIC_VCPU_INTERCEPTOR_STATE state);

#if defined(__cplusplus)
}
#endif

#endif // HV_INTERCEPTOR_H