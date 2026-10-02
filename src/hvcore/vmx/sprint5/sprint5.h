// ============================================================================
// sprint5.h — Sprint 5: Anti-Detection & Side-Channel Mitigation
// Public API header for integration into HV Stack
// ============================================================================
#pragma once

#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Sprint 5 Anti-Detection Types
// ============================================================================

typedef enum _AD_STEALTH_PROFILE {
    AD_PROFILE_STEALTH_EXTREME    = 0,  // Maximum stealth, all mitigations
    AD_PROFILE_STEALTH_BALANCED   = 1,  // Balanced stealth/performance
    AD_PROFILE_PERFORMANCE        = 2,  // Minimal overhead, basic stealth
    AD_PROFILE_STEALTH_INVISIBLE  = 3,  // NEW: Absolute invisibility - all on
    AD_PROFILE_CUSTOM             = 4,  // User-defined
    AD_PROFILE_MAX                = 5
} AD_STEALTH_PROFILE;

typedef enum _AD_TSC_COMPENSATION_MODE {
    AD_TSC_COMP_NONE              = 0,  // No compensation
    AD_TSC_COMP_OFFSET_ONLY       = 1,  // Static/dynamic offset only
    AD_TSC_COMP_DYNAMIC_OFFSET    = 2,  // Per-exit dynamic offset
    AD_TSC_COMP_SCALING           = 3,  // TSC scaling (MSR 0x3B)
    AD_TSC_COMP_HYBRID            = 4,  // Offset + scaling combined
    AD_TSC_COMP_MAX               = 5
} AD_TSC_COMPENSATION_MODE;

typedef enum _AD_CACHE_STRATEGY {
    AD_CACHE_NONE                 = 0,  // No cache mitigation
    AD_CACHE_LINE_ALIGN           = 1,  // Cache-line alignment only
    AD_CACHE_FLUSH_ON_EXIT        = 2,  // CLFLUSH on VM-Exit
    AD_CACHE_NO_FILL_HV           = 3,  // Prevent HV pages from filling cache
    AD_CACHE_CAT_PARTITION        = 4,  // Intel CAT cache partitioning
    AD_CACHE_HYBRID               = 5,  // Combination of above
    AD_CACHE_MAX                  = 6
} AD_CACHE_STRATEGY;

typedef enum _AD_BP_STRATEGY {
    AD_BP_NONE                    = 0,  // No branch predictor mitigation
    AD_BP_IBPB_ON_EXIT            = 1,  // IBPB on VM-Exit
    AD_BP_IBPB_ON_ENTRY           = 2,  // IBPB on VM-Entry
    AD_BP_STIBP                   = 3,  // STIBP (Single Thread Indirect Branch Predictor)
    AD_BP_RSB_FILL                = 4,  // Return Stack Buffer filling
    AD_BP_IBRS                    = 5,  // Indirect Branch Restricted Speculation
    AD_BP_HYBRID                  = 6,  // Combination
    AD_BP_MAX                     = 7
} AD_BP_STRATEGY;

typedef enum _AD_HIDDEN_STRUCTURE {
    AD_HIDE_VMCS                  = 0,  // VMCS regions
    AD_HIDE_EPT_TABLES            = 1,  // EPT page tables
    AD_HIDE_HV_STACK              = 2,  // Hypervisor host stacks
    AD_HIDE_HV_DATA               = 3,  // Hypervisor global data
    AD_HIDE_MSR_BITMAPS           = 4,  // MSR bitmaps
    AD_HIDE_IO_BITMAPS            = 5,  // I/O bitmaps
    AD_HIDE_CUSTOM                = 6,  // User-defined region
    AD_HIDE_MAX                   = 7
} AD_HIDDEN_STRUCTURE;

typedef enum _AD_INT_MASKING_TYPE {
    AD_MASK_TIMER                 = 0,  // Local APIC timer
    AD_MASK_IPI                   = 1,  // Inter-processor interrupts
    AD_MASK_NMI                   = 2,  // Non-maskable interrupts
    AD_MASK_SMI                   = 3,  // System Management Interrupts
    AD_MASK_MAX                   = 4
} AD_INT_MASKING_TYPE;

// ============================================================================
// Result Structures
// ============================================================================

typedef struct _AD_TSC_COMP_STATE {
    BOOLEAN Calibrated;
    BOOLEAN ScalingSupported;
    BOOLEAN ScalingActive;
    AD_TSC_COMPENSATION_MODE Mode;
    UINT64 TscFrequencyHz;
    UINT64 TscMultiplier;           // Fixed-point 16.16 (1.0 = 0x10000)
    INT64  BaseOffset;
    INT64  DynamicOffset;
    UINT64 AvgVmExitOverhead;
    UINT64 LastVmExitTsc;
    UINT64 TotalVmExitCycles;
    UINT64 VmExitCount;
    UINT64 CompensatedExits;
} AD_TSC_COMP_STATE, *PAD_TSC_COMP_STATE;

typedef struct _AD_INSTR_LATENCY {
    BOOLEAN Calibrated;
    UINT64 CpuidBaseline;
    UINT64 RdmsrBaseline;
    UINT64 WrmsrBaseline;
    UINT64 RdtscBaseline;
    UINT64 RdtscpBaseline;
    UINT64 CpuidLatencySum;
    UINT64 RdmsrLatencySum;
    UINT64 WrmsrLatencySum;
    UINT64 RdtscLatencySum;
    UINT64 CpuidCount;
    UINT64 RdmsrCount;
    UINT64 WrmsrCount;
    UINT64 RdtscCount;
    UINT64 NormalizedCount;
} AD_INSTR_LATENCY, *PAD_INSTR_LATENCY;

typedef struct _AD_CACHE_MITIGATION {
    AD_CACHE_STRATEGY Strategy;
    UINT32 CacheLineAlignment;
    BOOLEAN FlushOnVmExit;
    BOOLEAN NoFillHvPages;
    UINT32 WaysReserved;
    UINT64 ClflushCount;
    UINT64 WbinvdCount;
} AD_CACHE_MITIGATION, *PAD_CACHE_MITIGATION;

typedef struct _AD_BP_MITIGATION {
    AD_BP_STRATEGY Strategy;
    BOOLEAN IbpbOnExit;
    BOOLEAN IbpbOnEntry;
    BOOLEAN StibpActive;
    BOOLEAN RsbFillActive;
    UINT32 RsBFillDepth;
    UINT64 IbpbCount;
    UINT64 StibpTransitions;
    UINT64 RsbFillCount;
} AD_BP_MITIGATION, *PAD_BP_MITIGATION;

typedef struct _AD_INT_MASKING {
    BOOLEAN MaskTimerInterrupts;
    BOOLEAN MaskIpiInterrupts;
    BOOLEAN VirtualizeNmi;
    BOOLEAN HideSmi;
    UINT64 MaskedTimerCount;
    UINT64 MaskedIpiCount;
    UINT64 VirtualizedNmiCount;
} AD_INT_MASKING, *PAD_INT_MASKING;

typedef struct _AD_HIDDEN_ENTRY {
    AD_HIDDEN_STRUCTURE Type;
    UINT64 GpaBase;
    UINT32 PageCount;
    BOOLEAN Active;
    PVOID ShadowVa;
    UINT64 AccessCount;
} AD_HIDDEN_ENTRY, *PAD_HIDDEN_ENTRY;

typedef struct _AD_ENGINE {
    BOOLEAN Initialized;
    BOOLEAN Running;
    BOOLEAN ThreadShouldStop;
    BOOLEAN WorkerThreadValid;
    HANDLE WorkerThread;
    KEVENT StartEvent;
    KSPIN_LOCK Lock;
    AD_STEALTH_PROFILE ActiveProfile;
    AD_TSC_COMP_STATE TscComp;
    AD_INSTR_LATENCY InstrLatency;
    AD_CACHE_MITIGATION CacheMitigation;
    AD_BP_MITIGATION BpMitigation;
    AD_INT_MASKING IntMasking;
    AD_HIDDEN_ENTRY HiddenStructures[16];
    UINT32 HiddenCount;
    UINT64 TotalVmExits;
    UINT64 CacheFlushes;
    UINT64 BpSanitizations;
    UINT64 NormalizedInstructions;
    AD_STEALTH_REPORT LastReport;
} AD_ENGINE, *PAD_ENGINE;

typedef struct _AD_STEALTH_REPORT {
    // TSC Metrics
    UINT64 TscDriftMaxCycles;
    UINT64 TscDriftAvgCycles;
    double TscDriftStdDev;
    BOOLEAN TscScalingActive;
    UINT64 TscMultiplier;

    // Instruction Timing
    double CpuidTimingVariance;
    double RdmsrTimingVariance;
    double WrmsrTimingVariance;
    double RdtscTimingVariance;
    UINT64 TotalInstrMeasured;

    // Cache Impact
    double CacheMissRateBaseline;
    double CacheMissRateUnderLoad;
    double CacheImpactScore;
    UINT64 ClflushOperations;
    UINT64 WbinvdOperations;

    // Branch Predictor
    UINT64 IbpbOperations;
    UINT64 RsbFillOperations;
    double BpLeakageScore;

    // Structure Hiding
    UINT32 HiddenStructuresCount;
    UINT64 TotalHiddenAccesses;
    BOOLEAN AllStructuresHidden;

    // Overall
    BOOLEAN OverallPass;
    CHAR FailureReason[512];
    UINT64 Timestamp;
    UINT32 TestVersion;
} AD_STEALTH_REPORT, *PAD_STEALTH_REPORT;

// ============================================================================
// Constants
// ============================================================================

#define AD_CACHE_LINE_SIZE            64
#define AD_CPUID_LATENCY_BASELINE     150     // cycles
#define AD_RDMSR_LATENCY_BASELINE     80      // cycles
#define AD_WRMSR_LATENCY_BASELINE     120     // cycles
#define AD_RDTSC_LATENCY_BASELINE     30      // cycles
#define AD_RDTSCP_LATENCY_BASELINE    35      // cycles

// MSRs for branch predictor
#define MSR_IA32_TSC_ADJUST           0x3B
#define MSR_IA32_TSC_DEADLINE         0x6E0
#define MSR_IA32_TSC_AUX              0xC0000103
#define MSR_IA32_PRED_CMD             0x49     // IBPB
#define MSR_IA32_SPEC_CTRL            0x48     // IBRS/STIBP
#define MSR_IA32_APIC_BASE            0x1B
#define MSR_IA32_APIC_LVT_TIMER       0x832

// VMCS fields (VMCS_CTRL_TSC_OFFSET is defined canonically in hvdef.h)
#define VMCS_GUEST_TSC_OFFSET         0x0000680E

// ============================================================================
// API
// ============================================================================

// Initialization
NTSTATUS AntiDetectionInit(VOID);
VOID     AntiDetectionCleanup(VOID);
BOOLEAN  AntiDetectionIsRunning(VOID);

// Profile Management
NTSTATUS AntiDetectionSetProfile(AD_STEALTH_PROFILE profile);
AD_STEALTH_PROFILE AntiDetectionGetProfile(VOID);

// TSC Compensation
VOID AntiDetectionTscOnVmExit(PVCPU vcpu);
VOID AntiDetectionTscOnVmEntry(PVCPU vcpu);
UINT64 AntiDetectionGetAdjustedTsc(PVCPU vcpu);
VOID AntiDetectionSetTscCompensationMode(AD_TSC_COMPENSATION_MODE mode);

// Instruction Latency Normalization
VOID AntiDetectionNormalizeCpuid(PVCPU vcpu);
VOID AntiDetectionNormalizeRdmsr(PVCPU vcpu);
VOID AntiDetectionNormalizeWrmsr(PVCPU vcpu);
VOID AntiDetectionNormalizeRdtsc(PVCPU vcpu);

// Structure Hiding (EPT-based)
NTSTATUS AntiDetectionHideStructure(AD_HIDDEN_STRUCTURE type, UINT64 gpaBase, UINT32 pageCount);
NTSTATUS AntiDetectionUnhideStructure(AD_HIDDEN_STRUCTURE type);
BOOLEAN AntiDetectionIsStructureHidden(AD_HIDDEN_STRUCTURE type);

// Cache Mitigation
VOID AntiDetectionCacheOnVmExit(PVCPU vcpu);
VOID AntiDetectionCacheOnVmEntry(PVCPU vcpu);
VOID AntiDetectionSetCacheStrategy(AD_CACHE_STRATEGY strategy);

// Branch Predictor Mitigation
VOID AntiDetectionBpOnVmExit(PVCPU vcpu);
VOID AntiDetectionBpOnVmEntry(PVCPU vcpu);
VOID AntiDetectionSetBpStrategy(AD_BP_STRATEGY strategy);

// Interrupt Masking
VOID AntiDetectionMaskInterrupts(PVCPU vcpu);
VOID AntiDetectionUnmaskInterrupts(PVCPU vcpu);

// Testing & Reporting
NTSTATUS AntiDetectionRunFullSuite(PAD_STEALTH_REPORT report);
VOID AntiDetectionGetLastReport(PAD_STEALTH_REPORT report);
VOID AntiDetectionGetStats(PAD_STEALTH_REPORT report);

#if defined(__cplusplus)
}
#endif