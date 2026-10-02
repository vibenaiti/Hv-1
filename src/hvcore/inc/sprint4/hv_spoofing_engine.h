// ============================================================================


// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Sprint 4 Constants
// ============================================================================
#define SPRINT4_MAGIC       0x53505234  // 'SPR4'
#define SPRINT4_VERSION     1

// ============================================================================

// ============================================================================
typedef enum _SPRINT4_MODULE {
    SPRINT4_MSR_INTERCEPTION    = 0,
    SPRINT4_CPUID_VIRTUALIZATION = 1,
    SPRINT4_CR_SHADOWING        = 2,
    SPRINT4_EPT_VIEW_SPLITTING  = 3,
    SPRINT4_PCI_EMULATION       = 4,
    SPRINT4_MODULE_MAX          = 5,
} SPRINT4_MODULE;

// ============================================================================
// Profiles
// ============================================================================
typedef enum _SPRINT4_PROFILE {
    SPRINT4_PROFILE_STEALTH_EXTREME  = 0,
    SPRINT4_PROFILE_STEALTH_BALANCED = 1,
    SPRINT4_PROFILE_PERFORMANCE      = 2,
    SPRINT4_PROFILE_CUSTOM           = 3,
} SPRINT4_PROFILE;

#define SPRINT4_PROFILE_STEALTH_EXTREME_LATENCY   50000
#define SPRINT4_PROFILE_STEALTH_EXTREME_JITTER    10000
#define SPRINT4_PROFILE_STEALTH_BALANCED_LATENCY  30000
#define SPRINT4_PROFILE_STEALTH_BALANCED_JITTER   5000
#define SPRINT4_PROFILE_PERFORMANCE_LATENCY       15000
#define SPRINT4_PROFILE_PERFORMANCE_JITTER        2000

// ============================================================================
// MSR Interception
// ============================================================================
#define SPRINT4_MSR_MAX_PREDEFINED    12

typedef struct _SPRINT4_MSR_ENTRY {
    UINT32 MsrAddress;
    UINT64 FakeValue;
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
    BOOLEAN Enabled;
} SPRINT4_MSR_ENTRY, *PSPRINT4_MSR_ENTRY;

#define SPRINT4_MSR_TSC               0x00000010
#define SPRINT4_MSR_APIC_BASE         0x0000001B
#define SPRINT4_MSR_EFER              0xC0000080
#define SPRINT4_MSR_PAT               0x00000277
#define SPRINT4_MSR_DEBUGCTL          0x000001D9
#define SPRINT4_MSR_PLATFORM_ID       0x00000017
#define SPRINT4_MSR_FEATURE_CONTROL   0x0000003A
#define SPRINT4_MSR_MISC_ENABLE       0x000001A0
#define SPRINT4_MSR_TSC_AUX           0xC0000103
#define SPRINT4_MSR_SPEC_CTRL         0x00000048
#define SPRINT4_MSR_PRED_CMD          0x00000049
#define SPRINT4_MSR_CUSTOM            0xFFFFFFFF

// ============================================================================
// CPUID Virtualization
// ============================================================================
#define SPRINT4_CPUID_MAX_LEAVES      8

typedef struct _SPRINT4_CPUID_LEAF {
    UINT32 Leaf;
    UINT32 SubLeaf;
    UINT32 EaxOut;
    UINT32 EbxOut;
    UINT32 EcxOut;
    UINT32 EdxOut;
    BOOLEAN Enabled;
} SPRINT4_CPUID_LEAF, *PSPRINT4_CPUID_LEAF;

#define SPRINT4_CPUID_LEAF_0           0x00000000
#define SPRINT4_CPUID_LEAF_1           0x00000001
#define SPRINT4_CPUID_LEAF_7           0x00000007
#define SPRINT4_CPUID_LEAF_80000001    0x80000001
#define SPRINT4_CPUID_LEAF_80000002    0x80000002
#define SPRINT4_CPUID_LEAF_80000003    0x80000003
#define SPRINT4_CPUID_LEAF_80000004    0x80000004
#define SPRINT4_CPUID_LEAF_40000000    0x40000000

// ============================================================================
// CR Shadowing
// ============================================================================
#define SPRINT4_CR_MAX_SHADOWS        4

typedef struct _SPRINT4_CR_SHADOW {
    UINT32 CrNumber;
    UINT64 ShadowValue;
    UINT64 GuestValue;
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
    BOOLEAN Enabled;
} SPRINT4_CR_SHADOW, *PSPRINT4_CR_SHADOW;

#define SPRINT4_CR0                   0
#define SPRINT4_CR3                   3
#define SPRINT4_CR4                   4

// ============================================================================
// EPT Memory View Splitting
// ============================================================================
typedef struct _SPRINT4_EPT_VIEW {
    UINT64 GpaBase;
    UINT32 Pages;
    BOOLEAN GuestView;
    BOOLEAN Enabled;
} SPRINT4_EPT_VIEW, *PSPRINT4_EPT_VIEW;

#define SPRINT4_EPT_VIEW_MAX_REGIONS  16

// ============================================================================
// PCI Config Space Emulation
// ============================================================================
typedef struct _SPRINT4_PCI_EMUL_ENTRY {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubVendorId;
    UINT16 SubDeviceId;
    UINT8  RevisionId;
    UINT8  ProgIf;
    UINT8  SubClass;
    UINT8  BaseClass;
    UINT32 Bar[6];
    BOOLEAN Enabled;
} SPRINT4_PCI_EMUL_ENTRY, *PSPRINT4_PCI_EMUL_ENTRY;

#define SPRINT4_PCI_MAX_DEVICES       32

// ============================================================================
// Latency Tracking
// ============================================================================
typedef struct _SPRINT4_LATENCY_STATS {
    UINT64 TotalLatency;
    UINT64 MinLatency;
    UINT64 MaxLatency;
    UINT64 Count;
    UINT64 SumSquares;
} SPRINT4_LATENCY_STATS, *PSPRINT4_LATENCY_STATS;

typedef struct _SPRINT4_LATENCY_CONFIG {
    UINT64 BudgetCycles;
    UINT64 JitterBudget;
    BOOLEAN TrackPerOperation;
} SPRINT4_LATENCY_CONFIG, *PSPRINT4_LATENCY_CONFIG;

// ============================================================================
// Sprint 4 Global State
// ============================================================================
typedef struct _SPRINT4_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    SPRINT4_PROFILE ActiveProfile;
    UINT64 LatencyBudget;
    UINT64 JitterBudget;
    
    // Module enablement
    BOOLEAN MsrInterceptEnabled;
    BOOLEAN CpuidVirtualizationEnabled;
    BOOLEAN CrShadowingEnabled;
    BOOLEAN EptViewSplitEnabled;
    BOOLEAN PciEmulationEnabled;
    
    // Module state
    SPRINT4_MSR_ENTRY MsrEntries[12];
    SPRINT4_CPUID_LEAF CpuidLeaves[8];
    SPRINT4_CR_SHADOW CrShadows[4];
    SPRINT4_EPT_VIEW EptViews[16];
    SPRINT4_PCI_EMUL_ENTRY PciDevices[32];
    
    // Latency tracking
    SPRINT4_LATENCY_STATS MsrLatency;
    SPRINT4_LATENCY_STATS CpuidLatency;
    SPRINT4_LATENCY_STATS CrLatency;
    SPRINT4_LATENCY_STATS EptLatency;
    SPRINT4_LATENCY_STATS PciLatency;
    
    // Latency config
    SPRINT4_LATENCY_CONFIG LatencyConfig;
} SPRINT4_STATE, *PSPRINT4_STATE;

// ============================================================================
// Sprint 4 API
// ============================================================================
NTSTATUS Sprint4GlobalInit(VOID);
VOID Sprint4GlobalCleanup(VOID);
NTSTATUS Sprint4VcpuInit(PVCPU vcpu);
VOID Sprint4VcpuCleanup(PVCPU vcpu);

NTSTATUS Sprint4SetProfile(SPRINT4_PROFILE profile);
SPRINT4_PROFILE Sprint4GetProfile(VOID);

NTSTATUS Sprint4ConfigureMsrIntercept(const SPRINT4_MSR_ENTRY* entry);
NTSTATUS Sprint4ConfigureCpuidLeaf(const SPRINT4_CPUID_LEAF* leaf);
NTSTATUS Sprint4ConfigureCrShadow(const SPRINT4_CR_SHADOW* shadow);
NTSTATUS Sprint4ConfigureEptView(const SPRINT4_EPT_VIEW* view);
NTSTATUS Sprint4ConfigurePciEmulation(const SPRINT4_PCI_EMUL_ENTRY* emulation);

VOID Sprint4GetLatencyStats(SPRINT4_LATENCY_STATS* msr, SPRINT4_LATENCY_STATS* cpuid, 
                            SPRINT4_LATENCY_STATS* cr, SPRINT4_LATENCY_STATS* ept, 
                            SPRINT4_LATENCY_STATS* pci);
VOID Sprint4ResetLatencyStats(VOID);

NTSTATUS Sprint4SetLatencyConfig(const SPRINT4_LATENCY_CONFIG* config);
VOID Sprint4GetLatencyConfig(SPRINT4_LATENCY_CONFIG* config);