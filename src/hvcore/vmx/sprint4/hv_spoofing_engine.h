// ============================================================================


// ============================================================================
#pragma once
#include "hvcore.h"
#include "ept_shadow.h"
#include "hv_vmx.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
#define SPOOF_MAX_PROFILES              8
#define SPOOF_MAX_MSR_ENTRIES           64
#define SPOOF_MAX_CPUID_LEAVES          32
#define SPOOF_MAX_CR_MASKS              16
#define SPOOF_MAX_EPT_SHADOW_PAGES      256
#define SPOOF_MAX_PCI_DEVICES           32
#define SPOOF_PROFILE_NAME_LEN          32

typedef enum _SPOOF_PROFILE_TYPE {
    SPOOF_PROFILE_STEALTH_EXTREME   = 0,
    SPOOF_PROFILE_STEALTH_BALANCED  = 1,  // Stealth with acceptable latency
    SPOOF_PROFILE_PERFORMANCE       = 2,
    SPOOF_PROFILE_CUSTOM            = 3,  // User-defined
    SPOOF_PROFILE_MAX               = 4
} SPOOF_PROFILE_TYPE;

typedef enum _SPOOF_MSR_TYPE {
    SPOOF_MSR_TSC               = 0,  // IA32_TIME_STAMP_COUNTER (0x10)
    SPOOF_MSR_APIC_BASE         = 1,  // IA32_APIC_BASE (0x1B)
    SPOOF_MSR_EFER              = 2,  // IA32_EFER (0xC0000080)
    SPOOF_MSR_PAT               = 3,  // IA32_PAT (0x277)
    SPOOF_MSR_DEBUGCTL          = 4,  // IA32_DEBUGCTL (0x1D9)
    SPOOF_MSR_PLATFORM_ID       = 5,  // IA32_PLATFORM_ID (0x17)
    SPOOF_MSR_FEATURE_CONTROL   = 6,  // IA32_FEATURE_CONTROL (0x3A)
    SPOOF_MSR_MISC_ENABLE       = 7,  // IA32_MISC_ENABLE (0x1A0)
    SPOOF_MSR_TSC_AUX           = 8,  // IA32_TSC_AUX (0xC0000103)
    SPOOF_MSR_SPEC_CTRL         = 9,  // IA32_SPEC_CTRL (0x48)
    SPOOF_MSR_PRED_CMD          = 10, // IA32_PRED_CMD (0x49)
    SPOOF_MSR_CUSTOM            = 31  // Custom MSR
} SPOOF_MSR_TYPE;

typedef enum _SPOOF_CPUID_LEAF_TYPE {
    SPOOF_CPUID_LEAF_0          = 0,  // Vendor ID / max leaf
    SPOOF_CPUID_LEAF_1          = 1,  // Version info / feature flags
    SPOOF_CPUID_LEAF_7          = 2,  // Structured Extended Feature Flags
    SPOOF_CPUID_LEAF_80000001   = 3,  // Extended feature flags
    SPOOF_CPUID_LEAF_80000002   = 4,  // Brand string part 1
    SPOOF_CPUID_LEAF_80000003   = 5,  // Brand string part 2
    SPOOF_CPUID_LEAF_80000004   = 6,  // Brand string part 3
    SPOOF_CPUID_LEAF_80000005   = 7,  // L1 cache / TLB info
    SPOOF_CPUID_LEAF_80000006   = 8,  // L2/L3 cache / TLB info
    SPOOF_CPUID_LEAF_80000007   = 9,  // Advanced power management
    SPOOF_CPUID_LEAF_80000008   = 10, // Physical/virtual address sizes
    SPOOF_CPUID_LEAF_40000000   = 11, // Hypervisor interface
    SPOOF_CPUID_LEAF_CUSTOM     = 31  // Custom leaf
} SPOOF_CPUID_LEAF_TYPE;

typedef enum _SPOOF_CR_TYPE {
    SPOOF_CR0                   = 0,  // Control Register 0
    SPOOF_CR3                   = 1,  // Control Register 3 (PDPT base)
    SPOOF_CR4                   = 2,  // Control Register 4
    SPOOF_CR8                   = 3   // TPR (x2APIC)
} SPOOF_CR_TYPE;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _SPOOF_MSR_ENTRY {
    UINT32 MsrIndex;
    UINT64 SpoofValue;
    UINT64 OriginalValue;     // Cached original
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
    BOOLEAN Active;
    SPOOF_MSR_TYPE Type;
    CHAR Description[64];
} SPOOF_MSR_ENTRY, *PSPOOF_MSR_ENTRY;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _SPOOF_CPUID_ENTRY {
    UINT32 Leaf;
    UINT32 SubLeaf;
    UINT32 EaxOut;
    UINT32 EbxOut;
    UINT32 EcxOut;
    UINT32 EdxOut;
    BOOLEAN Active;
    SPOOF_CPUID_LEAF_TYPE Type;
    CHAR Description[64];
} SPOOF_CPUID_ENTRY, *PSPOOF_CPUID_ENTRY;

// -----------------------------------------------------------------------------
// Control Register Shadowing Entry
// -----------------------------------------------------------------------------
typedef struct _SPOOF_CR_ENTRY {
    SPOOF_CR_TYPE CrType;
    UINT64 GuestValue;        // What guest sees
    UINT64 HostValue;         // What host maintains
    UINT64 ShadowMask;        // Bits to shadow (1 = shadow this bit)
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
    BOOLEAN Active;
    CHAR Description[64];
} SPOOF_CR_ENTRY, *PSPOOF_CR_ENTRY;

// -----------------------------------------------------------------------------
// EPT Shadow Page for Memory View Splitting
// -----------------------------------------------------------------------------
typedef struct _SPOOF_EPT_SHADOW_PAGE {
    UINT64 GuestGpa;          // GPA the guest accesses
    UINT64 HostGpa;           // Real GPA (hypervisor view)
    UINT64 ShadowGpa;
    UINT32 PageCount;         // Number of contiguous pages
    UINT32 Permissions;       // EPT permissions (R/W/X)
    BOOLEAN ReadRedirect;     // Redirect reads to shadow
    BOOLEAN WriteRedirect;    // Redirect writes to shadow/host
    BOOLEAN Active;
    CHAR Description[128];
} SPOOF_EPT_SHADOW_PAGE, *PSPOOF_EPT_SHADOW_PAGE;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _SPOOF_PCI_DEVICE {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubVendorId;
    UINT16 SubSystemId;
    UINT8  RevisionId;
    UINT8  ProgIf;
    UINT8  SubClass;
    UINT8  BaseClass;
    UINT16 Command;
    UINT16 Status;
    UINT32 Bar[6];            // BAR0-BAR5
    UINT32 BarMask[6];        // BAR size masks
    UINT8  InterruptLine;
    UINT8  InterruptPin;
    UINT16 MinGrant;
    UINT16 MaxLatency;
    BOOLEAN Active;
    BOOLEAN EmulateConfigSpace; // True = intercept config reads/writes
    UINT8  Bus;
    UINT8  Device;
    UINT8  Function;
    CHAR Description[128];
} SPOOF_PCI_DEVICE, *PSPOOF_PCI_DEVICE;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _SPOOF_PROFILE {
    CHAR Name[SPOOF_PROFILE_NAME_LEN];
    SPOOF_PROFILE_TYPE Type;
    BOOLEAN Active;
    

    UINT32 MsrCount;
    SPOOF_MSR_ENTRY MsrEntries[SPOOF_MAX_MSR_ENTRIES];
    

    UINT32 CpuidCount;
    SPOOF_CPUID_ENTRY CpuidEntries[SPOOF_MAX_CPUID_LEAVES];
    
    // CR Shadowing
    UINT32 CrCount;
    SPOOF_CR_ENTRY CrEntries[SPOOF_MAX_CR_MASKS];
    
    // EPT Shadow Pages
    UINT32 EptShadowCount;
    SPOOF_EPT_SHADOW_PAGE EptShadows[SPOOF_MAX_EPT_SHADOW_PAGES];
    
    // PCI Devices
    UINT32 PciDeviceCount;
    SPOOF_PCI_DEVICE PciDevices[SPOOF_MAX_PCI_DEVICES];
    
    // Latency budget (cycles) - max allowed VM-exit overhead
    UINT64 MaxLatencyBudgetCycles;
    UINT64 MaxJitterBudgetCycles;
    
    // Statistics
    UINT64 TotalInterceptions;
    UINT64 MsrInterceptions;
    UINT64 CpuidInterceptions;
    UINT64 CrInterceptions;
    UINT64 EptShadowHits;
    UINT64 PciInterceptions;
} SPOOF_PROFILE, *PSPOOF_PROFILE;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _SPOOFING_ENGINE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    
    // Active profile
    UINT32 ActiveProfileIndex;
    SPOOF_PROFILE Profiles[SPOOF_MAX_PROFILES];
    UINT32 ProfileCount;
    
    // Per-VCPU state
    PVCPU* VcpuArray;
    UINT32 VcpuCount;
    
    // Latency tracking
    UINT64 TotalVmExitCycles;
    UINT64 SpoofingVmExitCycles;
    UINT64 MaxSpoofingLatency;
    UINT64 JitterSum;
    
    // Configuration
    BOOLEAN LatencyMonitoringEnabled;
    UINT64 LatencyThresholdCycles;
    
    // PCI interception support (I/O ports + MMIO)
    BOOLEAN PciConfigSpaceInterceptEnabled;
    UINT16 PciConfigAddressPort;
    UINT16 PciConfigDataPort;
} SPOOFING_ENGINE, *PSPOOFING_ENGINE;

extern SPOOFING_ENGINE g_SpoofingEngine;

// -----------------------------------------------------------------------------
// Public API: Initialization / Cleanup
// -----------------------------------------------------------------------------
NTSTATUS SpoofingEngineInit(VOID);
VOID SpoofingEngineCleanup(VOID);
BOOLEAN SpoofingEngineIsEnabled(VOID);
VOID SpoofingEngineEnable(BOOLEAN enable);

// -----------------------------------------------------------------------------
// Public API: Profile Management
// -----------------------------------------------------------------------------
NTSTATUS SpoofingProfileCreate(PSPOOF_PROFILE* outProfile, const CHAR* name, SPOOF_PROFILE_TYPE type);
NTSTATUS SpoofingProfileActivate(UINT32 profileIndex);
VOID SpoofingProfileDeactivate(VOID);
PSPOOF_PROFILE SpoofingGetActiveProfile(VOID);
NTSTATUS SpoofingProfileClone(UINT32 srcIndex, UINT32* dstIndex, const CHAR* newName);
VOID SpoofingProfileDelete(UINT32 index);
VOID SpoofingProfileResetToDefaults(UINT32 index);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
NTSTATUS SpoofingAddMsrEntry(UINT32 profileIndex, UINT32 msrIndex, UINT64 spoofValue,
                              BOOLEAN interceptRead, BOOLEAN interceptWrite, SPOOF_MSR_TYPE type);
NTSTATUS SpoofingRemoveMsrEntry(UINT32 profileIndex, UINT32 msrIndex);
VOID SpoofingUpdateMsrValue(UINT32 profileIndex, UINT32 msrIndex, UINT64 newValue);
BOOLEAN SpoofingHandleMsrRead(PVCPU vcpu, UINT32 msrIndex, UINT64* outValue);
BOOLEAN SpoofingHandleMsrWrite(PVCPU vcpu, UINT32 msrIndex, UINT64 value);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
NTSTATUS SpoofingAddCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf,
                                UINT32 eax, UINT32 ebx, UINT32 ecx, UINT32 edx, SPOOF_CPUID_LEAF_TYPE type);
NTSTATUS SpoofingRemoveCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf);
VOID SpoofingUpdateCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf,
                               UINT32 eax, UINT32 ebx, UINT32 ecx, UINT32 edx);
VOID SpoofingHandleCpuid(PVCPU vcpu, PGUEST_REGS regs);

// -----------------------------------------------------------------------------
// Public API: CR Shadowing
// -----------------------------------------------------------------------------
NTSTATUS SpoofingAddCrEntry(UINT32 profileIndex, SPOOF_CR_TYPE crType,
                             UINT64 guestValue, UINT64 shadowMask,
                             BOOLEAN interceptRead, BOOLEAN interceptWrite);
NTSTATUS SpoofingRemoveCrEntry(UINT32 profileIndex, SPOOF_CR_TYPE crType);
VOID SpoofingHandleCrAccess(PVCPU vcpu, PGUEST_REGS regs, ULONG exitQualification);

// -----------------------------------------------------------------------------
// Public API: EPT Shadow Pages (Memory View Splitting)
// -----------------------------------------------------------------------------
NTSTATUS SpoofingAddEptShadowPage(UINT32 profileIndex, UINT64 guestGpa, UINT64 hostGpa,
                                   UINT32 pageCount, BOOLEAN readRedirect, BOOLEAN writeRedirect);
NTSTATUS SpoofingRemoveEptShadowPage(UINT32 profileIndex, UINT64 guestGpa);
BOOLEAN SpoofingHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
NTSTATUS SpoofingAddPciDevice(UINT32 profileIndex, PSPOOF_PCI_DEVICE device);
NTSTATUS SpoofingRemovePciDevice(UINT32 profileIndex, UINT8 bus, UINT8 device, UINT8 function);
BOOLEAN SpoofingHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function,
                                     UINT8 offset, UINT32* outValue, UINT32 width);
BOOLEAN SpoofingHandlePciConfigWrite(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function,
                                      UINT8 offset, UINT32 value, UINT32 width);
VOID SpoofingEnablePciInterception(BOOLEAN enable);

// -----------------------------------------------------------------------------
// Public API: Latency Monitoring
// -----------------------------------------------------------------------------
VOID SpoofingRecordLatency(UINT64 cycles);
VOID SpoofingCheckLatencyBudget(VOID);
UINT64 SpoofingGetAvgLatency(VOID);
UINT64 SpoofingGetMaxLatency(VOID);
double SpoofingGetJitterRatio(VOID);
BOOLEAN SpoofingIsWithinBudget(VOID);

// -----------------------------------------------------------------------------
// Public API: Statistics / Reporting
// -----------------------------------------------------------------------------
VOID SpoofingGetStats(PSPOOF_PROFILE profile, PUINT64 totalIntercepts, PUINT64 msrIntercepts,
                       PUINT64 cpuidIntercepts, PUINT64 crIntercepts, PUINT64 eptShadowHits,
                       PUINT64 pciIntercepts);
VOID SpoofingPrintProfile(const CHAR* prefix, PSPOOF_PROFILE profile);

// -----------------------------------------------------------------------------
// Internal: VM-Exit Handlers (called from vmexit.c)
// -----------------------------------------------------------------------------
ULONG SpoofingDispatchMsrExit(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
ULONG SpoofingDispatchCpuidExit(PVCPU vcpu, PGUEST_REGS regs);
ULONG SpoofingDispatchCrExit(PVCPU vcpu, PGUEST_REGS regs, ULONG exitQualification);
ULONG SpoofingDispatchEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual);
ULONG SpoofingDispatchIoExit(PVCPU vcpu, PGUEST_REGS regs, UINT16 port, BOOLEAN isWrite, UINT32 width);

#if defined(__cplusplus)
}
#endif