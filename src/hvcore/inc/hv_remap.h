// ============================================================================
// hv_remap.h — Dynamic Function Re-mapping
// Non-paged RWX regions, 8 categories, constant migration, trampolines
// ============================================================================
#pragma once

#include "hvcore.h"

// ============================================================================
// Re-mapping Constants
// ============================================================================
#define HV_REMAP_MAGIC         0x52454D41  // 'REMA'
#define HV_REMAP_VERSION       1

#define HV_REMAP_MAX_REGIONS     64
#define HV_REMAP_MAX_FUNCTIONS   256
#define HV_REMAP_CATEGORIES      8

// Function Categories
#define HV_REMAP_CAT_CRYPTO      0
#define HV_REMAP_CAT_MEMORY      1
#define HV_REMAP_CAT_NETWORK     2
#define HV_REMAP_CAT_STORAGE     3
#define HV_REMAP_CAT_TIMING      3
#define HV_REMAP_CAT_INTELLIGENCE 4
#define HV_REMAP_CAT_STEALTH     5
#define HV_REMAP_CAT_CUSTOM      7

#define HV_REMAP_TRAMPOLINE_SIZE  32
#define HV_REMAP_MIGRATION_INTERVAL_MS  1000

// ============================================================================
// Re-mapping Structures
// ============================================================================
typedef struct _HV_REMAP_REGION {
    UINT64 Pa;
    PVOID Va;
    UINT32 Size;
    UINT32 Category;
    UINT32 Attributes;  // RWX
    BOOLEAN Active;
    UINT64 LastMigration;
    UINT64 MigrationCount;
} HV_REMAP_REGION, *PHV_REMAP_REGION;

typedef struct _HV_REMAP_FUNCTION {
    UINT64 OriginalPa;
    PVOID OriginalVa;
    UINT64 CurrentPa;
    PVOID CurrentVa;
    UINT32 Size;
    UINT32 Category;
    PVOID TrampolineVa;
    UINT64 LastMigration;
    UINT64 MigrationCount;
    BOOLEAN Migrating;
    BOOLEAN Active;
    KSPIN_LOCK Lock;
} HV_REMAP_FUNCTION, *PHV_REMAP_FUNCTION;

typedef struct _HV_REMAP_REGION_STATE {
    UINT64 Pa;
    PVOID Va;
    UINT32 Size;
    UINT32 Category;
    UINT32 Attributes;
    BOOLEAN Active;
    UINT64 LastMigration;
    UINT64 MigrationCount;
    KSPIN_LOCK Lock;
} HV_REMAP_REGION_STATE, *PHV_REMAP_REGION_STATE;

typedef struct _HV_REMAP_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    
    // Regions
    struct {
        UINT64 Pa;
        PVOID Va;
        UINT32 Size;
        UINT32 Category;
        UINT32 Attributes;
        BOOLEAN Active;
        UINT64 LastMigration;
        UINT64 MigrationCount;
    } Regions[64];
    UINT32 RegionCount;
    
    // Functions
    struct {
        UINT64 OriginalPa;
        PVOID OriginalVa;
        UINT64 CurrentPa;
        PVOID CurrentVa;
        UINT32 Size;
        UINT32 Category;
        PVOID TrampolineVa;
        UINT64 LastMigration;
        UINT64 MigrationCount;
        BOOLEAN Migrating;
        BOOLEAN Active;
        KSPIN_LOCK Lock;
    } Functions[256];
    UINT32 FunctionCount;
    
    // Migration timer
    UINT64 MigrationIntervalMs;
    UINT64 LastMigrationCycle;
    UINT32 FunctionsMigratedPerCycle;
    BOOLEAN MigrationEnabled;
    
    // Integrity
    UINT64 IntegrityCheckInterval;
    UINT64 LastIntegrityCheck;
    UINT32 IntegrityFailures;
    
    // Synthesis-driven remapping
    BOOLEAN SynthesisDriven;
    UINT64 LastSynthesisMigration;
    
    KSPIN_LOCK GlobalLock;
} HV_REMAP_STATE, *PHV_REMAP_STATE;

typedef struct _HV_REMAP_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT64 MigrationIntervalMs;
    UINT32 FunctionsMigratedPerCycle;
    BOOLEAN MigrationEnabled;
    BOOLEAN SynthesisDriven;
    UINT32 IntegrityCheckIntervalMs;
    UINT32 MaxFunctionsPerCategory[8];
} HV_REMAP_CONFIG, *PHV_REMAP_CONFIG;

// ============================================================================
// Re-mapping API
// ============================================================================
NTSTATUS HvRemapGlobalInit(VOID);
VOID HvRemapGlobalCleanup(VOID);
NTSTATUS HvRemapVcpuInit(PVCPU vcpu);
VOID HvRemapVcpuCleanup(PVCPU vcpu);

NTSTATUS HvRemapCreateRegion(PVCPU vcpu, UINT64 pa, PVOID va, UINT32 size, UINT32 category, UINT32 attributes, PHV_REMAP_REGION* outRegion);
NTSTATUS HvRemapDestroyRegion(PVCPU vcpu, PHV_REMAP_REGION region);
NTSTATUS HvRemapRegisterFunction(PVCPU vcpu, UINT64 originalPa, PVOID originalVa, UINT32 size, UINT32 category, PHV_REMAP_FUNCTION* outFunction);
NTSTATUS HvRemapUnregisterFunction(PHV_REMAP_FUNCTION function);
NTSTATUS HvRemapMigrateFunction(PHV_REMAP_FUNCTION function);
NTSTATUS HvRemapMigrateRegion(PHV_REMAP_REGION region);
NTSTATUS HvRemapMigrateAll(VOID);

NTSTATUS HvRemapRegisterFunctionForMigration(PVCPU vcpu, PVOID functionVa, UINT32 size, UINT32 category, PVOID trampolineVa);
NTSTATUS HvRemapMigrateFunctionNow(PVCPU vcpu, PVOID functionVa);
NTSTATUS HvRemapValidateIntegrity(PVCPU vcpu);

VOID HvRemapSetConfig(const HV_REMAP_CONFIG* config);
VOID HvRemapGetConfig(PHV_REMAP_CONFIG out);
VOID HvRemapGetState(PHV_REMAP_STATE out);
VOID HvRemapTriggerMigrationCycle(VOID);

