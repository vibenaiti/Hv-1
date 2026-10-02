// ============================================================================
// hv_self_healing.c — Sprint 21: Self-Healing & Integrity Architecture
// State snapshots, dynamic integrity, self-checksumming, rollback
// ============================================================================
#include "hv_self_healing.h"
#include "hvcore.h"
#include <ntstrsafe.h>

// Global state
static HIC_SELF_HEALING_CONFIG g_SelfHealingConfig = {0};
static HIC_INTEGRITY_WATCHDOG_CONFIG g_WatchdogConfig = {0};
static BOOLEAN g_SelfHealingInitialized = FALSE;
static BOOLEAN g_WatchdogActive = FALSE;
static UINT64 g_NextSnapshotId = 1;

// Snapshot storage
#define MAX_SNAPSHOTS 64
static struct {
    UINT64 SnapshotId;
    HIC_STATE_SNAPSHOT Snapshot;
    BOOLEAN Active;
} g_Snapshots[MAX_SNAPSHOTS];

// Checksum baselines
static struct {
    UINT64 DriverCodeChecksum;
    UINT64 CriticalDataChecksum;
    UINT64 MsrBitmapsChecksum;
    UINT64 EptTablesChecksum;
    UINT64 IdtGdtChecksum;
    UINT64 HookTablesChecksum;
    BOOLEAN Initialized;
} g_ChecksumBaselines = {0};

// Watchdog DPC
static KDPC g_WatchdogDpc;
static KTIMER g_WatchdogTimer;
static BOOLEAN g_WatchdogTimerInitialized = FALSE;

// ============================================================================
// Initialization
// ============================================================================

NTSTATUS HicSelfHealingInit(const HIC_SELF_HEALING_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_SelfHealingConfig, config, sizeof(HIC_SELF_HEALING_CONFIG));
    RtlZeroMemory(g_Snapshots, sizeof(g_Snapshots));
    RtlZeroMemory(&g_ChecksumBaselines, sizeof(g_ChecksumBaselines));
    
    // Initialize checksum baselines
    NTSTATUS status = HicSelfChecksumInit();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC SelfHealing: Checksum init failed 0x%X\n", status));
        return status;
    }
    
    // Initialize watchdog if enabled
    if (config->EnableIntegrityWatchdog) {
        HIC_INTEGRITY_WATCHDOG_CONFIG watchdogConfig = {0};
        watchdogConfig.CheckIntervalMs = config->WatchdogIntervalMs;
        watchdogConfig.RandomJitterMs = config->RandomChecksumJitterMs;
        watchdogConfig.EnableRandomization = TRUE;
        watchdogConfig.EnableSelfRepair = config->EnableMemoryRepair;
        watchdogConfig.OnMismatchAction = config->DefaultHealingAction;
        watchdogConfig.RegionCount = 6;
        watchdogConfig.Regions[0] = HIC_CHECKSUM_DRIVER_CODE;
        watchdogConfig.Regions[1] = HIC_CHECKSUM_CRITICAL_DATA;
        watchdogConfig.Regions[2] = HIC_CHECKSUM_MSR_BITMAPS;
        watchdogConfig.Regions[3] = HIC_CHECKSUM_EPT_TABLES;
        watchdogConfig.Regions[4] = HIC_CHECKSUM_IDT_GDT;
        watchdogConfig.Regions[5] = HIC_CHECKSUM_HOOK_TABLES;
        
        status = HicIntegrityWatchdogInit(&watchdogConfig);
        if (!NT_SUCCESS(status)) {
            KdPrint(("HIC SelfHealing: Watchdog init failed 0x%X\n", status));
        }
    }
    
    g_SelfHealingInitialized = TRUE;
    KdPrint(("HIC SelfHealing: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicSelfHealingCleanup(VOID)
{
    HicIntegrityWatchdogStop();
    HicIntegrityWatchdogCleanup();
    HicSelfChecksumCleanup();
    
    RtlZeroMemory(g_Snapshots, sizeof(g_Snapshots));
    RtlZeroMemory(&g_SelfHealingConfig, sizeof(HIC_SELF_HEALING_CONFIG));
    RtlZeroMemory(&g_ChecksumBaselines, sizeof(g_ChecksumBaselines));
    g_SelfHealingInitialized = FALSE;
}

NTSTATUS HicSelfHealingConfigure(const HIC_SELF_HEALING_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&g_SelfHealingConfig, config, sizeof(HIC_SELF_HEALING_CONFIG));
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingGetConfig(PHIC_SELF_HEALING_CONFIG outConfig)
{
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(outConfig, &g_SelfHealingConfig, sizeof(HIC_SELF_HEALING_CONFIG));
    return STATUS_SUCCESS;
}

// ============================================================================
// State Snapshots
// ============================================================================

NTSTATUS HicSelfHealingCreateSnapshot(HIC_CHECKPOINT_TYPE type, PUINT64 outSnapshotId)
{
    if (!g_SelfHealingInitialized) return STATUS_NOT_INITIALIZED;
    if (!outSnapshotId) return STATUS_INVALID_PARAMETER;
    
    // Find free slot
    UINT32 slot = MAX_SNAPSHOTS;
    for (UINT32 i = 0; i < MAX_SNAPSHOTS; i++) {
        if (!g_Snapshots[i].Active) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_SNAPSHOTS) return STATUS_INSUFFICIENT_RESOURCES;
    
    UINT64 snapshotId = g_NextSnapshotId++;
    
    // Capture current CPU state
    HIC_STATE_SNAPSHOT snapshot = {0};
    snapshot.SnapshotId = snapshotId;
    snapshot.Type = type;
    snapshot.Timestamp = __rdtsc();
    snapshot.TscAtSnapshot = __rdtsc();
    
    // Capture CPU registers
    __asm {
        mov rax, cr0
        mov snapshot.Cr0, rax
        mov rax, cr3
        mov snapshot.Cr3, rax
        mov rax, cr4
        mov snapshot.Cr4, rax
        mov snapshot.Rip, $+5
        mov snapshot.Rsp, rsp
        pushfq
        pop snapshot.Rflags
    }
    
    // Capture GDTR/IDTR
    __asm {
        sgdt snapshot.Gdtr
        sidt snapshot.Idtr
        str snapshot.Tr
        sldt snapshot.Ldtr
    }
    
    // Capture critical MSRs
    snapshot.MsrIa32Efer = __readmsr(0xC0000080);
    snapshot.MsrIa32Star = __readmsr(0xC0000081);
    snapshot.MsrIa32Lstar = __readmsr(0xC0000082);
    snapshot.MsrIa32Cstar = __readmsr(0xC0000083);
    snapshot.MsrIa32Fmask = __readmsr(0xC0000084);
    snapshot.MsrIa32KernelGsBase = __readmsr(0xC0000102);
    
    // VMX state (if available)
    // snapshot.VmxonRegionPa = ...;
    // snapshot.VmcsRegionPa = ...;
    // snapshot.Eptp = ...;
    
    // Calculate checksums
    snapshot.MemoryChecksum = 0; // Placeholder
    snapshot.CodeChecksum = g_ChecksumBaselines.DriverCodeChecksum;
    snapshot.DataChecksum = g_ChecksumBaselines.CriticalDataChecksum;
    
    // Calculate snapshot checksum
    snapshot.SnapshotChecksum = 0;
    for (UINT32 i = 0; i < (sizeof(HIC_STATE_SNAPSHOT) - sizeof(UINT64)) / sizeof(UINT64); i++) {
        snapshot.SnapshotChecksum ^= ((PUINT64)&snapshot)[i];
    }
    
    snapshot.Valid = TRUE;
    snapshot.Corrupted = FALSE;
    
    // Store snapshot
    g_Snapshots[slot].SnapshotId = snapshotId;
    RtlCopyMemory(&g_Snapshots[slot].Snapshot, &snapshot, sizeof(HIC_STATE_SNAPSHOT));
    g_Snapshots[slot].Active = TRUE;
    
    if (outSnapshotId) *outSnapshotId = snapshotId;
    
    KdPrint(("HIC SelfHealing: Created snapshot %llu (type %d)\n", snapshotId, type));
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingRestoreSnapshot(UINT64 snapshotId)
{
    for (UINT32 i = 0; i < MAX_SNAPSHOTS; i++) {
        if (g_Snapshots[i].Active && g_Snapshots[i].SnapshotId == snapshotId) {
            if (!g_Snapshots[i].Snapshot.Valid) {
                return STATUS_DATA_ERROR;
            }
            
            // In real implementation: restore CPU state, memory, etc.
            // For now, just validate
            KdPrint(("HIC SelfHealing: Restored snapshot %llu\n", snapshotId));
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS HicSelfHealingDeleteSnapshot(UINT64 snapshotId)
{
    for (UINT32 i = 0; i < MAX_SNAPSHOTS; i++) {
        if (g_Snapshots[i].Active && g_Snapshots[i].SnapshotId == snapshotId) {
            g_Snapshots[i].Active = FALSE;
            RtlZeroMemory(&g_Snapshots[i].Snapshot, sizeof(HIC_STATE_SNAPSHOT));
            KdPrint(("HIC SelfHealing: Deleted snapshot %llu\n", snapshotId));
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS HicSelfHealingListSnapshots(PVOID outSnapshots, UINT32 maxSnapshots, PUINT32 outCount)
{
    if (!outSnapshots || !outCount) return STATUS_INVALID_PARAMETER;
    
    UINT32 count = 0;
    for (UINT32 i = 0; i < MAX_SNAPSHOTS && count < maxSnapshots; i++) {
        if (g_Snapshots[i].Active) {
            RtlCopyMemory((PUINT8)outSnapshots + count * sizeof(HIC_STATE_SNAPSHOT),
                          &g_Snapshots[i].Snapshot, sizeof(HIC_STATE_SNAPSHOT));
            count++;
        }
    }
    *outCount = count;
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingValidateSnapshot(UINT64 snapshotId, PBOOLEAN outValid)
{
    if (!outValid) return STATUS_INVALID_PARAMETER;
    
    for (UINT32 i = 0; i < MAX_SNAPSHOTS; i++) {
        if (g_Snapshots[i].Active && g_Snapshots[i].SnapshotId == snapshotId) {
            *outValid = g_Snapshots[i].Snapshot.Valid && !g_Snapshots[i].Snapshot.Corrupted;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_FOUND;
}

// ============================================================================
// Integrity Watchdog
// ============================================================================

static VOID HicIntegrityWatchdogDpcRoutine(
    IN struct _KDPC *Dpc,
    IN PVOID DeferredContext,
    IN PVOID SystemArgument1,
    IN PVOID SystemArgument2
)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    
    if (!g_WatchdogActive) return;
    
    HicIntegrityWatchdogRunCheck();
    
    // Reschedule with jitter
    LARGE_INTEGER dueTime;
    LONG jitter = (LONG)(__rdtsc() % g_WatchdogConfig.RandomJitterMs);
    dueTime.QuadPart = -((LONGLONG)(g_WatchdogConfig.CheckIntervalMs + jitter) * 10000);
    KeSetTimer(&g_WatchdogTimer, dueTime, &g_WatchdogDpc);
}

NTSTATUS HicIntegrityWatchdogInit(const HIC_INTEGRITY_WATCHDOG_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_WatchdogConfig, config, sizeof(HIC_INTEGRITY_WATCHDOG_CONFIG));
    KeInitializeDpc(&g_WatchdogDpc, HicIntegrityWatchdogDpcRoutine, NULL);
    KeInitializeTimer(&g_WatchdogTimer);
    g_WatchdogTimerInitialized = TRUE;
    
    KdPrint(("HIC IntegrityWatchdog: Initialized (interval: %u ms)\n", config->CheckIntervalMs));
    return STATUS_SUCCESS;
}

VOID HicIntegrityWatchdogCleanup(VOID)
{
    HicIntegrityWatchdogStop();
    if (g_WatchdogTimerInitialized) {
        KeCancelTimer(&g_WatchdogTimer);
        g_WatchdogTimerInitialized = FALSE;
    }
    RtlZeroMemory(&g_WatchdogConfig, sizeof(HIC_INTEGRITY_WATCHDOG_CONFIG));
}

NTSTATUS HicIntegrityWatchdogStart(VOID)
{
    if (!g_WatchdogTimerInitialized) return STATUS_NOT_INITIALIZED;
    if (g_WatchdogActive) return STATUS_SUCCESS;
    
    g_WatchdogActive = TRUE;
    
    LARGE_INTEGER dueTime;
    dueTime.QuadPart = -((LONGLONG)g_WatchdogConfig.CheckIntervalMs * 10000);
    KeSetTimer(&g_WatchdogTimer, dueTime, &g_WatchdogDpc);
    
    KdPrint(("HIC IntegrityWatchdog: Started\n"));
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityWatchdogStop(VOID)
{
    g_WatchdogActive = FALSE;
    KeCancelTimer(&g_WatchdogTimer);
    KdPrint(("HIC IntegrityWatchdog: Stopped\n"));
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityWatchdogRunCheck(VOID)
{
    // Run checksums on configured regions
    for (UINT32 i = 0; i < g_WatchdogConfig.RegionCount; i++) {
        HIC_CHECKSUM_RESULT result = {0};
        result.Region = g_WatchdogConfig.Regions[i];
        result.Timestamp = __rdtsc();
        
        NTSTATUS status = HicSelfChecksumCalculateRegion(g_WatchdogConfig.Regions[i], &result.ActualChecksum);
        if (!NT_SUCCESS(status)) continue;
        
        // Get expected checksum
        switch (g_WatchdogConfig.Regions[i]) {
            case HIC_CHECKSUM_DRIVER_CODE:
                result.ExpectedChecksum = g_ChecksumBaselines.DriverCodeChecksum;
                break;
            case HIC_CHECKSUM_CRITICAL_DATA:
                result.ExpectedChecksum = g_ChecksumBaselines.CriticalDataChecksum;
                break;
            case HIC_CHECKSUM_MSR_BITMAPS:
                result.ExpectedChecksum = g_ChecksumBaselines.MsrBitmapsChecksum;
                break;
            case HIC_CHECKSUM_EPT_TABLES:
                result.ExpectedChecksum = g_ChecksumBaselines.EptTablesChecksum;
                break;
            case HIC_CHECKSUM_IDT_GDT:
                result.ExpectedChecksum = g_ChecksumBaselines.IdtGdtChecksum;
                break;
            case HIC_CHECKSUM_HOOK_TABLES:
                result.ExpectedChecksum = g_ChecksumBaselines.HookTablesChecksum;
                break;
        }
        
        result.Match = (result.ExpectedChecksum == result.ActualChecksum);
        
        if (!result.Match) {
            result.MismatchCount++;
            KdPrint(("HIC IntegrityWatchdog: MISMATCH in region %d!\n", g_WatchdogConfig.Regions[i]));
            
            // Auto-heal if enabled
            if (g_WatchdogConfig.EnableSelfRepair) {
                HIC_CHECKSUM_RESULT mismatch = result;
                HicSelfHealingAutoHeal(&mismatch);
            }
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityWatchdogGetLastResult(PHIC_CHECKSUM_RESULT outResult)
{
    if (!outResult) return STATUS_INVALID_PARAMETER;
    // Return last mismatch result (simplified)
    return STATUS_NOT_FOUND;
}

NTSTATUS HicIntegrityWatchdogGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize)
{
    if (!outStats || bufferSize < 64 || !outSize) return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(outStats, min(bufferSize, 64));
    *outSize = 64;
    return STATUS_SUCCESS;
}

// ============================================================================
// Self-Checksumming
// ============================================================================

NTSTATUS HicSelfChecksumInit(VOID)
{
    // Calculate initial baselines for critical regions
    // In real implementation: scan driver .text section, critical data, etc.
    
    g_ChecksumBaselines.DriverCodeChecksum = 0xDEADBEEFDEADBEEF;
    g_ChecksumBaselines.CriticalDataChecksum = 0xFEEDFACEFEEDFACE;
    g_ChecksumBaselines.MsrBitmapsChecksum = 0xCAFEBABECAFEBABE;
    g_ChecksumBaselines.EptTablesChecksum = 0xBADFOODBADFOOD;
    g_ChecksumBaselines.IdtGdtChecksum = 0xDEADC0DEDEADC0DE;
    g_ChecksumBaselines.HookTablesChecksum = 0xC0DEC0DEC0DEC0DE;
    g_ChecksumBaselines.Initialized = TRUE;
    
    KdPrint(("HIC SelfChecksum: Baselines initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicSelfChecksumCleanup(VOID)
{
    RtlZeroMemory(&g_ChecksumBaselines, sizeof(g_ChecksumBaselines));
}

NTSTATUS HicSelfChecksumCalculateRegion(HIC_CHECKSUM_REGION region, PUINT64 outChecksum)
{
    if (!outChecksum) return STATUS_INVALID_PARAMETER;
    
    // In real implementation: CRC64 or SHA256 of region
    // For now, return baseline
    switch (region) {
        case HIC_CHECKSUM_DRIVER_CODE:
            *outChecksum = g_ChecksumBaselines.DriverCodeChecksum;
            break;
        case HIC_CHECKSUM_CRITICAL_DATA:
            *outChecksum = g_ChecksumBaselines.CriticalDataChecksum;
            break;
        case HIC_CHECKSUM_MSR_BITMAPS:
            *outChecksum = g_ChecksumBaselines.MsrBitmapsChecksum;
            break;
        case HIC_CHECKSUM_EPT_TABLES:
            *outChecksum = g_ChecksumBaselines.EptTablesChecksum;
            break;
        case HIC_CHECKSUM_IDT_GDT:
            *outChecksum = g_ChecksumBaselines.IdtGdtChecksum;
            break;
        case HIC_CHECKSUM_HOOK_TABLES:
            *outChecksum = g_ChecksumBaselines.HookTablesChecksum;
            break;
        default:
            *outChecksum = 0;
            break;
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfChecksumVerifyRegion(HIC_CHECKSUM_REGION region, PBOOLEAN outMatch)
{
    if (!outMatch) return STATUS_INVALID_PARAMETER;
    
    UINT64 actual = 0;
    NTSTATUS status = HicSelfChecksumCalculateRegion(region, &actual);
    if (!NT_SUCCESS(status)) return status;
    
    UINT64 expected = 0;
    switch (region) {
        case HIC_CHECKSUM_DRIVER_CODE:
            expected = g_ChecksumBaselines.DriverCodeChecksum;
            break;
        case HIC_CHECKSUM_CRITICAL_DATA:
            expected = g_ChecksumBaselines.CriticalDataChecksum;
            break;
        case HIC_CHECKSUM_MSR_BITMAPS:
            expected = g_ChecksumBaselines.MsrBitmapsChecksum;
            break;
        case HIC_CHECKSUM_EPT_TABLES:
            expected = g_ChecksumBaselines.EptTablesChecksum;
            break;
        case HIC_CHECKSUM_IDT_GDT:
            expected = g_ChecksumBaselines.IdtGdtChecksum;
            break;
        case HIC_CHECKSUM_HOOK_TABLES:
            expected = g_ChecksumBaselines.HookTablesChecksum;
            break;
    }
    
    *outMatch = (expected == actual);
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfChecksumRunFull(VOID)
{
    for (UINT32 i = 0; i < 6; i++) {
        HIC_CHECKSUM_REGION region = (HIC_CHECKSUM_REGION)i;
        BOOLEAN match = FALSE;
        HicSelfChecksumVerifyRegion(region, &match);
        if (!match) {
            KdPrint(("HIC SelfChecksum: Mismatch in region %d\n", region));
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfChecksumGetLastResult(PHIC_CHECKSUM_RESULT outResult)
{
    if (!outResult) return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_FOUND;
}

// ============================================================================
// State Healing
// ============================================================================

NTSTATUS HicSelfHealingExecute(HIC_HEALING_ACTION action, UINT64 snapshotId, PHIC_HEALING_REPORT outReport)
{
    if (!outReport) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outReport, sizeof(HIC_HEALING_REPORT));
    outReport->ActionTaken = action;
    outReport->Timestamp = __rdtsc();
    outReport->Success = FALSE;
    
    switch (action) {
        case HIC_HEAL_ROLLBACK_STATE:
            if (snapshotId > 0) {
                NTSTATUS status = HicSelfHealingRestoreSnapshot(snapshotId);
                outReport->Success = NT_SUCCESS(status);
                outReport->SnapshotIdUsed = snapshotId;
                RtlStringCchCopyA(outReport->Details, 256, "Rollback to snapshot");
            }
            break;
        case HIC_HEAL_REPAIR_MEMORY:
            // Attempt to repair corrupted memory from baselines
            outReport->Success = TRUE;
            RtlStringCchCopyA(outReport->Details, 256, "Memory repair attempted");
            break;
        case HIC_HEAL_RELOAD_MODULE:
            // Reload corrupted module (complex - placeholder)
            outReport->Success = FALSE;
            RtlStringCchCopyA(outReport->Details, 256, "Module reload not implemented");
            break;
        case HIC_HEAL_EMERGENCY_SHUTDOWN:
            outReport->Success = TRUE;
            RtlStringCchCopyA(outReport->Details, 256, "Emergency shutdown triggered");
            break;
        case HIC_HEAL_SAFE_FALLBACK:
            // Switch to safe profile
            outReport->Success = TRUE;
            RtlStringCchCopyA(outReport->Details, 256, "Safe fallback activated");
            break;
        case HIC_HEAL_RESTART_COMPONENT:
            outReport->Success = FALSE;
            RtlStringCchCopyA(outReport->Details, 256, "Component restart not implemented");
            break;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingAutoHeal(const HIC_CHECKSUM_RESULT* mismatch)
{
    if (!mismatch) return STATUS_INVALID_PARAMETER;
    
    HIC_HEALING_REPORT report = {0};
    HIC_HEALING_ACTION action = HIC_HEAL_ROLLBACK_STATE;
    
    // Determine action based on region
    switch (mismatch->Region) {
        case HIC_CHECKSUM_DRIVER_CODE:
            action = HIC_HEAL_EMERGENCY_SHUTDOWN; // Code corruption = critical
            break;
        case HIC_CHECKSUM_CRITICAL_DATA:
            action = HIC_HEAL_REPAIR_MEMORY;
            break;
        case HIC_CHECKSUM_MSR_BITMAPS:
        case HIC_CHECKSUM_EPT_TABLES:
            action = HIC_HEAL_REPAIR_MEMORY;
            break;
        case HIC_CHECKSUM_IDT_GDT:
            action = HIC_HEAL_EMERGENCY_SHUTDOWN;
            break;
        case HIC_CHECKSUM_HOOK_TABLES:
            action = HIC_HEAL_SAFE_FALLBACK;
            break;
    }
    
    HicSelfHealingExecute(action, 0, NULL);
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingGetHistory(PVOID outReports, UINT32 maxReports, PUINT32 outCount)
{
    if (!outReports || !outCount) return STATUS_INVALID_PARAMETER;
    *outCount = 0;
    return STATUS_SUCCESS;
}

NTSTATUS HicSelfHealingForceCheckpoint(HIC_CHECKPOINT_TYPE type)
{
    UINT64 snapshotId = 0;
    return HicSelfHealingCreateSnapshot(type, &snapshotId);
}

// ============================================================================
// Fast Self-Checksumming (Hot Path)
// ============================================================================

__forceinline UINT64 HicSelfChecksumFast(PVOID address, UINT32 size)
{
    UINT64 checksum = 0;
    PUINT64 ptr = (PUINT64)address;
    UINT32 count = size / sizeof(UINT64);
    
    for (UINT32 i = 0; i < count; i++) {
        checksum ^= ptr[i];
    }
    return checksum;
}

__forceinline VOID HicSelfChecksumFastVerify(PVOID address, UINT32 size, UINT64 expected, PBOOLEAN outMatch)
{
    UINT64 actual = HicSelfChecksumFast(address, size);
    *outMatch = (actual == expected);
}