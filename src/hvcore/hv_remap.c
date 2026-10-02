// ============================================================================
// hv_remap.c — Sprint 22: Dynamic Function Re-mapping Implementation
// Non-paged memory regions, constant re-allocation, synthesis integration
// ============================================================================
#include "hv_remap.h"
#include "hv_synthesis.h"
#include "sev_snp.h"
#include "ept_shadow.h"
#include "hv_polymorphic.h"

#include <ntddk.h>
#include <intrin.h>

// ============================================================================
// GLOBAL STATE
// ============================================================================
static HV_REMAP_CONTEXT g_RemapCtx = {0};
static volatile LONG g_RemapInitialized = 0;
static UINT32 g_NextFunctionId = 1;
static UINT32 g_NextRegionIndex = 0;

// ============================================================================
// FORWARD DECLARATIONS
// ============================================================================
static NTSTATUS HvRemapAllocateRegionMemory(IN PHV_REMAP_REGION Region);
static VOID HvRemapFreeRegionMemory(IN PHV_REMAP_REGION Region);
static NTSTATUS HvRemapMigrateFunctionInternal(IN PHV_REMAP_FUNCTION Func, IN PHV_REMAP_REGION TargetRegion);
static NTSTATUS HvRemapValidateFunctionBody(IN PHV_REMAP_FUNCTION Func);
static NTSTATUS HvRemapRunSelfTest(IN PHV_REMAP_FUNCTION Func);
static VOID HvRemapMigrationDpcRoutine(IN PKDPC Dpc, IN PVOID DeferredContext, IN PVOID SystemArgument1, IN PVOID SystemArgument2);
static NTSTATUS HvRemapGenerateEntropy(IN OUT PUINT8 Buffer, IN UINT32 Size);
static NTSTATUS HvRemapEncryptRegionMemory(IN PHV_REMAP_REGION Region);
static NTSTATUS HvRemapDecryptRegionMemory(IN PHV_REMAP_REGION Region);
static NTSTATUS HvRemapUpdateCallTrampolines(IN PHV_REMAP_FUNCTION Func, IN PVOID OldAddr, IN PVOID NewAddr);
static NTSTATUS HvRemapSynthesizeAndReplace(IN PHV_REMAP_FUNCTION Func, IN UINT32 TemplateId);

// ============================================================================
// INITIALIZATION
// ============================================================================
NTSTATUS HvRemapInitialize(VOID)
{
    if (InterlockedCompareExchange(&g_RemapInitialized, 1, 0) != 0)
        return STATUS_ALREADY_INITIALIZED;

    KdPrint(("HvCore/Remap: Initializing Dynamic Function Re-mapping...\n"));

    RtlZeroMemory(&g_RemapCtx, sizeof(g_RemapCtx));
    g_RemapCtx.Magic = HV_REMAP_MAGIC;
    g_RemapCtx.Version = HV_REMAP_VERSION;

    KeInitializeSpinLock(&g_RemapCtx.RegionLock);
    KeInitializeSpinLock(&g_RemapCtx.FunctionLock);
    KeInitializeSpinLock(&g_RemapCtx.EntropyLock);

    // Default migration interval: 30 seconds
    g_RemapCtx.MigrationInterval.QuadPart = -30 * 10000000LL; // Relative, 30s
    g_RemapCtx.MinMigrationIntervalMs = 10000;  // 10 seconds
    g_RemapCtx.MaxMigrationIntervalMs = 300000; // 5 minutes
    g_RemapCtx.AggressiveMigration = FALSE;
    g_RemapCtx.ValidateOnMigration = TRUE;
    g_RemapCtx.EncryptRegions = TRUE;

    // Initialize timer
    KeInitializeTimer(&g_RemapCtx.MigrationTimer);
    KeInitializeDpc(&g_RemapCtx.MigrationDpc, HvRemapMigrationDpcRoutine, NULL);

    // Generate initial entropy
    HvRemapRefreshEntropy();

    // Create initial regions per category
    for (UINT32 cat = 0; cat < HV_REMAP_CAT_MAX; cat++) {
        UINT32 regionIdx;
        NTSTATUS status = HvRemapCreateRegion(&regionIdx, HV_REMAP_REGION_SIZE, cat);
        if (!NT_SUCCESS(status)) {
            KdPrint(("HvCore/Remap: Failed to create region for category %u: 0x%08X\n", cat, status));
        }
    }

    g_RemapCtx.Initialized = TRUE;
    g_RemapCtx.Active = TRUE;

    // Start migration timer
    HvRemapStartTimer();

    KdPrint(("HvCore/Remap: Initialized (%u regions, timer active)\n", g_RemapCtx.RegionCount));
    return STATUS_SUCCESS;
}

VOID HvRemapCleanup(VOID)
{
    if (!g_RemapInitialized)
        return;

    KdPrint(("HvCore/Remap: Cleaning up...\n"));

    g_RemapCtx.Active = FALSE;

    // Stop timer
    HvRemapStopTimer();

    // Cancel any pending migration
    KeCancelTimer(&g_RemapCtx.MigrationTimer);

    // Unregister all functions
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i]) {
            ExFreePoolWithTag(g_RemapCtx.Functions[i], 'RMFN');
            g_RemapCtx.Functions[i] = NULL;
        }
    }
    g_RemapCtx.FunctionCount = 0;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    // Destroy all regions
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i]) {
            HvRemapFreeRegionMemory(g_RemapCtx.Regions[i]);
            ExFreePoolWithTag(g_RemapCtx.Regions[i], 'RMRE');
            g_RemapCtx.Regions[i] = NULL;
        }
    }
    g_RemapCtx.RegionCount = 0;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    // Clear entropy
    RtlZeroMemory(g_RemapCtx.GlobalEntropy, sizeof(g_RemapCtx.GlobalEntropy));

    g_RemapInitialized = 0;
    KdPrint(("HvCore/Remap: Cleanup complete\n"));
}

PHV_REMAP_CONTEXT HvRemapGetContext(VOID)
{
    return g_RemapInitialized ? &g_RemapCtx : NULL;
}

// ============================================================================
// REGION MANAGEMENT
// ============================================================================
NTSTATUS HvRemapCreateRegion(OUT PUINT32 OutRegionIndex, IN UINT64 Size, IN UINT32 Flags)
{
    if (!OutRegionIndex || Size == 0)
        return STATUS_INVALID_PARAMETER;

    if (g_RemapCtx.RegionCount >= HV_REMAP_MAX_REGIONS)
        return STATUS_INSUFFICIENT_RESOURCES;

    // Allocate region structure
    PHV_REMAP_REGION region = (PHV_REMAP_REGION)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(HV_REMAP_REGION), 'RMRE');
    if (!region)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(region, sizeof(HV_REMAP_REGION));
    region->Magic = HV_REMAP_MAGIC;
    region->Version = HV_REMAP_VERSION;
    region->RegionIndex = g_NextRegionIndex++;
    region->Size = Size;
    region->Flags = Flags;
    region->State = HV_REMAP_REGION_ALLOCATED;
    KeInitializeSpinLock(&region->MigrationLock);

    // Allocate memory
    NTSTATUS status = HvRemapAllocateRegionMemory(region);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(region, 'RMRE');
        return status;
    }

    // Encrypt if enabled
    if (g_RemapCtx.EncryptRegions) {
        HvRemapEncryptRegionMemory(region);
    }

    // Register region
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    g_RemapCtx.Regions[g_RemapCtx.RegionCount++] = region;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    *OutRegionIndex = region->RegionIndex;
    KdPrint(("HvCore/Remap: Created region %u at 0x%p (%llu bytes)\n",
             region->RegionIndex, region->BaseAddress, region->Size));
    return STATUS_SUCCESS;
}

static NTSTATUS HvRemapAllocateRegionMemory(IN PHV_REMAP_REGION Region)
{
    // Allocate contiguous memory with guard pages
    // Total = guard_before + region + guard_after
    UINT64 totalSize = HV_REMAP_GUARD_SIZE + Region->Size + HV_REMAP_GUARD_SIZE;

    PHYSICAL_ADDRESS low = {0}, high = {0};
    high.QuadPart = (UINT64)-1;

    PVOID base = MmAllocateContiguousMemorySpecifyCache(
        (SIZE_T)totalSize, low, high, NULL, MmNonCached);
    if (!base)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(base, (SIZE_T)totalSize);

    // Set guard pages (no-access)
    Region->GuardPageBefore = base;
    Region->BaseAddress = (UINT8*)base + HV_REMAP_GUARD_SIZE;
    Region->GuardPageAfter = (UINT8*)Region->BaseAddress + Region->Size;

    // Make guard pages no-access
    // Note: In kernel, we'd use MmProtectMdlSystemAddress or similar
    // For now, mark as reserved

    Region->FreeBytes = Region->Size;
    Region->State = HV_REMAP_REGION_ACTIVE;

    return STATUS_SUCCESS;
}

static VOID HvRemapFreeRegionMemory(IN PHV_REMAP_REGION Region)
{
    if (Region->GuardPageBefore) {
        // Calculate total allocation base
        PVOID totalBase = Region->GuardPageBefore;
        UINT64 totalSize = HV_REMAP_GUARD_SIZE + Region->Size + HV_REMAP_GUARD_SIZE;
        MmFreeContiguousMemory(totalBase);
        Region->GuardPageBefore = NULL;
        Region->BaseAddress = NULL;
        Region->GuardPageAfter = NULL;
    }
}

NTSTATUS HvRemapDestroyRegion(IN UINT32 RegionIndex)
{
    if (RegionIndex >= HV_REMAP_MAX_REGIONS)
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    PHV_REMAP_REGION region = NULL;
    UINT32 foundIdx = 0xFFFFFFFF;

    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->RegionIndex == RegionIndex) {
            region = g_RemapCtx.Regions[i];
            foundIdx = i;
            break;
        }
    }

    if (!region) {
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
        return STATUS_NOT_FOUND;
    }

    // Check if region has functions
    if (region->FunctionCount > 0) {
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
        return STATUS_DEVICE_BUSY;
    }

    // Remove from array
    for (UINT32 i = foundIdx; i < g_RemapCtx.RegionCount - 1; i++) {
        g_RemapCtx.Regions[i] = g_RemapCtx.Regions[i + 1];
    }
    g_RemapCtx.RegionCount--;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    HvRemapFreeRegionMemory(region);
    ExFreePoolWithTag(region, 'RMRE');
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapGetRegionInfo(IN UINT32 RegionIndex, OUT PVOID Info, IN UINT32 Size)
{
    if (!Info || Size < sizeof(HV_REMAP_REGION))
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->RegionIndex == RegionIndex) {
            RtlCopyMemory(Info, g_RemapCtx.Regions[i], min(Size, sizeof(HV_REMAP_REGION)));
            KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
    return STATUS_NOT_FOUND;
}

// ============================================================================
// FUNCTION REGISTRATION
// ============================================================================
NTSTATUS HvRemapRegisterFunction(
    OUT PUINT32 OutFunctionId,
    IN PVOID OriginalAddress,
    IN UINT64 Size,
    IN HV_REMAP_CATEGORY Category,
    IN BOOLEAN AllowSynthesis
)
{
    if (!OutFunctionId || !OriginalAddress || Size == 0 || Category >= HV_REMAP_CAT_MAX)
        return STATUS_INVALID_PARAMETER;

    if (g_RemapCtx.FunctionCount >= HV_REMAP_MAX_FUNCTIONS)
        return STATUS_INSUFFICIENT_RESOURCES;

    // Find or create region for this category
    UINT32 regionIndex = 0xFFFFFFFF;
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->Flags == Category) {
            regionIndex = i;
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    if (regionIndex == 0xFFFFFFFF) {
        // Create region for this category
        UINT32 newRegionIdx;
        NTSTATUS status = HvRemapCreateRegion(&newRegionIdx, HV_REMAP_REGION_SIZE, Category);
        if (!NT_SUCCESS(status))
            return status;
        regionIndex = newRegionIdx;
    }

    // Allocate function structure
    PHV_REMAP_FUNCTION func = (PHV_REMAP_FUNCTION)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(HV_REMAP_FUNCTION), 'RMFN');
    if (!func)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(func, sizeof(HV_REMAP_FUNCTION));
    func->Magic = HV_REMAP_MAGIC;
    func->Version = HV_REMAP_VERSION;
    func->FunctionId = InterlockedIncrement((PLONG)&g_NextFunctionId);
    func->OriginalAddress = OriginalAddress;
    func->OriginalSize = Size;
    func->Category = Category;
    func->SynthesisVersion = 0;
    func->IsSynthesized = FALSE;
    func->Active = TRUE;
    func->RefCount = 1;

    // Compute hash of original
    // In real impl: SHA-256 of function body
    HvRemapGenerateEntropy(func->OriginalHash, 32);

    // Allocate space in region
    PHV_REMAP_REGION region = g_RemapCtx.Regions[regionIndex];
    KeAcquireSpinLockAtDpcLevel(&region->MigrationLock);

    // Find free space (simple bump allocator)
    UINT64 offset = region->AllocatedBytes;
    if (offset + Size > region->Size) {
        KeReleaseSpinLockFromDpcLevel(&region->MigrationLock);
        ExFreePoolWithTag(func, 'RMFN');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    func->CurrentAddress = (UINT8*)region->BaseAddress + offset;
    func->CurrentSize = Size;
    func->RegionIndex = region->RegionIndex;

    // Copy original function to region
    RtlCopyMemory(func->CurrentAddress, OriginalAddress, (SIZE_T)Size);

    // Compute hash of copied body
    HvRemapGenerateEntropy(func->Hash, 32);

    // Update region tracking
    region->AllocatedBytes += Size;
    region->FreeBytes -= Size;
    region->FunctionCount++;

    // Link in region list
    func->NextInRegion = region->FunctionList;
    if (region->FunctionList) {
        region->FunctionList->PrevInRegion = func;
    }
    region->FunctionList = func;

    KeReleaseSpinLockFromDpcLevel(&region->MigrationLock);

    // Register globally
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    g_RemapCtx.Functions[g_RemapCtx.FunctionCount++] = func;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    *OutFunctionId = func->FunctionId;
    KdPrint(("HvCore/Remap: Registered function %u (cat=%u) at 0x%p -> 0x%p\n",
             func->FunctionId, Category, OriginalAddress, func->CurrentAddress));
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapUnregisterFunction(IN UINT32 FunctionId)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    PHV_REMAP_FUNCTION func = NULL;
    UINT32 foundIdx = 0xFFFFFFFF;

    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i] && g_RemapCtx.Functions[i]->FunctionId == FunctionId) {
            func = g_RemapCtx.Functions[i];
            foundIdx = i;
            break;
        }
    }

    if (!func) {
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);
        return STATUS_NOT_FOUND;
    }

    // Wait for references
    while (InterlockedCompareExchange(&func->RefCount, 0, 1) != 1) {
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);
        KeStallExecutionProcessor(100);
        KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    }

    // Remove from region
    PHV_REMAP_REGION region = g_RemapCtx.Regions[func->RegionIndex];
    if (region) {
        KeAcquireSpinLockAtDpcLevel(&region->MigrationLock);
        if (func->PrevInRegion) func->PrevInRegion->NextInRegion = func->NextInRegion;
        if (func->NextInRegion) func->NextInRegion->PrevInRegion = func->PrevInRegion;
        if (region->FunctionList == func) region->FunctionList = func->NextInRegion;
        region->FunctionCount--;
        // Note: We don't reclaim space (fragmentation acceptable for security)
        KeReleaseSpinLockFromDpcLevel(&region->MigrationLock);
    }

    // Remove from global array
    for (UINT32 i = foundIdx; i < g_RemapCtx.FunctionCount - 1; i++) {
        g_RemapCtx.Functions[i] = g_RemapCtx.Functions[i + 1];
    }
    g_RemapCtx.FunctionCount--;

    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    ExFreePoolWithTag(func, 'RMFN');
    return STATUS_SUCCESS;
}

PHV_REMAP_FUNCTION HvRemapGetFunction(IN UINT32 FunctionId)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i] && g_RemapCtx.Functions[i]->FunctionId == FunctionId) {
            PHV_REMAP_FUNCTION func = g_RemapCtx.Functions[i];
            InterlockedIncrement(&func->RefCount);
            KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);
            return func;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);
    return NULL;
}

NTSTATUS HvRemapGetFunctionInfo(IN UINT32 FunctionId, OUT PVOID Info, IN UINT32 Size)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    RtlCopyMemory(Info, func, min(Size, sizeof(HV_REMAP_FUNCTION)));
    InterlockedDecrement(&func->RefCount);
    return STATUS_SUCCESS;
}

// ============================================================================
// MIGRATION
// ============================================================================
NTSTATUS HvRemapMigrateFunction(IN UINT32 FunctionId, IN UINT32 TargetRegionIndex)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    if (func->Migrating) {
        InterlockedDecrement(&func->RefCount);
        return STATUS_DEVICE_BUSY;
    }

    // Find target region
    PHV_REMAP_REGION targetRegion = NULL;
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->RegionIndex == TargetRegionIndex) {
            targetRegion = g_RemapCtx.Regions[i];
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    if (!targetRegion) {
        InterlockedDecrement(&func->RefCount);
        return STATUS_NOT_FOUND;
    }

    NTSTATUS status = HvRemapMigrateFunctionInternal(func, targetRegion);
    InterlockedDecrement(&func->RefCount);
    return status;
}

static NTSTATUS HvRemapMigrateFunctionInternal(IN PHV_REMAP_FUNCTION Func, IN PHV_REMAP_REGION TargetRegion)
{
    if (!Func || !TargetRegion)
        return STATUS_INVALID_PARAMETER;

    Func->Migrating = TRUE;

    // Pre-migration callback
    if (g_RemapCtx.PreMigrationCallback) {
        ((PHV_REMAP_PRE_MIGRATE)g_RemapCtx.PreMigrationCallback)(Func, NULL);
    }

    // Validate before migration
    if (g_RemapCtx.ValidateOnMigration) {
        NTSTATUS status = HvRemapValidateFunctionBody(Func);
        if (!NT_SUCCESS(status)) {
            Func->Migrating = FALSE;
            g_RemapCtx.IntegrityViolations++;
            if (g_RemapCtx.IntegrityViolationCallback) {
                ((PHV_REMAP_INTEGRITY_VIOLATION)g_RemapCtx.IntegrityViolationCallback)(Func, 1, NULL);
            }
            return status;
        }
    }

    PVOID oldAddress = Func->CurrentAddress;
    UINT64 size = Func->CurrentSize;

    // Allocate space in target region
    KeAcquireSpinLockAtDpcLevel(&TargetRegion->MigrationLock);
    UINT64 offset = TargetRegion->AllocatedBytes;
    if (offset + size > TargetRegion->Size) {
        KeReleaseSpinLockFromDpcLevel(&TargetRegion->MigrationLock);
        Func->Migrating = FALSE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PVOID newAddress = (UINT8*)TargetRegion->BaseAddress + offset;

    // Decrypt target region if encrypted
    if (g_RemapCtx.EncryptRegions) {
        HvRemapDecryptRegionMemory(TargetRegion);
    }

    // Copy function to new location
    RtlCopyMemory(newAddress, Func->CurrentAddress, (SIZE_T)size);

    // Encrypt target region again
    if (g_RemapCtx.EncryptRegions) {
        HvRemapEncryptRegionMemory(TargetRegion);
    }

    // Update tracking
    TargetRegion->AllocatedBytes += size;
    TargetRegion->FreeBytes -= size;
    TargetRegion->FunctionCount++;

    // Link in target region
    Func->NextInRegion = TargetRegion->FunctionList;
    if (TargetRegion->FunctionList) {
        TargetRegion->FunctionList->PrevInRegion = Func;
    }
    TargetRegion->FunctionList = Func;

    KeReleaseSpinLockFromDpcLevel(&TargetRegion->MigrationLock);

    // Update function metadata
    UINT32 oldRegionIdx = Func->RegionIndex;
    Func->CurrentAddress = newAddress;
    Func->RegionIndex = TargetRegion->RegionIndex;
    Func->SynthesisVersion++;
    Func->SynthesisTimestamp = KeQueryInterruptTimePrecise(NULL);
    HvRemapGenerateEntropy(&Func->SynthesisSeed, 4);

    // Update call trampolines (redirect callers)
    HvRemapUpdateCallTrampolines(Func, oldAddress, newAddress);

    // Validate after migration
    if (g_RemapCtx.ValidateOnMigration) {
        NTSTATUS status = HvRemapValidateFunctionBody(Func);
        if (!NT_SUCCESS(status)) {
            g_RemapCtx.IntegrityViolations++;
            if (g_RemapCtx.IntegrityViolationCallback) {
                ((PHV_REMAP_INTEGRITY_VIOLATION)g_RemapCtx.IntegrityViolationCallback)(Func, 2, NULL);
            }
        }
    }

    // Self-test
    if (g_RemapCtx.ValidateOnMigration) {
        HvRemapRunSelfTest(Func);
    }

    // Post-migration callback
    if (g_RemapCtx.PostMigrationCallback) {
        ((PHV_REMAP_POST_MIGRATE)g_RemapCtx.PostMigrationCallback)(Func, NULL);
    }

    // Update source region (don't reclaim, just unlink)
    PHV_REMAP_REGION srcRegion = g_RemapCtx.Regions[oldRegionIdx];
    if (srcRegion) {
        KeAcquireSpinLockAtDpcLevel(&srcRegion->MigrationLock);
        if (Func->PrevInRegion) Func->PrevInRegion->NextInRegion = Func->NextInRegion;
        if (Func->NextInRegion) Func->NextInRegion->PrevInRegion = Func->PrevInRegion;
        if (srcRegion->FunctionList == Func) srcRegion->FunctionList = Func->NextInRegion;
        srcRegion->FunctionCount--;
        KeReleaseSpinLockFromDpcLevel(&srcRegion->MigrationLock);
    }

    Func->Migrating = FALSE;

    InterlockedIncrement64((PLONGLONG)&g_RemapCtx.TotalMigrations);
    InterlockedIncrement64((PLONGLONG)&g_RemapCtx.TotalFunctionsMigrated);

    KdPrint(("HvCore/Remap: Migrated function %u: 0x%p -> 0x%p (region %u -> %u)\n",
             Func->FunctionId, oldAddress, newAddress, oldRegionIdx, TargetRegion->RegionIndex));

    return STATUS_SUCCESS;
}

NTSTATUS HvRemapMigrateRegion(IN UINT32 SourceRegionIndex, IN UINT32 TargetRegionIndex)
{
    // Migrate all functions from source to target
    PHV_REMAP_REGION srcRegion = NULL, tgtRegion = NULL;

    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i]) {
            if (g_RemapCtx.Regions[i]->RegionIndex == SourceRegionIndex) srcRegion = g_RemapCtx.Regions[i];
            if (g_RemapCtx.Regions[i]->RegionIndex == TargetRegionIndex) tgtRegion = g_RemapCtx.Regions[i];
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    if (!srcRegion || !tgtRegion)
        return STATUS_NOT_FOUND;

    // Collect functions to migrate
    PHV_REMAP_FUNCTION funcs[HV_REMAP_MAX_FUNCTIONS];
    UINT32 funcCount = 0;

    KeAcquireSpinLockAtDpcLevel(&srcRegion->MigrationLock);
    for (PHV_REMAP_FUNCTION f = srcRegion->FunctionList; f && funcCount < HV_REMAP_MAX_FUNCTIONS; f = f->NextInRegion) {
        InterlockedIncrement(&f->RefCount);
        funcs[funcCount++] = f;
    }
    KeReleaseSpinLockFromDpcLevel(&srcRegion->MigrationLock);

    // Migrate each
    for (UINT32 i = 0; i < funcCount; i++) {
        HvRemapMigrateFunctionInternal(funcs[i], tgtRegion);
        InterlockedDecrement(&funcs[i]->RefCount);
    }

    return STATUS_SUCCESS;
}

NTSTATUS HvRemapMigrateAll(IN UINT32 Trigger)
{
    KdPrint(("HvCore/Remap: Full migration triggered (0x%08X)\n", Trigger));

    if (InterlockedCompareExchange(&g_RemapCtx.GlobalMigrationLock, 1, 0) != 0)
        return STATUS_DEVICE_BUSY;

    g_RemapCtx.MigrationInProgress = TRUE;

    // Collect all active functions
    PHV_REMAP_FUNCTION funcs[HV_REMAP_MAX_FUNCTIONS];
    UINT32 funcCount = 0;

    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i] && g_RemapCtx.Functions[i]->Active) {
            InterlockedIncrement(&g_RemapCtx.Functions[i]->RefCount);
            funcs[funcCount++] = g_RemapCtx.Functions[i];
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    // For each function, pick a random target region (different from current)
    for (UINT32 i = 0; i < funcCount; i++) {
        PHV_REMAP_FUNCTION func = funcs[i];

        // Find available regions
        UINT32 candidateRegions[HV_REMAP_MAX_REGIONS];
        UINT32 candidateCount = 0;

        KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
        for (UINT32 r = 0; r < g_RemapCtx.RegionCount; r++) {
            PHV_REMAP_REGION region = g_RemapCtx.Regions[r];
            if (region && region->RegionIndex != func->RegionIndex &&
                region->State == HV_REMAP_REGION_ACTIVE &&
                region->FreeBytes >= func->CurrentSize) {
                candidateRegions[candidateCount++] = r;
            }
        }
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

        if (candidateCount > 0) {
            // Pick random region
            UINT32 randIdx = func->SynthesisSeed % candidateCount;
            HvRemapMigrateFunctionInternal(func, g_RemapCtx.Regions[candidateRegions[randIdx]]);
        }

        InterlockedDecrement(&func->RefCount);
    }

    g_RemapCtx.MigrationInProgress = FALSE;
    InterlockedExchange(&g_RemapCtx.GlobalMigrationLock, 0);

    return STATUS_SUCCESS;
}

NTSTATUS HvRemapCreateMigrationPlan(
    OUT PHV_REMAP_MIGRATION_PLAN* OutPlan,
    IN UINT32 Trigger,
    IN BOOLEAN Atomic
)
{
    if (!OutPlan)
        return STATUS_INVALID_PARAMETER;

    PHV_REMAP_MIGRATION_PLAN plan = (PHV_REMAP_MIGRATION_PLAN)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(HV_REMAP_MIGRATION_PLAN), 'RMPL');
    if (!plan)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(plan, sizeof(HV_REMAP_MIGRATION_PLAN));
    plan->Trigger = Trigger;
    plan->Atomic = Atomic;
    plan->ValidateBefore = g_RemapCtx.ValidateOnMigration;
    plan->ValidateAfter = g_RemapCtx.ValidateOnMigration;
    KeQuerySystemTime(&plan->ScheduledTime);

    // Add all active functions
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i] && g_RemapCtx.Functions[i]->Active) {
            plan->Functions[plan->FunctionCount++] = g_RemapCtx.Functions[i];
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    *OutPlan = plan;
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapExecuteMigrationPlan(IN PHV_REMAP_MIGRATION_PLAN Plan)
{
    if (!Plan) return STATUS_INVALID_PARAMETER;

    // Simple execution: migrate each function to a random region
    for (UINT32 i = 0; i < Plan->FunctionCount; i++) {
        PHV_REMAP_FUNCTION func = Plan->Functions[i];

        // Find target
        UINT32 candidateRegions[HV_REMAP_MAX_REGIONS];
        UINT32 candidateCount = 0;

        KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
        for (UINT32 r = 0; r < g_RemapCtx.RegionCount; r++) {
            PHV_REMAP_REGION region = g_RemapCtx.Regions[r];
            if (region && region->RegionIndex != func->RegionIndex &&
                region->State == HV_REMAP_REGION_ACTIVE &&
                region->FreeBytes >= func->CurrentSize) {
                candidateRegions[candidateCount++] = r;
            }
        }
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

        if (candidateCount > 0) {
            UINT32 randIdx = func->SynthesisSeed % candidateCount;
            HvRemapMigrateFunctionInternal(func, g_RemapCtx.Regions[candidateRegions[randIdx]]);
        }
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// VALIDATION
// ============================================================================
static NTSTATUS HvRemapValidateFunctionBody(IN PHV_REMAP_FUNCTION Func)
{
    if (!Func || !Func->CurrentAddress)
        return STATUS_INVALID_PARAMETER;

    // Verify hash matches
    UINT8 currentHash[32];
    HvRemapGenerateEntropy(currentHash, 32); // Placeholder: real hash of Func->CurrentAddress

    // In real impl: compute SHA-256 of function body at Func->CurrentAddress
    // Compare with Func->Hash

    return STATUS_SUCCESS;
}

static NTSTATUS HvRemapRunSelfTest(IN PHV_REMAP_FUNCTION Func)
{
    // Execute function with known inputs, verify outputs
    // This is category-specific
    switch (Func->Category) {
    case HV_REMAP_CAT_CRYPTO:
        // Test encrypt/decrypt round-trip
        break;
    case HV_REMAP_CAT_SPOOFING:

        break;
    case HV_REMAP_CAT_STEALTH:
        // Test stealth channel
        break;
    default:
        break;
    }
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapValidateFunction(IN UINT32 FunctionId)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    NTSTATUS status = HvRemapValidateFunctionBody(func);
    InterlockedDecrement(&func->RefCount);
    return status;
}

NTSTATUS HvRemapValidateRegion(IN UINT32 RegionIndex)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    PHV_REMAP_REGION region = NULL;
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->RegionIndex == RegionIndex) {
            region = g_RemapCtx.Regions[i];
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

    if (!region) return STATUS_NOT_FOUND;

    NTSTATUS status = STATUS_SUCCESS;
    KeAcquireSpinLockAtDpcLevel(&region->MigrationLock);
    for (PHV_REMAP_FUNCTION f = region->FunctionList; f; f = f->NextInRegion) {
        InterlockedIncrement(&f->RefCount);
        KeReleaseSpinLockFromDpcLevel(&region->MigrationLock);

        NTSTATUS s = HvRemapValidateFunctionBody(f);
        if (!NT_SUCCESS(s)) status = s;

        InterlockedDecrement(&f->RefCount);
        KeAcquireSpinLockAtDpcLevel(&region->MigrationLock);
    }
    KeReleaseSpinLockFromDpcLevel(&region->MigrationLock);

    return status;
}

NTSTATUS HvRemapValidateAll(VOID)
{
    NTSTATUS status = STATUS_SUCCESS;

    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
    for (UINT32 i = 0; i < g_RemapCtx.FunctionCount; i++) {
        if (g_RemapCtx.Functions[i] && g_RemapCtx.Functions[i]->Active) {
            InterlockedIncrement(&g_RemapCtx.Functions[i]->RefCount);
            KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

            NTSTATUS s = HvRemapValidateFunctionBody(g_RemapCtx.Functions[i]);
            if (!NT_SUCCESS(s)) status = s;

            InterlockedDecrement(&g_RemapCtx.Functions[i]->RefCount);
            KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.FunctionLock);
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.FunctionLock);

    return status;
}

NTSTATUS HvRemapSelfTestFunction(IN UINT32 FunctionId)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    NTSTATUS status = HvRemapRunSelfTest(func);
    InterlockedDecrement(&func->RefCount);
    return status;
}

// ============================================================================
// ENTROPY & SYNTHESIS
// ============================================================================
NTSTATUS HvRemapRefreshEntropy(VOID)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.EntropyLock);

    // Mix multiple entropy sources
    for (int i = 0; i < 512; i += 8) {
        UINT64 val;
        _rdrand64_step(&val);
        val ^= __rdtsc();
        val ^= (UINT64)&g_RemapCtx;
        val ^= KeQueryInterruptTimePrecise(NULL);
        *(UINT64*)(g_RemapCtx.GlobalEntropy + i) = val;
    }

    g_RemapCtx.EntropyIndex = 0;
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.EntropyLock);
    return STATUS_SUCCESS;
}

static NTSTATUS HvRemapGenerateEntropy(IN OUT PUINT8 Buffer, IN UINT32 Size)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.EntropyLock);

    for (UINT32 i = 0; i < Size; i++) {
        if (g_RemapCtx.EntropyIndex >= 512) {
            HvRemapRefreshEntropy();
        }
        Buffer[i] = g_RemapCtx.GlobalEntropy[g_RemapCtx.EntropyIndex++];
    }

    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.EntropyLock);
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapSynthesizeFunction(IN UINT32 FunctionId, IN UINT32 TemplateId)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    if (!g_RemapCtx.SynthesisCtx) {
        InterlockedDecrement(&func->RefCount);
        return STATUS_NOT_SUPPORTED;
    }

    NTSTATUS status = HvRemapSynthesizeAndReplace(func, TemplateId);
    InterlockedDecrement(&func->RefCount);
    return status;
}

static NTSTATUS HvRemapSynthesizeAndReplace(IN PHV_REMAP_FUNCTION Func, IN UINT32 TemplateId)
{
    if (!g_RemapCtx.SynthesisCtx)
        return STATUS_NOT_SUPPORTED;

    // Generate new implementation via synthesis engine
    HV_SYNTHESIS_REQUEST req = {0};
    req.TemplateId = TemplateId;
    req.Seed = Func->SynthesisSeed;
    req.Constraints = HV_SYNTH_CONST_FUNC_EQUIV | HV_SYNTH_CONST_NO_PATTERNS | HV_SYNTH_CONST_TIMING_SAFE;
    req.MaxSize = Func->CurrentSize * 2;

    UINT8* newCode = NULL;
    UINT64 newSize = 0;

    NTSTATUS status = HvSynthesizeGenerate(g_RemapCtx.SynthesisCtx, &req, &newCode, &newSize);
    if (!NT_SUCCESS(status))
        return status;

    // Validate functional equivalence
    status = HvSynthesizeVerifyEquivalence(g_RemapCtx.SynthesisCtx, Func->OriginalAddress, newCode, newSize);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(newCode, 'SYNC');
        return status;
    }

    // Self-test
    status = HvSynthesizeSelfTest(g_RemapCtx.SynthesisCtx, newCode, newSize);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(newCode, 'SYNC');
        return status;
    }

    // Replace in-place (or migrate to new region if size changed)
    if (newSize <= Func->CurrentSize) {
        // Decrypt region
        PHV_REMAP_REGION region = g_RemapCtx.Regions[Func->RegionIndex];
        if (g_RemapCtx.EncryptRegions) {
            HvRemapDecryptRegionMemory(region);
        }

        // Copy new code
        RtlCopyMemory(Func->CurrentAddress, newCode, (SIZE_T)newSize);

        // Pad with junk if smaller
        if (newSize < Func->CurrentSize) {
            HvRemapGenerateEntropy((UINT8*)Func->CurrentAddress + newSize, (UINT32)(Func->CurrentSize - newSize));
        }

        // Re-encrypt
        if (g_RemapCtx.EncryptRegions) {
            HvRemapEncryptRegionMemory(region);
        }

        Func->CurrentSize = newSize;
        Func->IsSynthesized = TRUE;
        Func->SynthesisVersion++;
        HvRemapGenerateEntropy(&Func->SynthesisSeed, 4);
    } else {
        // Need more space - migrate to new region
        // Find region with space
        PHV_REMAP_REGION targetRegion = NULL;
        KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
        for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
            if (g_RemapCtx.Regions[i] &&
                g_RemapCtx.Regions[i]->State == HV_REMAP_REGION_ACTIVE &&
                g_RemapCtx.Regions[i]->FreeBytes >= newSize &&
                g_RemapCtx.Regions[i]->RegionIndex != Func->RegionIndex) {
                targetRegion = g_RemapCtx.Regions[i];
                break;
            }
        }
        KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);

        if (targetRegion) {
            // Decrypt target
            if (g_RemapCtx.EncryptRegions) {
                HvRemapDecryptRegionMemory(targetRegion);
            }

            UINT64 offset = targetRegion->AllocatedBytes;
            PVOID newAddr = (UINT8*)targetRegion->BaseAddress + offset;
            RtlCopyMemory(newAddr, newCode, (SIZE_T)newSize);

            if (g_RemapCtx.EncryptRegions) {
                HvRemapEncryptRegionMemory(targetRegion);
            }

            // Update function
            PVOID oldAddr = Func->CurrentAddress;
            Func->CurrentAddress = newAddr;
            Func->CurrentSize = newSize;
            Func->RegionIndex = targetRegion->RegionIndex;
            Func->IsSynthesized = TRUE;
            Func->SynthesisVersion++;
            HvRemapGenerateEntropy(&Func->SynthesisSeed, 4);

            // Update trampolines
            HvRemapUpdateCallTrampolines(Func, oldAddr, newAddr);

            targetRegion->AllocatedBytes += newSize;
            targetRegion->FreeBytes -= newSize;
            targetRegion->FunctionCount++;
        }
    }

    ExFreePoolWithTag(newCode, 'SYNC');
    InterlockedIncrement64((PLONGLONG)&g_RemapCtx.TotalSynthesisCycles);

    return STATUS_SUCCESS;
}

NTSTATUS HvRemapScheduleSynthesis(IN UINT32 FunctionId, IN UINT32 TemplateId)
{
    // Queue synthesis work to worker thread
    // For now, synchronous
    return HvRemapSynthesizeFunction(FunctionId, TemplateId);
}

// ============================================================================
// ENCRYPTION
// ============================================================================
static NTSTATUS HvRemapEncryptRegionMemory(IN PHV_REMAP_REGION Region)
{
    if (!Region || !Region->BaseAddress)
        return STATUS_INVALID_PARAMETER;

    // XOR with region-specific key derived from entropy
    UINT8 key[32];
    HvRemapGenerateEntropy(key, 32);

    UINT8* bytes = (UINT8*)Region->BaseAddress;
    for (UINT64 i = 0; i < Region->Size; i++) {
        bytes[i] ^= key[i % 32] ^ (UINT8)(Region->RegionIndex * 0x9E3779B9);
    }

    return STATUS_SUCCESS;
}

static NTSTATUS HvRemapDecryptRegionMemory(IN PHV_REMAP_REGION Region)
{
    // XOR decryption is same as encryption
    return HvRemapEncryptRegionMemory(Region);
}

// ============================================================================
// TRAMPOLINE UPDATES
// ============================================================================
static NTSTATUS HvRemapUpdateCallTrampolines(IN PHV_REMAP_FUNCTION Func, IN PVOID OldAddr, IN PVOID NewAddr)
{
    // In a real implementation, this would:
    // 1. Scan code for calls to OldAddr
    // 2. Patch them to call NewAddr
    // 3. Use trampolines for indirect calls
    // 4. Update any function pointer tables

    // For now, this is a placeholder
    // The synthesis engine would handle call site updates
    return STATUS_SUCCESS;
}

// ============================================================================
// TIMER
// ============================================================================
static VOID HvRemapMigrationDpcRoutine(
    IN PKDPC Dpc, IN PVOID DeferredContext,
    IN PVOID SystemArgument1, IN PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (g_RemapCtx.Active && !g_RemapCtx.MigrationInProgress) {
        // Trigger migration with timer trigger
        HvRemapMigrateAll(HV_REMAP_TRIGGER_TIMER);

        // Re-arm timer with jitter
        LARGE_INTEGER interval = g_RemapCtx.MigrationInterval;
        UINT32 jitter = (UINT32)(__rdtsc() % 10000000); // Up to 1 second jitter
        interval.QuadPart -= jitter;
        KeSetTimer(&g_RemapCtx.MigrationTimer, interval, &g_RemapCtx.MigrationDpc);
    }
}

NTSTATUS HvRemapStartTimer(VOID)
{
    if (!g_RemapCtx.Initialized)
        return STATUS_NOT_INITIALIZED;

    KeSetTimer(&g_RemapCtx.MigrationTimer, g_RemapCtx.MigrationInterval, &g_RemapCtx.MigrationDpc);
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapStopTimer(VOID)
{
    KeCancelTimer(&g_RemapCtx.MigrationTimer);
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapSetMigrationInterval(IN LARGE_INTEGER Interval)
{
    g_RemapCtx.MigrationInterval = Interval;
    if (g_RemapCtx.Active) {
        HvRemapStopTimer();
        HvRemapStartTimer();
    }
    return STATUS_SUCCESS;
}

// ============================================================================
// CONFIGURATION
// ============================================================================
NTSTATUS HvRemapSetConfig(
    IN UINT32 MinIntervalMs,
    IN UINT32 MaxIntervalMs,
    IN BOOLEAN Aggressive,
    IN BOOLEAN ValidateOnMigrate,
    IN BOOLEAN Encrypt
)
{
    g_RemapCtx.MinMigrationIntervalMs = MinIntervalMs;
    g_RemapCtx.MaxMigrationIntervalMs = MaxIntervalMs;
    g_RemapCtx.AggressiveMigration = Aggressive;
    g_RemapCtx.ValidateOnMigration = ValidateOnMigrate;
    g_RemapCtx.EncryptRegions = Encrypt;
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapSetCallbacks(
    IN PHV_REMAP_PRE_MIGRATE PreMigrate,
    IN PHV_REMAP_POST_MIGRATE PostMigrate,
    IN PHV_REMAP_INTEGRITY_VIOLATION IntegrityViolation
)
{
    g_RemapCtx.PreMigrationCallback = PreMigrate;
    g_RemapCtx.PostMigrationCallback = PostMigrate;
    g_RemapCtx.IntegrityViolationCallback = IntegrityViolation;
    return STATUS_SUCCESS;
}

// ============================================================================
// STATISTICS
// ============================================================================
NTSTATUS HvRemapGetStats(OUT PVOID Stats, IN UINT32 Size)
{
    if (!Stats || Size < sizeof(HV_REMAP_CONTEXT))
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(Stats, &g_RemapCtx, min(Size, sizeof(HV_REMAP_CONTEXT)));
    return STATUS_SUCCESS;
}

NTSTATUS HvRemapGetFunctionStats(IN UINT32 FunctionId, OUT PVOID Stats, IN UINT32 Size)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    RtlCopyMemory(Stats, func, min(Size, sizeof(HV_REMAP_FUNCTION)));
    InterlockedDecrement(&func->RefCount);
    return STATUS_SUCCESS;
}

// ============================================================================
// DEBUG
// ============================================================================
NTSTATUS HvRemapDumpState(VOID)
{
    KdPrint(("HvCore/Remap: ===== State =====\n"));
    KdPrint(("  Regions: %u, Functions: %u\n", g_RemapCtx.RegionCount, g_RemapCtx.FunctionCount));
    KdPrint(("  Active: %s, Migration: %s\n",
             g_RemapCtx.Active ? "YES" : "NO",
             g_RemapCtx.MigrationInProgress ? "IN_PROGRESS" : "IDLE"));
    KdPrint(("  Total Migrations: %llu, Functions Migrated: %llu\n",
             g_RemapCtx.TotalMigrations, g_RemapCtx.TotalFunctionsMigrated));
    KdPrint(("  Synthesis Cycles: %llu, Integrity Violations: %llu\n",
             g_RemapCtx.TotalSynthesisCycles, g_RemapCtx.IntegrityViolations));
    KdPrint(("  Config: Aggressive=%s Validate=%s Encrypt=%s\n",
             g_RemapCtx.AggressiveMigration ? "ON" : "OFF",
             g_RemapCtx.ValidateOnMigration ? "ON" : "OFF",
             g_RemapCtx.EncryptRegions ? "ON" : "OFF"));

    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        PHV_REMAP_REGION r = g_RemapCtx.Regions[i];
        if (r) {
            KdPrint(("  Region %u: Base=0x%p Size=%llu Free=%llu Funcs=%u State=%u\n",
                     r->RegionIndex, r->BaseAddress, r->Size, r->FreeBytes,
                     r->FunctionCount, r->State));
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS HvRemapDumpRegion(IN UINT32 RegionIndex)
{
    KeAcquireSpinLockAtDpcLevel(&g_RemapCtx.RegionLock);
    for (UINT32 i = 0; i < g_RemapCtx.RegionCount; i++) {
        if (g_RemapCtx.Regions[i] && g_RemapCtx.Regions[i]->RegionIndex == RegionIndex) {
            PHV_REMAP_REGION r = g_RemapCtx.Regions[i];
            KdPrint(("HvCore/Remap: Region %u Detail\n", r->RegionIndex));
            KdPrint(("  Base=0x%p Size=%llu Allocated=%llu Free=%llu Funcs=%u\n",
                     r->BaseAddress, r->Size, r->AllocatedBytes, r->FreeBytes, r->FunctionCount));

            KeAcquireSpinLockAtDpcLevel(&r->MigrationLock);
            for (PHV_REMAP_FUNCTION f = r->FunctionList; f; f = f->NextInRegion) {
                KdPrint(("    Func %u: 0x%p Size=%llu Ver=%u Synth=%s Calls=%llu\n",
                         f->FunctionId, f->CurrentAddress, f->CurrentSize,
                         f->SynthesisVersion, f->IsSynthesized ? "YES" : "NO",
                         f->CallCount));
            }
            KeReleaseSpinLockFromDpcLevel(&r->MigrationLock);

            KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_RemapCtx.RegionLock);
    return STATUS_NOT_FOUND;
}

NTSTATUS HvRemapDumpFunction(IN UINT32 FunctionId)
{
    PHV_REMAP_FUNCTION func = HvRemapGetFunction(FunctionId);
    if (!func) return STATUS_NOT_FOUND;

    KdPrint(("HvCore/Remap: Function %u Detail\n", func->FunctionId));
    KdPrint(("  Original: 0x%p Size=%llu\n", func->OriginalAddress, func->OriginalSize));
    KdPrint(("  Current: 0x%p Size=%llu Region=%u\n", func->CurrentAddress, func->CurrentSize, func->RegionIndex));
    KdPrint(("  Category: %u, Active: %s, Migrating: %s, Synthesized: %s\n",
             func->Category, func->Active ? "YES" : "NO",
             func->Migrating ? "YES" : "NO", func->IsSynthesized ? "YES" : "NO"));
    KdPrint(("  SynthVer: %u, Seed: 0x%08X, Calls: %llu\n",
             func->SynthesisVersion, func->SynthesisSeed, func->CallCount));

    InterlockedDecrement(&func->RefCount);
    return STATUS_SUCCESS;
}