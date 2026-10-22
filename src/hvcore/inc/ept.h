// ============================================================================
// ept.h — EPT State Definition & Core Operations
// Single source of truth for EPT_STATE structure and identity-map API
// ============================================================================
#ifndef EPT_H
#define EPT_H

#include <ntddk.h>
#include "hvdef.h"
#include "core/hvcore_types.h"

// ============================================================================
// EPT State Structure (defined here, forward-declared in hvcore_types.h)
// ============================================================================
typedef struct _EPT_STATE {
    // Page table root
    UINT64  Pml4Pa;
    PVOID   Pml4;

    // PA -> VA registry for safe teardown/walk
    struct _EPT_PAGE_REC {
        UINT64 Pa;
        PVOID  Va;
    } *Registry;
    ULONG   RegistryCount;
    ULONG   RegistryCap;

    // Max GPA covered
    UINT64  MaxGpa;

    // Split state tracking
    UINT64  SplitBitmap[256];  // 1 bit per 2MB page, 256*64 = 16384 pages = 32GB

    // Statistics
    UINT64  SplitCount;
    UINT64  ViolationCount;

    // Fase 6.5e: quantas paginas de tabela NPT ficaram not-present no guest
    // (HV_NPT_HIDE_VMM; 0 = desligado).
    ULONG   HiddenVmmPages;
} EPT_STATE, *PEPT_STATE;

// EPT Page Record (for registry)
typedef struct _EPT_PAGE_REC EPT_PAGE_REC, *PEPT_PAGE_REC;

// ============================================================================
// EPT Constants
// ============================================================================
#define EPT_ENTRIES             512
#define EPT_EXECUTE             EPT_EXEC
#define EPT_MT_WC               (1ULL << 3)   // Write-combining
#define EPT_MT_WT               (4ULL << 3)   // Write-through
#define EPT_MT_WP               (5ULL << 3)   // Write-protect
#define EPT_MT_UC_MINUS         (7ULL << 3)   // UC-

#define GPA_4KB                 0x1000ULL
#define GPA_2MB                 (2ULL * 1024 * 1024)
#define GPA_1GB                 (1ULL << 30)

#define PML4_IDX(gpa)           (((gpa) >> 39) & 0x1FF)
#define PDPT_IDX(gpa)           (((gpa) >> 30) & 0x1FF)
#define PD_IDX(gpa)             (((gpa) >> 21) & 0x1FF)
#define PT_IDX(gpa)             (((gpa) >> 12) & 0x1FF)

// ============================================================================
// EPT runtime boundary
// ============================================================================
#include "ept/ept_runtime_api.h"

#endif // EPT_H