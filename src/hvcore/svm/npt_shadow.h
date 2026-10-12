// ============================================================================
// NPT Shadow API — AMD SVM/NPT counterpart to EPT Shadow
// Same architecture, using NPT structures and INVLPG instead of INVEPT
// ============================================================================
#ifndef NPT_SHADOW_H
#define NPT_SHADOW_H

#include "hvdef.h"
#include "npt.h"
#include "svm/svm_runtime_api.h"

// ============================================================================
// NPT Shadow Constants (mirror EPT Shadow)
// ============================================================================
#define NPT_SHADOW_MAX_PAGES        256
#define NPT_SHADOW_MAX_REGIONS      32
#define NPT_SHADOW_REGION_MAX_BYTES (64 * 1024)   // 16 pages per region
#define NPT_SHADOW_TAG              'TPSN'        // poolmon: "NSPT"

// NPT permissions (P=1, RW=1, UX=1) — 4KB entries
#define NPT_PERMS_RO                (NPT_READ | NPT_EXECUTE | NPT_MT_WB)
#define NPT_PERMS_RW                (NPT_READ | NPT_WRITE | NPT_EXECUTE | NPT_MT_WB)

typedef enum _NPT_SHADOW_TYPE {
    NPT_SHADOW_TYPE_MAC = 0,
    NPT_SHADOW_TYPE_PCI = 1,
    NPT_SHADOW_TYPE_SMBIOS = 2,
    NPT_SHADOW_TYPE_ACPI = 3,
    NPT_SHADOW_TYPE_TPM = 4
} NPT_SHADOW_TYPE;

typedef struct _NPT_SHADOW_PAGE {
    UINT64 Gpa;
    UINT64 OrigPte;
    UINT64 ShadowPte;
    PVOID ShadowVa;
    NPT_SHADOW_TYPE ShadowType;
    UINT64 DataOffset;
    UINT32 DataLength;
    UINT32 AllowRead;
    UINT32 AllowWrite;
    UINT32 AllowExec;
} NPT_SHADOW_PAGE, *PNPT_SHADOW_PAGE;

// ============================================================================
// NPT Shadow Structures (mirror EPT Shadow)
// ============================================================================
typedef struct _NPT_SHADOW_REGION {
    UINT64 GpaBase;           // GPA base of region
    UINT32 Pages;             // Number of 4KB pages
    UINT32 Locality;          // 0-4, or 0xFF for all
    NPT_SHADOW_TYPE Type;
    UINT64 MaxHits;
    volatile LONG64 Hits;
    volatile LONG Active;
} NPT_SHADOW_REGION, *PNPT_SHADOW_REGION;

typedef struct _NPT_SHADOW_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ActiveRegions;
    NPT_SHADOW_REGION Regions[NPT_SHADOW_MAX_REGIONS];
    UINT64 ShadowPagePa[NPT_SHADOW_MAX_PAGES];   // Pool of shadow pages
    PVOID  ShadowPageVa[NPT_SHADOW_MAX_PAGES];   // VA of shadow pages
    UINT32 FreePageCount;
    KSPIN_LOCK Lock;
} NPT_SHADOW_STATE, *PNPT_SHADOW_STATE;

typedef struct _NPT_SHADOW_VCPU_STATE {
    UINT32 Magic;
    UINT32 Version;
    PEPT_STATE Npt;                 // NPT uses same PEPT_STATE structure
    PNPT_SHADOW_STATE ShadowState;
    BOOLEAN ShadowActive;
    UINT64 LastViolationGpa;
    UINT64 LastViolationTime;
    UINT32 ViolationCount;
    UINT64 ShadowSwaps;
    UINT64 ShadowRestores;
    UINT64 RestoreQueueHead;  // For MTF restore tracking
    UINT64 RestoreQueueTail;
    UINT64 RestoreQueue[16];  // Circular buffer of GPAs pending restore
} NPT_SHADOW_VCPU_STATE, *PNPT_SHADOW_VCPU_STATE;

// Statistics (mirror EPT Shadow)
typedef struct _NPT_SHADOW_STATS {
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
} NPT_SHADOW_STATS, *PNPT_SHADOW_STATS;

typedef struct _NPT_SHADOW_REGION_CONFIG {
    UINT64 GpaBase;
    UINT32 Pages;
    UINT32 MaxHits;
    UINT32 Mode;  // 1=read_intercept, 2=write_intercept, 3=execute_intercept
} NPT_SHADOW_REGION_CONFIG, *PNPT_SHADOW_REGION_CONFIG;

// ============================================================================
// NPT Shadow API
// ============================================================================
extern volatile LONG g_NptShadowInitialized;
NTSTATUS NptShadowInitialize(VOID);
VOID NptShadowCleanup(VOID);
PVOID NptShadowAllocPage(VOID);
VOID NptShadowFreePage(PVOID va);
NTSTATUS NptShadowRegisterRegion(
    UINT64 gpaBase,
    UINT32 pages,
    NPT_SHADOW_TYPE type,
    const UINT8* maskedData,
    UINT64 dataOffset,
    UINT32 dataLength,
    UINT64 maxHits,
    UINT32 allowRead,
    UINT32 allowWrite,
    UINT32 allowExec
);
NTSTATUS NptShadowUnregisterRegion(UINT64 gpaBase);
NTSTATUS NptShadowUnregisterAll(VOID);
BOOLEAN NptShadowHandleViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 exitInfo1);
BOOLEAN NptShadowIsSpoofedRegion(UINT64 gpa);
VOID NptShadowGetStats(PNPT_SHADOW_STATS out);
NTSTATUS NptShadowPeekPage(UINT64 gpa, PVOID outBuffer, UINT32 outLength);
NTSTATUS NptShadowGetFirstRegion(PNPT_SHADOW_REGION outRegion);
VOID NptShadowFlushTlb(UINT64 gpa);
VOID NptShadowFlushAll(VOID);

// Per-vCPU state management
NTSTATUS NptShadowVcpuInit(PVCPU vcpu);
VOID NptShadowVcpuCleanup(PVCPU vcpu);
BOOLEAN NptShadowHandleDb(PVCPU vcpu);

// Arm all registered shadow regions on a freshly-rooted vCPU.
// Removes read permission from the original PTEs so the first guest access
// triggers an #NPF and the shadow engine swaps in the spoofed page.
VOID NptShadowArmAllRegions(PVCPU vcpu);

#endif // NPT_SHADOW_H