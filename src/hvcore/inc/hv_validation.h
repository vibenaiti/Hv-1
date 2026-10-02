// ============================================================================
// hv_validation.h — System Validation & Coherence Engine (Task 8)
// Cross-module profile coherence, stress latency under load, clean shutdown
// ============================================================================
#pragma once
#include <ntddk.h>
#include "core/hvcore_types.h"
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Validation Configuration
// ============================================================================
#define HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS  10000
#define HIC_VALIDATION_MAX_MSR_ITERATIONS        5000
#define HIC_VALIDATION_MAX_MMIO_ITERATIONS       5000
#define HIC_VALIDATION_LATENCY_THRESHOLD_MULT    2  // 2x baseline = fail
#define HIC_VALIDATION_COHERENCE_VERSION         1

// ============================================================================
// Validation Result Structures
// ============================================================================

// Hypercall/MSR/MMIO Latency Stress Test Result
typedef struct _HIC_LATENCY_STRESS_RESULT {
    UINT64  HypercallBaselineCycles;
    UINT64  HypercallAvgCycles;
    UINT64  HypercallMaxCycles;
    UINT64  HypercallStdDev;
    BOOLEAN HypercallWithinThreshold;

    UINT64  MsrReadBaselineCycles;
    UINT64  MsrReadAvgCycles;
    UINT64  MsrReadMaxCycles;
    BOOLEAN MsrReadWithinThreshold;

    UINT64  MsrWriteBaselineCycles;
    UINT64  MsrWriteAvgCycles;
    UINT64  MsrWriteMaxCycles;
    BOOLEAN MsrWriteWithinThreshold;

    UINT64  MmioReadBaselineCycles;
    UINT64  MmioReadAvgCycles;
    UINT64  MmioReadMaxCycles;
    BOOLEAN MmioReadWithinThreshold;

    UINT64  MmioWriteBaselineCycles;
    UINT64  MmioWriteAvgCycles;
    UINT64  MmioWriteMaxCycles;
    BOOLEAN MmioWriteWithinThreshold;

    BOOLEAN OverallLatencyPass;
    CHAR    Details[512];
} HIC_LATENCY_STRESS_RESULT, *PHIC_LATENCY_STRESS_RESULT;

// Cross-Module Profile Coherence Result
typedef struct _HIC_SYSTEM_COHERENCE_RESULT {
    // CPU-GPU Memory Bandwidth Consistency
    BOOLEAN CpuGpuMemoryBandwidthConsistent;
    UINT64  CpuMemoryBandwidthMbps;
    UINT64  GpuMemoryBandwidthMbps;
    UINT64  BandwidthDiscrepancyPercent;

    // GPU-Monitor Timing Consistency (pixel clock vs GPU clock)
    BOOLEAN GpuMonitorTimingConsistent;
    UINT64  GpuPixelClockKhz;
    UINT64  MonitorPixelClockKhz;
    UINT64  TimingDiscrepancyPercent;

    // CPU-Network Latency Consistency (TSC vs network packet timing)
    BOOLEAN CpuNetworkTimingConsistent;
    UINT64  CpuTscFrequencyHz;
    UINT64  NetworkTimestampFrequencyHz;
    UINT64  TimingDiscrepancyPercentNet;

    // PCI Topology Consistency (bus/device/function mapping)
    BOOLEAN PciTopologyConsistent;
    UINT32  PciDeviceCount;
    UINT32  PciFunctionCount;
    CHAR    PciInconsistencyDetails[256];

    // Era Consistency (all components match selected era)
    BOOLEAN EraConsistent;
    HIC_HARDWARE_ERA ConfiguredEra;
    HIC_HARDWARE_ERA DetectedEraFromCpu;
    HIC_HARDWARE_ERA DetectedEraFromGpu;
    HIC_HARDWARE_ERA DetectedEraFromNetwork;
    HIC_HARDWARE_ERA DetectedEraFromMonitor;

    BOOLEAN OverallCoherencePass;
    CHAR    FailureReason[512];
} HIC_SYSTEM_COHERENCE_RESULT, *PHIC_SYSTEM_COHERENCE_RESULT;

// Clean Shutdown Verification Result
typedef struct _HIC_CLEAN_SHUTDOWN_RESULT {
    BOOLEAN MsrStateRestored;
    UINT32  MsrCountChecked;
    UINT32  MsrMismatches;

    BOOLEAN IoBitmapRestored;
    BOOLEAN EptStateRestored;
    UINT32  EptEntriesChecked;
    UINT32  EptMismatches;

    BOOLEAN InterceptorStateCleared;
    BOOLEAN GatekeeperStateCleared;
    BOOLEAN PeripheralSpoofStateCleared;
    BOOLEAN NetworkSpoofStateCleared;
    BOOLEAN TimingCompStateCleared;
    BOOLEAN ShadowBranchStateCleared;

    BOOLEAN ZeroTracesLeft;
    CHAR    TraceDetails[512];
} HIC_CLEAN_SHUTDOWN_RESULT, *PHIC_CLEAN_SHUTDOWN_RESULT;

// Comprehensive System Readiness Report
typedef struct _HIC_SYSTEM_READINESS_REPORT {
    HIC_LATENCY_STRESS_RESULT   LatencyStress;
    HIC_SYSTEM_COHERENCE_RESULT Coherence;
    HIC_CLEAN_SHUTDOWN_RESULT   CleanShutdown;
    BOOLEAN                     OverallSystemReady;
    CHAR                        ReadinessSummary[1024];
    UINT64                      Timestamp;
    UINT32                      ReportVersion;
} HIC_SYSTEM_READINESS_REPORT, *PHIC_SYSTEM_READINESS_REPORT;

// ============================================================================
// Public API
// ============================================================================

// Initialization
NTSTATUS HicValidationInit(VOID);
VOID     HicValidationCleanup(VOID);

// Stress Latency Tests
NTSTATUS HicValidationRunLatencyStressTest(PHIC_LATENCY_STRESS_RESULT result);

// Cross-Module Coherence Validation
NTSTATUS HicValidationRunCoherenceCheck(PHIC_SYSTEM_COHERENCE_RESULT result);

// Clean Shutdown Verification
NTSTATUS HicValidationVerifyCleanShutdown(PHIC_CLEAN_SHUTDOWN_RESULT result);

// Full System Readiness Check
NTSTATUS HicValidationGenerateReadinessReport(PHIC_SYSTEM_READINESS_REPORT report);

// Emergency Cleanup (called from fail-closed or HvStop)
NTSTATUS HicValidationEmergencyCleanup(VOID);

// ============================================================================
// Error Codes (extend HW_DIAG_FAIL_*)
// ============================================================================
#define HW_DIAG_FAIL_VALIDATION_LATENCY_HYPERCALL   0x2001
#define HW_DIAG_FAIL_VALIDATION_LATENCY_MSR         0x2002
#define HW_DIAG_FAIL_VALIDATION_LATENCY_MMIO        0x2003
#define HW_DIAG_FAIL_VALIDATION_COHERENCE_CPU_GPU   0x2010
#define HW_DIAG_FAIL_VALIDATION_COHERENCE_GPU_MON   0x2011
#define HW_DIAG_FAIL_VALIDATION_COHERENCE_CPU_NET   0x2012
#define HW_DIAG_FAIL_VALIDATION_COHERENCE_PCI       0x2013
#define HW_DIAG_FAIL_VALIDATION_COHERENCE_ERA       0x2014
#define HW_DIAG_FAIL_VALIDATION_SHUTDOWN_MSR        0x2020
#define HW_DIAG_FAIL_VALIDATION_SHUTDOWN_IO         0x2021
#define HW_DIAG_FAIL_VALIDATION_SHUTDOWN_EPT        0x2022
#define HW_DIAG_FAIL_VALIDATION_SHUTDOWN_TRACES     0x2023

#if defined(__cplusplus)
}
#endif
