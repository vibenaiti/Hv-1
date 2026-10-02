// ============================================================================
// hv_anti_detection.h — Sprint 5: Anti-Detection & Side-Channel Mitigation
// Timing mitigation, VMM stealth, cache/branch predictor protection
// ============================================================================
#pragma once
#include "hvcore.h"
#include "ept_shadow.h"
#include "hv_vmx.h"
#include "timing_comp.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Configuration Constants
// -----------------------------------------------------------------------------
#define AD_MAX_TSC_SAMPLES            10000
#define AD_MAX_INSTR_LATENCY_SAMPLES  5000
#define AD_CACHE_LINE_SIZE            64
#define AD_CACHE_WAYS                 16
#define AD_BRANCH_PREDICTOR_ENTRIES   8192

// TSC Compensation
#define MSR_IA32_TSC_ADJUST           0x3B
#define MSR_IA32_TSC_DEADLINE         0x6E0
#define MSR_IA32_TSC_AUX              0xC0000103


// Instruction Latency Thresholds (cycles) - for normalization
#define AD_CPUID_LATENCY_BASELINE     350
#define AD_RDMSR_LATENCY_BASELINE     280
#define AD_WRMSR_LATENCY_BASELINE     420
#define AD_RDTSC_LATENCY_BASELINE     45
#define AD_RDTSCP_LATENCY_BASELINE    55

// Stealth Profile Types (extends Sprint 4)
typedef enum _AD_STEALTH_PROFILE {
    AD_PROFILE_STEALTH_EXTREME    = 0,  // Sprint 4: max stealth
    AD_PROFILE_STEALTH_BALANCED   = 1,  // Sprint 4: balanced
    AD_PROFILE_PERFORMANCE        = 2,  // Sprint 4: max perf
    AD_PROFILE_STEALTH_INVISIBLE  = 3,  // Sprint 5: ALL mitigations active
    AD_PROFILE_CUSTOM             = 4,
    AD_PROFILE_MAX                = 5
} AD_STEALTH_PROFILE;

// TSC Compensation Mode
typedef enum _AD_TSC_COMPENSATION_MODE {
    AD_TSC_COMP_NONE              = 0,  // No compensation
    AD_TSC_COMP_OFFSET_ONLY       = 1,  // Static offset
    AD_TSC_COMP_DYNAMIC_OFFSET    = 2,  // Per-VM-exit dynamic offset
    AD_TSC_COMP_SCALING           = 3,  // TSC scaling (IA32_TSC_ADJUST)
    AD_TSC_COMP_HYBRID            = 4   // Offset + scaling
} AD_TSC_COMPENSATION_MODE;

// Structure Hiding Targets
typedef enum _AD_HIDDEN_STRUCTURE {
    AD_HIDE_VMCS                  = 0,  // VMCS region
    AD_HIDE_EPT_TABLES            = 1,  // EPT PML4/PDPT/PD/PT
    AD_HIDE_MSR_BITMAPS           = 2,  // MSR permission bitmaps
    AD_HIDE_IO_BITMAPS            = 3,  // I/O permission bitmaps
    AD_HIDE_DRIVER_DATA           = 4,  // HvCore driver structures
    AD_HIDE_HYPERCALL_PAGE        = 5,  // Hypercall entry page
    AD_HIDE_CUSTOM                = 31  // Custom GPA range
} AD_HIDDEN_STRUCTURE;

// Cache Mitigation Strategy
typedef enum _AD_CACHE_STRATEGY {
    AD_CACHE_NONE                 = 0,
    AD_CACHE_LINE_ALIGN           = 1,  // Align critical data to cache lines
    AD_CACHE_WAY_PARTITION        = 2,  // Cache way partitioning (CAT)
    AD_CACHE_FLUSH_ON_EXIT        = 3,  // WBINVD/CLFLUSH on VM-exit
    AD_CACHE_NO_FILL              = 4,  // Memory type UC for HV pages
    AD_CACHE_HYBRID               = 5
} AD_CACHE_STRATEGY;

// Branch Predictor Mitigation
typedef enum _AD_BP_STRATEGY {
    AD_BP_NONE                    = 0,
    AD_BP_IBPB_ON_EXIT            = 1,  // IBPB on VM-exit
    AD_BP_IBPB_ON_ENTRY           = 2,  // IBPB on VM-entry
    AD_BP_STIBP                   = 3,  // STIBP (Single Thread Indirect Branch Predictors)
    AD_BP_RSB_FILL                = 4,  // RSB (Return Stack Buffer) filling
    AD_BP_HYBRID                  = 5
} AD_BP_STRATEGY;

// -----------------------------------------------------------------------------
// Data Structures
// -----------------------------------------------------------------------------

// TSC Compensation State
typedef struct _AD_TSC_COMPENSATION {
    AD_TSC_COMPENSATION_MODE  Mode;
    INT64                     BaseOffset;           // Static TSC offset
    INT64                     DynamicOffset;        // Accumulated dynamic offset
    UINT64                    TscMultiplier;        // Scaling ratio (1.0 = 0x10000)
    UINT64                    TscFrequencyHz;       // Measured TSC frequency
    UINT64                    LastVmExitTsc;        // Host TSC at last VM-exit
    UINT64                    TotalVmExitCycles;    // Accumulated VM-exit overhead
    UINT32                    VmExitCount;          // Number of VM-exits measured
    UINT64                    AvgVmExitOverhead;    // Average overhead per VM-exit
    BOOLEAN                   Calibrated;           // Calibration complete
    BOOLEAN                   ScalingSupported;     // CPU supports TSC scaling
    BOOLEAN                   ScalingActive;        // TSC scaling currently active
} AD_TSC_COMPENSATION, *PAD_TSC_COMPENSATION;

// Instruction Latency Normalization
typedef struct _AD_INSTR_LATENCY {
    UINT64 CpuidLatencySum;
    UINT64 RdmsrLatencySum;
    UINT64 WrmsrLatencySum;
    UINT64 RdtscLatencySum;
    UINT64 RdtscpLatencySum;
    UINT32 CpuidCount;
    UINT32 RdmsrCount;
    UINT32 WrmsrCount;
    UINT32 RdtscCount;
    UINT32 RdtscpCount;
    UINT64 CpuidBaseline;
    UINT64 RdmsrBaseline;
    UINT64 WrmsrBaseline;
    UINT64 RdtscBaseline;
    UINT64 RdtscpBaseline;
    BOOLEAN Calibrated;
} AD_INSTR_LATENCY, *PAD_INSTR_LATENCY;

// Hidden Structure Entry
typedef struct _AD_HIDDEN_ENTRY {
    AD_HIDDEN_STRUCTURE Type;
    UINT64 GpaBase;
    UINT32 PageCount;
    UINT64 ShadowGpa;             // Where real data lives
    UINT8* ShadowVa;              // VA of shadow copy
    BOOLEAN Active;
    UINT64 AccessCount;           // Number of guest accesses intercepted
} AD_HIDDEN_ENTRY, *PAD_HIDDEN_ENTRY;

// Cache Mitigation State
typedef struct _AD_CACHE_MITIGATION {
    AD_CACHE_STRATEGY Strategy;
    UINT32 CacheLineAlignment;    // Alignment in bytes (64 default)
    UINT32 WaysReserved;          // Cache ways reserved for HV (CAT)
    BOOLEAN FlushOnVmExit;        // CLFLUSH/WBINVD on VM-exit
    BOOLEAN NoFillHvPages;        // UC memory type for HV pages
    UINT64 ClflushCount;
    UINT64 WbinvdCount;
} AD_CACHE_MITIGATION, *PAD_CACHE_MITIGATION;

// Branch Predictor Mitigation State
typedef struct _AD_BP_MITIGATION {
    AD_BP_STRATEGY Strategy;
    BOOLEAN IbpbOnExit;
    BOOLEAN IbpbOnEntry;
    BOOLEAN StibpActive;
    BOOLEAN RsbFillActive;
    UINT32 RsBFillDepth;          // RSB fill depth (calls to execute)
    UINT64 IbpbCount;
    UINT64 StibpTransitions;
    UINT64 RsbFillCount;
} AD_BP_MITIGATION, *PAD_BP_MITIGATION;

// Interrupt Masking State
typedef struct _AD_INTERRUPT_MASKING {
    BOOLEAN MaskTimerInterrupts;      // Mask APIC timer during HV processing
    BOOLEAN MaskIpiInterrupts;        // Mask IPIs during HV processing
    BOOLEAN VirtualizeNmi;            // NMI virtualization
    BOOLEAN HideSmi;                  // Hide SMI from guest
    UINT64 MaskedTimerCount;
    UINT64 MaskedIpiCount;
    UINT64 VirtualizedNmiCount;
} AD_INTERRUPT_MASKING, *PAD_INTERRUPT_MASKING;

// Stealth Report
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
    UINT32 TotalInstrMeasured;

    // Cache Impact
    UINT64 CacheMissRateBaseline;
    UINT64 CacheMissRateUnderLoad;
    double CacheImpactScore;      // 0.0 = no impact, 1.0 = max impact
    UINT64 ClflushOperations;
    UINT64 WbinvdOperations;

    // Branch Predictor
    UINT64 IbpbOperations;
    UINT64 RsbFillOperations;
    double BpLeakageScore;        // Estimated leakage (0.0-1.0)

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

// Anti-Detection Engine State
typedef struct _AD_ENGINE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Running;
    AD_STEALTH_PROFILE ActiveProfile;

    // Subsystems
    AD_TSC_COMPENSATION     TscComp;
    AD_INSTR_LATENCY        InstrLatency;
    AD_HIDDEN_ENTRY         HiddenStructures[16];
    UINT32                  HiddenCount;
    AD_CACHE_MITIGATION     CacheMitigation;
    AD_BP_MITIGATION        BpMitigation;
    AD_INTERRUPT_MASKING    IntMasking;

    // Statistics
    UINT64 TotalVmExits;
    UINT64 CompensatedExits;
    UINT64 NormalizedInstructions;
    UINT64 HiddenAccesses;
    UINT64 CacheFlushes;
    UINT64 BpSanitizations;

    // Last Report
    AD_STEALTH_REPORT LastReport;
} AD_ENGINE, *PAD_ENGINE;

// -----------------------------------------------------------------------------
// External API (called from hvcore.h)
// -----------------------------------------------------------------------------
NTSTATUS AntiDetectionInit(VOID);
VOID     AntiDetectionCleanup(VOID);
NTSTATUS AntiDetectionRunFullSuite(PAD_STEALTH_REPORT report);
VOID     AntiDetectionGetLastReport(PAD_STEALTH_REPORT report);
BOOLEAN  AntiDetectionIsRunning(VOID);
NTSTATUS AntiDetectionSetProfile(AD_STEALTH_PROFILE profile);
AD_STEALTH_PROFILE AntiDetectionGetProfile(VOID);

// Configuration
VOID AntiDetectionSetTscCompensationMode(AD_TSC_COMPENSATION_MODE mode);
VOID AntiDetectionSetCacheStrategy(AD_CACHE_STRATEGY strategy);
VOID AntiDetectionSetBpStrategy(AD_BP_STRATEGY strategy);

// TSC Compensation
VOID AntiDetectionTscOnVmExit(PVCPU vcpu);
VOID AntiDetectionTscOnVmEntry(PVCPU vcpu);
UINT64 AntiDetectionGetAdjustedTsc(PVCPU vcpu);

// Instruction Latency Normalization
VOID AntiDetectionNormalizeCpuid(PVCPU vcpu);
VOID AntiDetectionNormalizeRdmsr(PVCPU vcpu);
VOID AntiDetectionNormalizeWrmsr(PVCPU vcpu);
VOID AntiDetectionNormalizeRdtsc(PVCPU vcpu);

// Structure Hiding
NTSTATUS AntiDetectionHideStructure(AD_HIDDEN_STRUCTURE type, UINT64 gpaBase, UINT32 pageCount);
NTSTATUS AntiDetectionUnhideStructure(AD_HIDDEN_STRUCTURE type);
BOOLEAN AntiDetectionIsStructureHidden(AD_HIDDEN_STRUCTURE type);

// Cache/Branch Predictor
VOID AntiDetectionCacheOnVmExit(PVCPU vcpu);
VOID AntiDetectionCacheOnVmEntry(PVCPU vcpu);
VOID AntiDetectionBpOnVmExit(PVCPU vcpu);
VOID AntiDetectionBpOnVmEntry(PVCPU vcpu);

// Interrupt Masking
VOID AntiDetectionMaskInterrupts(PVCPU vcpu);
VOID AntiDetectionUnmaskInterrupts(PVCPU vcpu);

// Statistics
VOID AntiDetectionGetStats(PAD_STEALTH_REPORT report);

#if defined(__cplusplus)
}
#endif