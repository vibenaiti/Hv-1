// ============================================================================
// hw_self_diagnostic.h — Hardware Self-Diagnostic Module
// Environment check, latency benchmark, sanity check, health report, fail-closed
// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Self-Diagnostic Constants
// ============================================================================
#define HV_SELF_DIAG_MAX_RESULTS      32

typedef enum _HV_SELF_DIAG_CHECK_TYPE {
    HV_SELF_DIAG_ENV_CHECK      = 0,  // CPUID hypervisor bit, timing variance, MSRs/ACPI
    HV_SELF_DIAG_LATENCY_BENCH  = 1,  // 10K VM-Exit/Entry cycles
    HV_SELF_DIAG_SANITY_CHECK   = 2,  // CPUID/MSR/CR masking vs VMM Transparency spec
    HV_SELF_DIAG_HEALTH_REPORT  = 3,  // EPT/Timing/TPM/VMM status + Stealth readiness
} HV_SELF_DIAG_CHECK_TYPE;

typedef enum _HV_SELF_DIAG_RESULT {
    HV_SELF_DIAG_PASS           = 0,
    HV_SELF_DIAG_WARN           = 1,
    HV_SELF_DIAG_FAIL           = 2,
    HV_SELF_DIAG_FAIL_CLOSED    = 3,  // Abort HV init
} HV_SELF_DIAG_RESULT;

typedef struct _HV_SELF_DIAG_CHECK_RESULT {
    HV_SELF_DIAG_CHECK_TYPE Type;
    HV_SELF_DIAG_RESULT Result;
    UINT64 Value;
    UINT64 Threshold;
    CHAR Description[256];
} HV_SELF_DIAG_CHECK_RESULT, *PHV_SELF_DIAG_CHECK_RESULT;

typedef struct _HV_SELF_DIAG_REPORT {
    UINT32 Magic;
    UINT32 Version;
    UINT64 Timestamp;
    BOOLEAN OverallPass;
    BOOLEAN StealthReady;
    UINT32 CheckCount;
    HV_SELF_DIAG_CHECK_RESULT Results[32];
    CHAR Summary[512];
} HV_SELF_DIAG_REPORT, *PHV_SELF_DIAG_REPORT;

// Thresholds (configurable)
typedef struct _HV_SELF_DIAG_THRESHOLDS {
    UINT32 MaxCpuidDeltaCycles;       // 100
    UINT32 MaxCpuidP99Cycles;         // 500
    UINT32 MaxTscDriftCrossCore;      // 300
    UINT32 MaxVmExitRatePerSec;       // 50000
    UINT32 MaxVmxLatencyUs;           // 50
    UINT32 MaxEptLatencyUs;           // 100
    UINT32 MaxNestedEntryLatencyUs;   // 100
    UINT64 MaxTscDriftTotal;          // 1000000
    BOOLEAN FailClosedEnabled;
} HV_SELF_DIAG_THRESHOLDS, *PHV_SELF_DIAG_THRESHOLDS;

// ============================================================================
// Self-Diagnostic API
// ============================================================================
NTSTATUS HvSelfDiagnosticGlobalInit(VOID);
VOID HvSelfDiagnosticGlobalCleanup(VOID);
BOOLEAN HvSelfDiagnosticRun(VOID);
VOID HvSelfDiagnosticGetReport(PHV_SELF_DIAG_REPORT out);
VOID HvSelfDiagnosticGetThresholds(PHV_SELF_DIAG_THRESHOLDS out);
NTSTATUS HvSelfDiagnosticSetThresholds(const HV_SELF_DIAG_THRESHOLDS* in);

// IOCTLs
#define IOCTL_HV_SELF_DIAG_RUN      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA40, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SELF_DIAG_GET_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA41, METHOD_BUFFERED, FILE_READ_DATA)

