// ============================================================================
// Read-Only EPT interception, Shadow Pages, TLB flush, decoy injection
// ============================================================================
#ifndef EPT_SHADOW_H
#define EPT_SHADOW_H

#include "hvdef.h"
#include "ept.h"

// ============================================================================
// EPT Shadow Constants
// ============================================================================
#define EPT_SHADOW_MAX_PAGES        256
#define EPT_SHADOW_MAX_REGIONS      32
#define EPT_SHADOW_REGION_MAX_BYTES (64 * 1024)   // 16 pages per region
#define EPT_SHADOW_TAG              'DWSP'        // poolmon: "SPWD"

// EPT memory type is already shifted into bits 5:3 by ept.h.
#define EPT_PERMS_RO                (EPT_READ | EPT_EXECUTE | EPT_MT_WB)
#define EPT_PERMS_RW                (EPT_READ | EPT_WRITE | EPT_EXECUTE | EPT_MT_WB)
#define EPT_IGNORE_PAT              (1ULL << 6)

typedef enum _EPT_SHADOW_TYPE {
    EPT_SHADOW_TYPE_MAC = 0,
    EPT_SHADOW_TYPE_PCI = 1,
    EPT_SHADOW_TYPE_SMBIOS = 2,
    EPT_SHADOW_TYPE_ACPI = 3,
    EPT_SHADOW_TYPE_TPM = 4
} EPT_SHADOW_TYPE;

typedef struct _EPT_SHADOW_PAGE {
    UINT64 Gpa;
    UINT64 OrigPte;
    UINT64 ShadowPte;
    PVOID ShadowVa;
    EPT_SHADOW_TYPE ShadowType;
    UINT64 DataOffset;
    UINT32 DataLength;
    UINT32 AllowRead;
    UINT32 AllowWrite;
    UINT32 AllowExec;
} EPT_SHADOW_PAGE, *PEPT_SHADOW_PAGE;

// ============================================================================
// EPT Shadow Structures
// ============================================================================

typedef struct _EPT_SHADOW_REGION {
    UINT64 GpaBase;           // GPA base of region
    UINT32 Pages;             // Number of 4KB pages
    UINT32 Locality;          // 0-4, or 0xFF for all
    EPT_SHADOW_TYPE Type;
    UINT64 MaxHits;
    volatile LONG64 Hits;
    volatile LONG Active;
} EPT_SHADOW_REGION, *PEPT_SHADOW_REGION;

typedef struct _EPT_SHADOW_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ActiveRegions;
    EPT_SHADOW_REGION Regions[EPT_SHADOW_MAX_REGIONS];
    UINT64 ShadowPagePa[EPT_SHADOW_MAX_PAGES];   // Pool of shadow pages
    PVOID  ShadowPageVa[EPT_SHADOW_MAX_PAGES];   // VA of shadow pages
    UINT32 FreePageCount;
    // Per-vCPU state tracked in VCPU->EptShadowState (see hv_vmx.h)
} EPT_SHADOW_STATE, *PEPT_SHADOW_STATE;

typedef struct _EPT_SHADOW_VCPU_STATE {
    PEPT_STATE EptState;
    PEPT_SHADOW_STATE ShadowState;
    BOOLEAN ShadowActive;
    UINT64 LastViolationGpa;
    UINT64 LastViolationTime;
    UINT32 ViolationCount;
    UINT64 ShadowSwaps;
    UINT64 ShadowRestores;
    UINT64 RestoreQueueHead;  // For MTF restore tracking
    UINT64 RestoreQueueTail;
    UINT64 RestoreQueue[16];  // Circular buffer of GPAs pending restore
} EPT_SHADOW_VCPU_STATE, *PEPT_SHADOW_VCPU_STATE;

// Statistics
typedef struct _EPT_SHADOW_STATS {
    UINT32 Magic;
    UINT32 Version;
    UINT64 TotalViolations;
    UINT64 ReadViolations;
    UINT64 WriteViolations;
    UINT64 ExecViolations;
    UINT64 ShadowSwaps;
    UINT64 ShadowRestores;
    UINT64 TlbFlushes;
    UINT64 DecoyInjections;
    UINT64 DecoyHits;
    UINT64 PoolExhaustions;
    UINT64 AllocFailures;
    UINT64 PageCount;
    UINT64 RegionCount;
    UINT64 TotalIntercepts;
    UINT64 ReadIntercepts;
    UINT64 WriteIntercepts;
    UINT64 ExecIntercepts;
} EPT_SHADOW_STATS, *PEPT_SHADOW_STATS;

typedef struct _EPT_SHADOW_REGION_CONFIG {
    UINT64 GpaBase;
    UINT32 Pages;
    UINT32 MaxHits;
    UINT32 Mode;  // 1=read_intercept, 2=write_intercept, 3=execute_intercept
} EPT_SHADOW_REGION_CONFIG, *PEPT_SHADOW_REGION_CONFIG;

// ============================================================================
// EPT Shadow API
// ============================================================================
NTSTATUS EptShadowInitialize(VOID);
VOID EptShadowCleanup(VOID);
PVOID EptShadowAllocPage(VOID);
VOID EptShadowFreePage(PVOID va);
NTSTATUS EptShadowRegisterRegion(
    UINT64 gpaBase,
    UINT32 pages,
    EPT_SHADOW_TYPE type,
    const UINT8* maskedData,
    UINT64 dataOffset,
    UINT32 dataLength,
    UINT64 maxHits,
    UINT32 allowRead,
    UINT32 allowWrite,
    UINT32 allowExec
);
NTSTATUS EptShadowUnregisterRegion(UINT64 gpaBase);
NTSTATUS EptShadowUnregisterAll(VOID);
BOOLEAN EptShadowHandleViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qualification);
BOOLEAN EptShadowIsSpoofedRegion(UINT64 gpa);
VOID EptShadowGetStats(PEPT_SHADOW_STATS out);
VOID EptTimingCompensate(PVCPU vcpu, UINT64 exitTsc);
UINT64 EptGuestTsc(PVCPU vcpu);
VOID EptTimingInit(VOID);
VOID EptTimingCleanup(VOID);
VOID EptShadowFlushTlb(UINT64 gpa);
VOID EptShadowFlushAll(VOID);

// Per-vCPU state management
NTSTATUS EptShadowVcpuInit(PVCPU vcpu);
VOID EptShadowVcpuCleanup(PVCPU vcpu);
BOOLEAN EptShadowHandleMtf(PVCPU vcpu);

#endif // EPT_SHADOW_H