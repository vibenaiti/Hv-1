// ============================================================================

// Public API header for integration into HV Stack
// ============================================================================
#pragma once

#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Sprint 4 Test Types
// ============================================================================
typedef enum _SPRINT4_TEST_TYPE {
    SPRINT4_TEST_NONE = 0,
    SPRINT4_TEST_MSR_SPOOFING = 1,
    SPRINT4_TEST_CPUID_SPOOFING = 2,
    SPRINT4_TEST_CR_SHADOWING = 3,
    SPRINT4_TEST_EPT_SHADOW = 4,
    SPRINT4_TEST_PCI_SPOOFING = 5,
    SPRINT4_TEST_COMPOSITE = 0xFF
} SPRINT4_TEST_TYPE;

// ============================================================================

// ============================================================================
typedef enum _SPOOF_PROFILE_TYPE {
    SPOOF_PROFILE_STEALTH_EXTREME = 0,
    SPOOF_PROFILE_STEALTH_BALANCED = 1,
    SPOOF_PROFILE_PERFORMANCE = 2,
    SPOOF_PROFILE_CUSTOM = 3
} SPOOF_PROFILE_TYPE;

// ============================================================================
// Latency Statistics
// ============================================================================
typedef struct _SPRINT4_LATENCY_STATS {
    UINT64 MinCycles;
    UINT64 MaxCycles;
    UINT64 AvgCycles;
    UINT64 P50Cycles;
    UINT64 P95Cycles;
    UINT64 P99Cycles;
    double JitterRatio;
    UINT64 Count;
} SPRINT4_LATENCY_STATS, *PSPRINT4_LATENCY_STATS;

// ============================================================================

// ============================================================================
typedef struct _SPRINT4_MSR_SPOOF_RESULT {
    SPRINT4_LATENCY_STATS ReadLatency;
    SPRINT4_LATENCY_STATS WriteLatency;
    UINT64 TotalInterceptions;
    UINT64 UniqueMsrsSpoofed;
    BOOLEAN WithinBudget;
    CHAR Details[512];
} SPRINT4_MSR_SPOOF_RESULT, *PSPRINT4_MSR_SPOOF_RESULT;

// ============================================================================

// ============================================================================
typedef struct _SPRINT4_CPUID_SPOOF_RESULT {
    SPRINT4_LATENCY_STATS InterceptLatency;
    UINT64 TotalInterceptions;
    UINT64 UniqueLeavesSpoofed;
    BOOLEAN HypervisorBitHidden;
    BOOLEAN FeaturesModified;
    CHAR Details[512];
} SPRINT4_CPUID_SPOOF_RESULT, *PSPRINT4_CPUID_SPOOF_RESULT;

// ============================================================================
// CR Shadowing Result
// ============================================================================
typedef struct _SPRINT4_CR_SHADOW_RESULT {
    SPRINT4_LATENCY_STATS AccessLatency;
    UINT64 TotalInterceptions;
    UINT64 Cr0Intercepts;
    UINT64 Cr3Intercepts;
    UINT64 Cr4Intercepts;
    BOOLEAN ShadowingActive;
    BOOLEAN WithinBudget;
    CHAR Details[512];
} SPRINT4_CR_SHADOW_RESULT, *PSPRINT4_CR_SHADOW_RESULT;

// ============================================================================
// EPT Shadow Result
// ============================================================================
typedef struct _SPRINT4_EPT_SHADOW_RESULT {
    SPRINT4_LATENCY_STATS ViolationLatency;
    SPRINT4_LATENCY_STATS RemapLatency;
    UINT64 TotalViolations;
    UINT64 ShadowHits;
    UINT64 ShadowMisses;
    double ShadowHitRate;
    BOOLEAN WithinBudget;
    CHAR Details[512];
} SPRINT4_EPT_SHADOW_RESULT, *PSPRINT4_EPT_SHADOW_RESULT;

// ============================================================================

// ============================================================================
typedef struct _SPRINT4_PCI_SPOOF_RESULT {
    SPRINT4_LATENCY_STATS ConfigReadLatency;
    SPRINT4_LATENCY_STATS ConfigWriteLatency;
    UINT64 TotalInterceptions;
    UINT64 DevicesSpoofed;
    UINT64 ConfigReads;
    UINT64 ConfigWrites;
    BOOLEAN WithinBudget;
    CHAR Details[512];
} SPRINT4_PCI_SPOOF_RESULT, *PSPRINT4_PCI_SPOOF_RESULT;

// ============================================================================
// Composite Sprint 4 Report
// ============================================================================
typedef struct _SPRINT4_STRESS_REPORT {
    UINT32 ReportVersion;
    UINT64 Timestamp;
    UINT32 TestMask;
    BOOLEAN OverallPass;
    CHAR FailureReason[1024];

    SPRINT4_MSR_SPOOF_RESULT MsrSpoofing;
    SPRINT4_CPUID_SPOOF_RESULT CpuidSpoofing;
    SPRINT4_CR_SHADOW_RESULT CrShadowing;
    SPRINT4_EPT_SHADOW_RESULT EptShadow;
    SPRINT4_PCI_SPOOF_RESULT PciSpoofing;

    UINT64 TotalTestDurationMs;
    UINT64 TotalInterceptions;
    double CompositeStealthScore; // 0.0-1.0
} SPRINT4_STRESS_REPORT, *PSPRINT4_STRESS_REPORT;

// ============================================================================
// Public API
// ============================================================================

// Initialization
NTSTATUS Sprint4SpoofingInit(VOID);
VOID Sprint4SpoofingCleanup(VOID);
BOOLEAN Sprint4IsInitialized(VOID);

// Profile Management
NTSTATUS Sprint4ProfileCreate(const CHAR* name, int profileType, UINT32* outIndex);
NTSTATUS Sprint4ProfileActivate(UINT32 index);
VOID Sprint4ProfileDeactivate(VOID);
NTSTATUS Sprint4ProfileSetLatencyBudget(UINT32 index, UINT64 maxLatencyCycles, UINT64 maxJitterCycles);


NTSTATUS Sprint4AddMsrSpoof(UINT32 profileIndex, UINT32 msrIndex, UINT64 spoofValue, BOOLEAN read, BOOLEAN write);
NTSTATUS Sprint4RemoveMsrSpoof(UINT32 profileIndex, UINT32 msrIndex);
NTSTATUS Sprint4RunMsrSpoofTest(PSPRINT4_MSR_SPOOF_RESULT result);


NTSTATUS Sprint4AddCpuidSpoof(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf, 
                               UINT32 eax, UINT32 ebx, UINT32 ecx, UINT32 edx);
NTSTATUS Sprint4RemoveCpuidSpoof(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf);
NTSTATUS Sprint4RunCpuidSpoofTest(PSPRINT4_CPUID_SPOOF_RESULT result);

// CR Shadowing
NTSTATUS Sprint4AddCrShadow(UINT32 profileIndex, int crType, UINT64 guestValue, UINT64 shadowMask);
NTSTATUS Sprint4RemoveCrShadow(UINT32 profileIndex, int crType);
NTSTATUS Sprint4RunCrShadowTest(PSPRINT4_CR_SHADOW_RESULT result);

// EPT Shadow (Memory View Splitting)
NTSTATUS Sprint4AddEptShadow(UINT32 profileIndex, UINT64 guestGpa, UINT64 shadowGpa, 
                              UINT32 pageCount, BOOLEAN readRedirect, BOOLEAN writeRedirect);
NTSTATUS Sprint4RemoveEptShadow(UINT32 profileIndex, UINT64 guestGpa);
NTSTATUS Sprint4RunEptShadowTest(PSPRINT4_EPT_SHADOW_RESULT result);


NTSTATUS Sprint4AddPciDevice(UINT32 profileIndex, UINT16 vendorId, UINT16 deviceId,
                              UINT8 bus, UINT8 device, UINT8 function,
                              UINT32 bar0, UINT32 bar1, UINT32 bar2);
NTSTATUS Sprint4RemovePciDevice(UINT32 profileIndex, UINT8 bus, UINT8 device, UINT8 function);
NTSTATUS Sprint4RunPciSpoofTest(PSPRINT4_PCI_SPOOF_RESULT result);

// Composite Test
NTSTATUS Sprint4RunFullSuite(PSPRINT4_STRESS_REPORT report);

// Report Access
VOID Sprint4GetLastReport(PSPRINT4_STRESS_REPORT report);
BOOLEAN Sprint4IsRunning(VOID);

// Latency Monitoring
VOID Sprint4SetLatencyThreshold(UINT64 cycles);
BOOLEAN Sprint4IsWithinLatencyBudget(VOID);
UINT64 Sprint4GetAvgSpoofingLatency(VOID);
UINT64 Sprint4GetMaxSpoofingLatency(VOID);
double Sprint4GetSpoofingJitterRatio(VOID);

// IOCTL Codes
#define IOCTL_SPRINT4_PROFILE_CREATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x910, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_PROFILE_ACTIVATE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x911, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_PROFILE_CONFIG      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x912, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_MSR_ADD             CTL_CODE(FILE_DEVICE_UNKNOWN, 0x913, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_MSR_REMOVE          CTL_CODE(FILE_DEVICE_UNKNOWN, 0x914, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_CPUID_ADD           CTL_CODE(FILE_DEVICE_UNKNOWN, 0x915, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_CPUID_REMOVE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x916, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_CR_ADD              CTL_CODE(FILE_DEVICE_UNKNOWN, 0x917, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_CR_REMOVE           CTL_CODE(FILE_DEVICE_UNKNOWN, 0x918, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_EPT_SHADOW_ADD      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x919, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_EPT_SHADOW_REMOVE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_PCI_ADD             CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_PCI_REMOVE          CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_RUN_TEST            CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_RUN_FULL_SUITE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91E, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_GET_REPORT          CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91F, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_GET_STATS           CTL_CODE(FILE_DEVICE_UNKNOWN, 0x920, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT4_LATENCY_CONFIG      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x921, METHOD_BUFFERED, FILE_ANY_ACCESS)

#if defined(__cplusplus)
}
#endif