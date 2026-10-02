// ============================================================================
// hv_mission.c — Mission Control System Implementation
// Sprint 6: Operation Orchestrator & Transactional Engine
// ============================================================================
#include "hv_mission.h"
#include "hvcore.h"
#include "hv_spoofing_engine.h"
#include "hv_anti_detection.h"
#include "ept_shadow.h"
#include "hw_discovery.h"
#include "vmm_transparency.h"

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HIC_COMMAND_QUEUE  g_MissionQueue;
static volatile LONG64    g_MissionIdCounter = 1;
static volatile LONG64    g_TelemetryTraceIdCounter = 1;
static PVOID              g_HwDiscoveryEngine = NULL;
static PEPT_STATE         g_EptState = NULL;

// ---------------------------------------------------------------------------
// Mission ID Generation
// ---------------------------------------------------------------------------
static __forceinline UINT64 HicGenerateMissionId(VOID)
{
    return InterlockedIncrement64(&g_MissionIdCounter);
}

static __forceinline UINT64 HicGenerateTelemetryTraceId(VOID)
{
    return InterlockedIncrement64(&g_TelemetryTraceIdCounter);
}

// ---------------------------------------------------------------------------
// Memory Barrier & Cache Primitives
// ---------------------------------------------------------------------------
VOID HicMemoryBarrierFull(VOID)
{
    _mm_mfence();
    KeMemoryBarrier();
}

VOID HicMemoryBarrierStore(VOID)
{
    _mm_sfence();
    KeMemoryBarrier();
}

VOID HicMemoryBarrierLoad(VOID)
{
    _mm_lfence();
    KeMemoryBarrier();
}

VOID HicCacheFlushAddress(PVOID va)
{
    if (va) {
        _mm_clflush(va);
    }
}

VOID HicCacheFlushRange(PVOID va, SIZE_T size)
{
    if (!va || size == 0) return;
    
    PUCHAR ptr = (PUCHAR)va;
    PUCHAR end = ptr + size;
    
    // CLFLUSH operates on cache lines (64 bytes)
    while (ptr < end) {
        _mm_clflush(ptr);
        ptr += 64;
    }
    _mm_mfence(); // Ensure flushes are globally visible
}

VOID HicInvEptAllContexts(VOID)
{
    if (g_Hv.Vendor == HV_VENDOR_INTEL && g_Hv.InveptSingleSupported) {
        INVEPT_DESCRIPTOR desc = { 0 };
        desc.EptPointer = g_Hv.Vcpus[0]->BackendPrivate ? 
            ((PVMX_VCPU)g_Hv.Vcpus[0]->BackendPrivate)->EptState.Pml4Pa : 0;
        HvAsmInvept(1, &desc); // Type 1: Single context
    }
}

VOID HicInvVpidAllContexts(VOID)
{
    // INVVPID type 1 (single context) or type 2 (all contexts)
    // For now, use VMX_VMCALL_INVVPID if available
    // This is a placeholder - actual impl depends on VMX capabilities
    __vmx_vmcall(0, 0, 0, 0); // Placeholder
}

// ---------------------------------------------------------------------------
// Command Queue Management
// ---------------------------------------------------------------------------
NTSTATUS HicCommandQueueInit(PHIC_COMMAND_QUEUE queue)
{
    RtlZeroMemory(queue, sizeof(HIC_COMMAND_QUEUE));
    KeInitializeSpinLock(&queue->Lock);
    InitializeListHead(&queue->PendingList);
    InitializeListHead(&queue->ActiveList);
    InitializeListHead(&queue->CompletedList);
    KeInitializeEvent(&queue->WorkEvent, NotificationEvent, FALSE);
    queue->Shutdown = FALSE;
    return STATUS_SUCCESS;
}

VOID HicCommandQueueCleanup(PHIC_COMMAND_QUEUE queue)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&queue->Lock, &oldIrql);
    queue->Shutdown = TRUE;
    KeSetEvent(&queue->WorkEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&queue->Lock, oldIrql);
    
    // Wait for worker to exit (with timeout)
    if (queue->WorkerThread) {
        KeWaitForSingleObject(queue->WorkerThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(queue->WorkerThread);
        queue->WorkerThread = NULL;
    }
    
    // Clean up any remaining missions
    PLIST_ENTRY entry;
    while (!IsListEmpty(&queue->PendingList)) {
        entry = RemoveHeadList(&queue->PendingList);
        PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
        ExFreePoolWithTag(mission, HV_TAG_LINK);
    }
    while (!IsListEmpty(&queue->ActiveList)) {
        entry = RemoveHeadList(&queue->ActiveList);
        PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
        ExFreePoolWithTag(mission, HV_TAG_LINK);
    }
    while (!IsListEmpty(&queue->CompletedList)) {
        entry = RemoveHeadList(&queue->CompletedList);
        PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
        ExFreePoolWithTag(mission, HV_TAG_LINK);
    }
}

NTSTATUS HicCommandQueueEnqueue(PHIC_COMMAND_QUEUE queue, PHIC_MISSION mission)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&queue->Lock, &oldIrql);
    
    if (queue->Shutdown) {
        KeReleaseSpinLock(&queue->Lock, oldIrql);
        return STATUS_DEVICE_NOT_READY;
    }
    
    // Insert by priority (highest priority first)
    PLIST_ENTRY insertPoint = &queue->PendingList;
    PLIST_ENTRY current = queue->PendingList.Flink;
    
    while (current != &queue->PendingList) {
        PHIC_MISSION existing = CONTAINING_RECORD(current, HIC_MISSION, QueueEntry);
        if (existing->Priority < mission->Priority) {
            insertPoint = current->Blink;
            break;
        }
        current = current->Flink;
    }
    
    InsertTailList(insertPoint, &mission->QueueEntry);
    queue->PendingCount++;
    KeSetEvent(&queue->WorkEvent, IO_NO_INCREMENT, FALSE);
    
    KeReleaseSpinLock(&queue->Lock, oldIrql);
    return STATUS_SUCCESS;
}

PHIC_MISSION HicCommandQueueDequeue(PHIC_COMMAND_QUEUE queue)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&queue->Lock, &oldIrql);
    
    if (IsListEmpty(&queue->PendingList)) {
        KeReleaseSpinLock(&queue->Lock, oldIrql);
        return NULL;
    }
    
    PLIST_ENTRY entry = RemoveHeadList(&queue->PendingList);
    queue->PendingCount--;
    
    PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
    
    // Move to active list
    InsertTailList(&queue->ActiveList, &mission->QueueEntry);
    queue->ActiveCount++;
    
    KeReleaseSpinLock(&queue->Lock, oldIrql);
    return mission;
}

VOID HicCommandQueueComplete(PHIC_COMMAND_QUEUE queue, PHIC_MISSION mission)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&queue->Lock, &oldIrql);
    
    RemoveEntryList(&mission->QueueEntry);
    queue->ActiveCount--;
    
    InsertTailList(&queue->CompletedList, &mission->QueueEntry);
    queue->CompletedCount++;
    
    // Limit completed list size
    if (queue->CompletedCount > 1000) {
        PLIST_ENTRY old = RemoveHeadList(&queue->CompletedList);
        PHIC_MISSION oldMission = CONTAINING_RECORD(old, HIC_MISSION, QueueEntry);
        ExFreePoolWithTag(oldMission, HV_TAG_LINK);
        queue->CompletedCount--;
    }
    
    KeReleaseSpinLock(&queue->Lock, oldIrql);
}

// ---------------------------------------------------------------------------
// Snapshot Capture / Rollback
// ---------------------------------------------------------------------------
NTSTATUS HicSnapshotCaptureMsr(PHIC_MISSION mission, UINT32 msrIndex, PUINT64 outOriginal)
{
    UINT64 value = 0;
    NTSTATUS status = HvReadMsr(msrIndex, &value);
    if (NT_SUCCESS(status)) {
        *outOriginal = value;
        
        // Add to snapshot
        if (mission->Snapshot.EntryCount < HIC_MAX_SNAPSHOT_ENTRIES) {
            PHIC_SNAPSHOT_ENTRY entry = &mission->Snapshot.Entries[mission->Snapshot.EntryCount++];
            entry->StepType = HIC_OP_STEP_MSR_WRITE;
            entry->TargetId = msrIndex;
            entry->OriginalValue = value;
            entry->IsValid = TRUE;
        }
    }
    return status;
}

NTSTATUS HicSnapshotCaptureCpuid(PHIC_MISSION mission, UINT32 leaf, UINT32 subleaf, UINT32 regIndex, PUINT32 outOriginal)
{

    SPRINT4_CPUID_SPOOF_ENTRY* spoof = SpoofingFindCpuidRule(leaf, subleaf);
    if (spoof) {
        *outOriginal = spoof->MaskedValue[regIndex];
        
        if (mission->Snapshot.EntryCount < HIC_MAX_SNAPSHOT_ENTRIES) {
            PHIC_SNAPSHOT_ENTRY entry = &mission->Snapshot.Entries[mission->Snapshot.EntryCount++];
            entry->StepType = HIC_OP_STEP_CPUID_MASK;
            entry->TargetId = (leaf << 16) | (subleaf << 8) | regIndex;
            entry->OriginalValue = spoof->MaskedValue[regIndex];
            entry->OriginalConfig = spoof->Mask[regIndex];
            entry->IsValid = TRUE;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS HicSnapshotCaptureCr(PHIC_MISSION mission, UINT32 crNumber, PUINT64 outOriginal)
{
    SPRINT4_CR_SHADOW_ENTRY* shadow = SpoofingFindCrShadow(crNumber);
    if (shadow) {
        *outOriginal = shadow->ShadowValue;
        
        if (mission->Snapshot.EntryCount < HIC_MAX_SNAPSHOT_ENTRIES) {
            PHIC_SNAPSHOT_ENTRY entry = &mission->Snapshot.Entries[mission->Snapshot.EntryCount++];
            entry->StepType = HIC_OP_STEP_CR_SHADOW;
            entry->TargetId = crNumber;
            entry->OriginalValue = shadow->ShadowValue;
            entry->OriginalConfig = shadow->Mask;
            entry->IsValid = TRUE;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS HicSnapshotCaptureEpt(PHIC_MISSION mission, UINT64 gpa, PUINT64 outOriginalPte)
{
    if (!g_EptState) return STATUS_NOT_INITIALIZED;
    
    UINT64* pte = EptGetPte(g_EptState, gpa);
    if (pte) {
        *outOriginalPte = *pte;
        
        if (mission->Snapshot.EntryCount < HIC_MAX_SNAPSHOT_ENTRIES) {
            PHIC_SNAPSHOT_ENTRY entry = &mission->Snapshot.Entries[mission->Snapshot.EntryCount++];
            entry->StepType = HIC_OP_STEP_EPT_REMAP;
            entry->TargetId = (UINT32)gpa; // Truncated, but OK for lookup
            entry->OriginalValue = *pte;
            entry->OriginalPointer = pte;
            entry->IsValid = TRUE;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS HicSnapshotCapturePci(PHIC_MISSION mission, UINT32 bus, UINT32 dev, UINT32 func, UINT32 offset, PUINT32 outOriginal)
{
    // PCI config space read
    UINT32 value = 0;
    NTSTATUS status = HvPciConfigRead(bus, dev, func, offset, &value);
    if (NT_SUCCESS(status)) {
        *outOriginal = value;
        
        if (mission->Snapshot.EntryCount < HIC_MAX_SNAPSHOT_ENTRIES) {
            PHIC_SNAPSHOT_ENTRY entry = &mission->Snapshot.Entries[mission->Snapshot.EntryCount++];
            entry->StepType = HIC_OP_STEP_PCI_CONFIG;
            entry->TargetId = (bus << 24) | (dev << 16) | (func << 8) | offset;
            entry->OriginalValue = value;
            entry->IsValid = TRUE;
        }
    }
    return status;
}

NTSTATUS HicSnapshotCapture(PHIC_MISSION mission, PHIC_MISSION_SNAPSHOT snapshot)
{
    RtlZeroMemory(&mission->Snapshot, sizeof(HIC_MISSION_SNAPSHOT));
    mission->Snapshot.TimestampTsc = __rdtsc();
    mission->Snapshot.VcpuMask = mission->VcpuMask;
    mission->Snapshot.IsConsistent = TRUE;
    
    // Capture state for each step that requires it
    for (UINT32 i = 0; i < mission->StepCount; i++) {
        PHIC_MISSION_STEP step = &mission->Steps[i];
        
        switch (step->Type) {
            case HIC_OP_STEP_MSR_WRITE:
                HicSnapshotCaptureMsr(mission, step->TargetId, NULL);
                break;
            case HIC_OP_STEP_CPUID_MASK:
                HicSnapshotCaptureCpuid(mission, step->TargetId >> 16, 
                                        (step->TargetId >> 8) & 0xFF, 
                                        step->TargetId & 0xFF, NULL);
                break;
            case HIC_OP_STEP_CR_SHADOW:
                HicSnapshotCaptureCr(mission, step->TargetId, NULL);
                break;
            case HIC_OP_STEP_EPT_REMAP:
                HicSnapshotCaptureEpt(mission, step->PayloadValue, NULL);
                break;
            case HIC_OP_STEP_PCI_CONFIG:
                HicSnapshotCapturePci(mission, 
                    (step->TargetId >> 24) & 0xFF,
                    (step->TargetId >> 16) & 0xFF,
                    (step->TargetId >> 8) & 0xFF,
                    step->TargetId & 0xFF, NULL);
                break;
        }
    }
    
    // Copy to output
    RtlCopyMemory(snapshot, &mission->Snapshot, sizeof(HIC_MISSION_SNAPSHOT));
    mission->SnapshotTaken = TRUE;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicSnapshotRollback(PHIC_MISSION mission, PHIC_MISSION_SNAPSHOT snapshot)
{
    NTSTATUS status = STATUS_SUCCESS;
    
    // Rollback in reverse order
    for (LONG i = (LONG)snapshot->EntryCount - 1; i >= 0; i--) {
        PHIC_SNAPSHOT_ENTRY entry = &snapshot->Entries[i];
        if (!entry->IsValid) continue;
        
        NTSTATUS stepStatus = STATUS_SUCCESS;
        
        switch (entry->StepType) {
            case HIC_OP_STEP_MSR_WRITE:
                stepStatus = HvWriteMsr(entry->TargetId, entry->OriginalValue);
                break;
                
            case HIC_OP_STEP_CPUID_MASK: {
                UINT32 leaf = (entry->TargetId >> 16) & 0xFFFF;
                UINT32 subleaf = (entry->TargetId >> 8) & 0xFF;
                UINT32 reg = entry->TargetId & 0xFF;
                SPRINT4_CPUID_SPOOF_ENTRY* spoof = SpoofingFindCpuidRule(leaf, subleaf);
                if (spoof) {
                    spoof->MaskedValue[reg] = (UINT32)entry->OriginalValue;
                    spoof->Mask[reg] = (UINT32)entry->OriginalConfig;
                }
                break;
            }
            
            case HIC_OP_STEP_CR_SHADOW: {
                SPRINT4_CR_SHADOW_ENTRY* shadow = SpoofingFindCrShadow(entry->TargetId);
                if (shadow) {
                    shadow->ShadowValue = entry->OriginalValue;
                    shadow->Mask = (UINT64)entry->OriginalConfig;
                }
                break;
            }
            
            case HIC_OP_STEP_EPT_REMAP:
                if (entry->OriginalPointer) {
                    *(PUINT64)entry->OriginalPointer = entry->OriginalValue;
                    // Flush EPT cache for this entry
                    HicInvEptAllContexts();
                }
                break;
                
            case HIC_OP_STEP_PCI_CONFIG: {
                UINT32 bus = (entry->TargetId >> 24) & 0xFF;
                UINT32 dev = (entry->TargetId >> 16) & 0xFF;
                UINT32 func = (entry->TargetId >> 8) & 0xFF;
                UINT32 offset = entry->TargetId & 0xFF;
                HvPciConfigWrite(bus, dev, func, offset, (UINT32)entry->OriginalValue);
                break;
            }
        }
        
        if (!NT_SUCCESS(stepStatus)) {
            status = stepStatus;
        }
    }
    
    // Final memory barrier and cache flush
    HicMemoryBarrierFull();
    HicCacheFlushRange((PVOID)0xFFFF000000000000ULL, 0x100000000ULL); // Flush kernel space
    HicInvEptAllContexts();
    HicInvVpidAllContexts();
    
    return status;
}

NTSTATUS HicSnapshotRelease(PHIC_MISSION_SNAPSHOT snapshot)
{
    // Currently no dynamic allocation in snapshot, just clear
    RtlZeroMemory(snapshot, sizeof(HIC_MISSION_SNAPSHOT));
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Step Execution
// ---------------------------------------------------------------------------
NTSTATUS HicExecuteStep(PHIC_MISSION mission, PHIC_MISSION_STEP step)
{
    NTSTATUS status = STATUS_SUCCESS;
    mission->StepStartTsc = __rdtsc();
    
    switch (step->Type) {
        case HIC_OP_STEP_SNAPSHOT:
            status = HicSnapshotCapture(mission, &mission->Snapshot);
            break;
            
        case HIC_OP_STEP_MSR_WRITE: {

            for (UINT32 cpu = 0; cpu < g_Hv.CpuCount; cpu++) {
                if (mission->VcpuMask & (1 << cpu)) {
                    PVCPU vcpu = g_Hv.Vcpus[cpu];
                    if (vcpu && vcpu->Launched) {

                        SPRINT4_MSR_SPOOF_ENTRY entry = { 0 };
                        entry.MsrIndex = step->TargetId;
                        entry.SpoofValue = step->PayloadValue;
                        entry.Mode = SPOOF_MODE_REPLACE;
                        status = SpoofingSetMsrSpoof(&entry);
                        if (!NT_SUCCESS(status)) break;
                    }
                }
            }
            break;
        }
            
        case HIC_OP_STEP_CPUID_MASK: {
            UINT32 leaf = (step->TargetId >> 16) & 0xFFFF;
            UINT32 subleaf = (step->TargetId >> 8) & 0xFF;
            UINT32 reg = step->TargetId & 0xFF;
            
            SPRINT4_CPUID_SPOOF_ENTRY entry = { 0 };
            entry.Leaf = leaf;
            entry.Subleaf = subleaf;
            entry.MaskedValue[reg] = (UINT32)step->PayloadValue;
            entry.Mask[reg] = (UINT32)step->PayloadConfig;
            status = SpoofingSetCpuidSpoof(&entry);
            break;
        }
            
        case HIC_OP_STEP_CR_SHADOW: {
            SPRINT4_CR_SHADOW_ENTRY entry = { 0 };
            entry.CrNumber = step->TargetId;
            entry.ShadowValue = step->PayloadValue;
            entry.Mask = step->PayloadConfig;
            status = SpoofingSetCrShadow(&entry);
            break;
        }
            
        case HIC_OP_STEP_EPT_REMAP: {
            UINT64 gpa = step->TargetId; // GPA to remap
            UINT64 newPte = step->PayloadValue;
            
            if (g_EptState) {
                UINT64* pte = EptGetPte(g_EptState, gpa);
                if (pte) {
                    *pte = newPte;
                    HicInvEptAllContexts();
                } else {
                    status = STATUS_NOT_FOUND;
                }
            } else {
                status = STATUS_NOT_INITIALIZED;
            }
            break;
        }
            
        case HIC_OP_STEP_PCI_CONFIG: {
            UINT32 bus = (step->TargetId >> 24) & 0xFF;
            UINT32 dev = (step->TargetId >> 16) & 0xFF;
            UINT32 func = (step->TargetId >> 8) & 0xFF;
            UINT32 offset = step->TargetId & 0xFF;
            
            status = HvPciConfigWrite(bus, dev, func, offset, (UINT32)step->PayloadValue);
            break;
        }
            
        case HIC_OP_STEP_MMIO_TRAP: {
            // Arm MMIO trap for the GPA
            status = HvMmioTrapSet(step->TargetId, 1, step->PayloadValue, SVM_MMIO_MODE_READ_INTERCEPT);
            break;
        }
            
        case HIC_OP_STEP_CACHE_FLUSH:
            HicCacheFlushRange((PVOID)step->TargetId, step->PayloadValue);
            HicMemoryBarrierFull();
            break;
            
        case HIC_OP_STEP_MEMORY_BARRIER:
            if (step->PayloadValue == 0) HicMemoryBarrierFull();
            else if (step->PayloadValue == 1) HicMemoryBarrierStore();
            else if (step->PayloadValue == 2) HicMemoryBarrierLoad();
            break;
            
        case HIC_OP_STEP_VERIFY_LATENCY: {

            PSPRINT4_SPOOFING_STATS stats = ExAllocatePoolWithTag(NonPagedPool, sizeof(SPRINT4_SPOOFING_STATS), HV_TAG_MSR);
            if (stats) {
                SpoofingGetStats(stats);
                UINT64 avgLatency = stats->AvgLatencyCycles;
                ExFreePoolWithTag(stats, HV_TAG_MSR);
                

                if (avgLatency > step->PayloadValue) { // PayloadValue = budget in cycles
                    status = STATUS_TIMEOUT;
                    RtlStringCchPrintfA(mission->ErrorDetail, 128, 
                        "Latency budget exceeded: %llu > %llu cycles", avgLatency, step->PayloadValue);
                }
            }
            break;
        }
            
        case HIC_OP_STEP_VERIFY_INTEGRITY: {

            if (step->TargetId < mission->Snapshot.EntryCount) {
                PHIC_SNAPSHOT_ENTRY snapEntry = &mission->Snapshot.Entries[step->TargetId];
                UINT64 currentValue = 0;
                
                if (snapEntry->StepType == HIC_OP_STEP_MSR_WRITE) {
                    HvReadMsr(snapEntry->TargetId, &currentValue);
                    if (currentValue != mission->Steps[step->TargetId].PayloadValue) {
                        status = STATUS_DATA_ERROR;
                        RtlStringCchPrintfA(mission->ErrorDetail, 128,
                            "MSR 0x%X verify failed: expected 0x%llX, got 0x%llX",
                            snapEntry->TargetId, mission->Steps[step->TargetId].PayloadValue, currentValue);
                    }
                }
            }
            break;
        }
            
        case HIC_OP_STEP_RELEASE_SNAPSHOT:
            HicSnapshotRelease(&mission->Snapshot);
            mission->SnapshotTaken = FALSE;
            break;
            
        case HIC_OP_STEP_ROLLBACK_STEP:
            // Handled by full rollback
            break;
            
        default:
            status = STATUS_NOT_SUPPORTED;
            break;
    }
    
    // Check step timeout
    UINT64 elapsedCycles = __rdtsc() - mission->StepStartTsc;
    UINT64 elapsedUs = elapsedCycles / (g_Hv.CpuCount > 0 ? 3000 : 1); // Rough conversion
    
    if (elapsedUs > step->TimeoutUs) {
        if (NT_SUCCESS(status)) {
            status = STATUS_TIMEOUT;
            RtlStringCchPrintfA(mission->ErrorDetail, 128,
                "Step %d timeout: %llu us > %u us", mission->CurrentStep, elapsedUs, step->TimeoutUs);
        }
    }
    
    return status;
}

// ---------------------------------------------------------------------------
// Mission FSM Execution
// ---------------------------------------------------------------------------
NTSTATUS HicMissionTransitionState(PHIC_MISSION mission, HIC_MISSION_STATE newState)
{
    LONG oldState = InterlockedCompareExchange(&mission->StateLock, newState, mission->State);
    if (oldState != mission->State) {
        return STATUS_CONFLICTING_ADDRESSES; // Race condition
    }
    mission->State = newState;
    return STATUS_SUCCESS;
}

VOID HicMissionExecute(PHIC_MISSION mission)
{
    NTSTATUS status = STATUS_SUCCESS;
    
    // State: PENDING -> VALIDATING
    HicMissionTransitionState(mission, HIC_MISSION_VALIDATING);
    
    // Validation phase: check budgets, preconditions
    if (mission->TotalTimeoutMs == 0) mission->TotalTimeoutMs = 5000; // 5s default
    
    // Check if hypervisor is running
    if (g_Hv.State != HvStateOn) {
        status = STATUS_DEVICE_NOT_READY;
        RtlStringCchCopyA(mission->ErrorDetail, 128, "Hypervisor not running");
        goto fail;
    }
    
    // Check latency budget if anti-detection is active
    if (AntiDetectionIsRunning()) {
        PAD_STEALTH_REPORT report = ExAllocatePoolWithTag(NonPagedPool, sizeof(AD_STEALTH_REPORT), HV_TAG_MSR);
        if (report) {
            AntiDetectionGetLastReport(report);
            if (!report->OverallPass) {
                status = STATUS_PRECONDITION_FAILED;
                RtlStringCchCopyA(mission->ErrorDetail, 128, "Anti-detection thresholds not met");
            }
            ExFreePoolWithTag(report, HV_TAG_MSR);
        }
    }
    
    if (!NT_SUCCESS(status)) goto fail;
    
    // State: VALIDATING -> PREPARING
    HicMissionTransitionState(mission, HIC_MISSION_PREPARING);
    
    // Capture snapshot
    status = HicSnapshotCapture(mission, &mission->Snapshot);
    if (!NT_SUCCESS(status)) {
        RtlStringCchCopyA(mission->ErrorDetail, 128, "Snapshot capture failed");
        goto fail;
    }
    
    // State: PREPARING -> EXECUTING
    HicMissionTransitionState(mission, HIC_MISSION_EXECUTING);
    mission->StartTsc = __rdtsc();
    
    // Execute each step
    for (mission->CurrentStep = 0; mission->CurrentStep < mission->StepCount; mission->CurrentStep++) {
        PHIC_MISSION_STEP step = &mission->Steps[mission->CurrentStep];
        
        // Check mission timeout
        UINT64 elapsedMs = (__rdtsc() - mission->StartTsc) / 3000000ULL; // ~3GHz
        if (elapsedMs > mission->TotalTimeoutMs) {
            status = STATUS_TIMEOUT;
            RtlStringCchPrintfA(mission->ErrorDetail, 128, "Mission timeout: %llu ms", elapsedMs);
            break;
        }
        
        mission->StepTimeoutMs = step->TimeoutUs / 1000;
        if (mission->StepTimeoutMs == 0) mission->StepTimeoutMs = 100; // 100ms default
        
        status = HicExecuteStep(mission, step);
        
        if (!NT_SUCCESS(status)) {
            if (step->IsCritical) {
                RtlStringCchPrintfA(mission->ErrorDetail, 128,
                    "Critical step %d failed: 0x%08X", mission->CurrentStep, status);
                break;
            }
            // Non-critical: log and continue
        }
        
        // Memory barrier if required
        if (step->RequiresBarrier) {
            HicMemoryBarrierFull();
        }
        
        // Cache flush if required
        if (step->RequiresFlush) {
            HicCacheFlushRange((PVOID)0xFFFF000000000000ULL, 0x100000000ULL);
            HicInvEptAllContexts();
        }
    }
    
    if (!NT_SUCCESS(status)) {
        // State: EXECUTING -> ROLLING_BACK
        HicMissionTransitionState(mission, HIC_MISSION_ROLLING_BACK);
        
        NTSTATUS rbStatus = HicSnapshotRollback(mission, &mission->Snapshot);
        if (!NT_SUCCESS(rbStatus)) {
            RtlStringCchPrintfA(mission->ErrorDetail, 128,
                "Rollback failed: 0x%08X (original: 0x%08X)", rbStatus, status);
        }
        
        HicMissionTransitionState(mission, HIC_MISSION_ROLLED_BACK);
        mission->FinalStatus = status;
        return;
    }
    
    // State: EXECUTING -> VERIFYING
    HicMissionTransitionState(mission, HIC_MISSION_VERIFYING);
    
    // Run verification steps (already included in step list)
    // Additional cross-check: run anti-detection suite if profile changed
    if (mission->Type == HIC_MISSION_STEALTH_PROFILE_SWITCH ||
        mission->Type == HIC_MISSION_HARDWARE_REPROFILE) {
        PAD_STEALTH_REPORT report = ExAllocatePoolWithTag(NonPagedPool, sizeof(AD_STEALTH_REPORT), HV_TAG_MSR);
        if (report) {
            AntiDetectionRunFullSuite(report);
            if (!report->OverallPass) {
                status = STATUS_VALIDATION_FAILED;
                RtlStringCchCopyA(mission->ErrorDetail, 128, "Post-mission anti-detection check failed");
            }
            ExFreePoolWithTag(report, HV_TAG_MSR);
        }
    }
    
    if (!NT_SUCCESS(status)) goto fail;
    
    // State: VERIFYING -> COMMITTING
    HicMissionTransitionState(mission, HIC_MISSION_COMMITTING);
    
    // Release snapshot (commit)
    HicSnapshotRelease(&mission->Snapshot);
    mission->SnapshotTaken = FALSE;
    
    // State: COMMITTING -> COMMITTED
    HicMissionTransitionState(mission, HIC_MISSION_COMMITTED);
    mission->FinalStatus = STATUS_SUCCESS;
    mission->EndTimestamp = __rdtsc();
    return;
    
fail:
    mission->FinalStatus = status;
    mission->EndTimestamp = __rdtsc();
    
    if (mission->SnapshotTaken) {
        HicMissionTransitionState(mission, HIC_MISSION_ROLLING_BACK);
        HicSnapshotRollback(mission, &mission->Snapshot);
        HicMissionTransitionState(mission, HIC_MISSION_ROLLED_BACK);
    } else {
        HicMissionTransitionState(mission, HIC_MISSION_FAILED);
    }
}

// ---------------------------------------------------------------------------
// Worker Thread
// ---------------------------------------------------------------------------
VOID HicOrchestratorWorkerThread(PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    
    PHIC_COMMAND_QUEUE queue = &g_MissionQueue;
    
    while (!queue->Shutdown) {
        // Wait for work
        LARGE_INTEGER timeout;
        timeout.QuadPart = -10000000; // 1 second
        KeWaitForSingleObject(&queue->WorkEvent, Executive, KernelMode, FALSE, &timeout);
        
        if (queue->Shutdown) break;
        
        // Dequeue and process
        PHIC_MISSION mission = HicCommandQueueDequeue(queue);
        if (!mission) continue;
        
        // Execute mission
        HicMissionExecute(mission);
        
        // Complete
        HicCommandQueueComplete(queue, mission);
    }
    
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// ---------------------------------------------------------------------------
// Public API Implementation
// ---------------------------------------------------------------------------
NTSTATUS HicMissionSystemInit(VOID)
{
    NTSTATUS status = HicCommandQueueInit(&g_MissionQueue);
    if (!NT_SUCCESS(status)) return status;
    
    status = HicOrchestratorStartWorker();
    return status;
}

VOID HicMissionSystemCleanup(VOID)
{
    HicOrchestratorStopWorker();
    HicCommandQueueCleanup(&g_MissionQueue);
}

NTSTATUS HicOrchestratorStartWorker(VOID)
{
    HANDLE threadHandle = NULL;
    NTSTATUS status = PsCreateSystemThread(&threadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, 
                                           HicOrchestratorWorkerThread, NULL);
    if (NT_SUCCESS(status)) {
        status = ObReferenceObjectByHandle(threadHandle, THREAD_ALL_ACCESS, 
                                           *PsThreadType, KernelMode, 
                                           &g_MissionQueue.WorkerThread, NULL);
        ZwClose(threadHandle);
    }
    return status;
}

VOID HicOrchestratorStopWorker(VOID)
{
    HicCommandQueueCleanup(&g_MissionQueue);
}

NTSTATUS HicMissionSubmit(PHIC_MISSION_REQUEST request, PUINT64 outMissionId)
{
    if (!request || !outMissionId) return STATUS_INVALID_PARAMETER;
    
    // Allocate mission block
    PHIC_MISSION mission = ExAllocatePoolWithTag(NonPagedPool, sizeof(HIC_MISSION), HV_TAG_LINK);
    if (!mission) return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlZeroMemory(mission, sizeof(HIC_MISSION));
    
    mission->MissionId = HicGenerateMissionId();
    mission->CorrelationId = request->CorrelationId ? request->CorrelationId : mission->MissionId;
    mission->TelemetryTraceId = HicGenerateTelemetryTraceId();
    mission->Type = request->Type;
    mission->Priority = request->Priority;
    mission->State = HIC_MISSION_PENDING;
    mission->StepCount = request->StepCount;
    mission->TotalTimeoutMs = request->TotalTimeoutMs;
    mission->VcpuMask = request->VcpuMask ? request->VcpuMask : 0xFFFFFFFF;
    
    RtlCopyMemory(mission->Steps, request->Steps, 
                  request->StepCount * sizeof(HIC_MISSION_STEP));
    
    *outMissionId = mission->MissionId;
    
    return HicCommandQueueEnqueue(&g_MissionQueue, mission);
}

NTSTATUS HicMissionGetStatus(UINT64 missionId, PHIC_MISSION_STATUS outStatus)
{
    if (!outStatus) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_MissionQueue.Lock, &oldIrql);
    
    // Search all lists
    PLIST_ENTRY lists[3] = { &g_MissionQueue.PendingList, &g_MissionQueue.ActiveList, &g_MissionQueue.CompletedList };
    
    for (int i = 0; i < 3; i++) {
        PLIST_ENTRY entry = lists[i]->Flink;
        while (entry != lists[i]) {
            PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
            if (mission->MissionId == missionId) {
                outStatus->MissionId = mission->MissionId;
                outStatus->CorrelationId = mission->CorrelationId;
                outStatus->Type = mission->Type;
                outStatus->State = mission->State;
                outStatus->Priority = mission->Priority;
                outStatus->CurrentStep = mission->CurrentStep;
                outStatus->TotalSteps = mission->StepCount;
                outStatus->LastStatus = mission->FinalStatus;
                outStatus->StartTimestamp = mission->StartTsc;
                outStatus->EndTimestamp = mission->EndTimestamp;
                outStatus->ElapsedUs = (mission->EndTimestamp - mission->StartTsc) / 3000ULL;
                outStatus->RetryCount = mission->RetryCount;
                RtlCopyMemory(outStatus->ErrorDetail, mission->ErrorDetail, 128);
                
                KeReleaseSpinLock(&g_MissionQueue.Lock, oldIrql);
                return STATUS_SUCCESS;
            }
            entry = entry->Flink;
        }
    }
    
    KeReleaseSpinLock(&g_MissionQueue.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS HicMissionWait(UINT64 missionId, UINT32 timeoutMs, PHIC_MISSION_STATUS outStatus)
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -((LONGLONG)timeoutMs * 10000); // Convert to 100ns units
    
    // Poll for completion (could use event per mission for efficiency)
    while (timeoutMs > 0) {
        NTSTATUS status = HicMissionGetStatus(missionId, outStatus);
        if (NT_SUCCESS(status)) {
            if (outStatus->State == HIC_MISSION_COMMITTED ||
                outStatus->State == HIC_MISSION_ROLLED_BACK ||
                outStatus->State == HIC_MISSION_FAILED ||
                outStatus->State == HIC_MISSION_CANCELLED) {
                return STATUS_SUCCESS;
            }
        }
        
        LARGE_INTEGER interval;
        interval.QuadPart = -1000000; // 100ms
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
        timeoutMs -= 100;
    }
    
    return STATUS_TIMEOUT;
}

NTSTATUS HicMissionCancel(UINT64 missionId)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_MissionQueue.Lock, &oldIrql);
    
    // Search pending list only (can't cancel running mission safely without cooperation)
    PLIST_ENTRY entry = g_MissionQueue.PendingList.Flink;
    while (entry != &g_MissionQueue.PendingList) {
        PHIC_MISSION mission = CONTAINING_RECORD(entry, HIC_MISSION, QueueEntry);
        if (mission->MissionId == missionId) {
            RemoveEntryList(entry);
            g_MissionQueue.PendingCount--;
            mission->State = HIC_MISSION_CANCELLED;
            mission->FinalStatus = STATUS_CANCELLED;
            
            // Move to completed for status query
            InsertTailList(&g_MissionQueue.CompletedList, entry);
            g_MissionQueue.CompletedCount++;
            
            KeReleaseSpinLock(&g_MissionQueue.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
        entry = entry->Flink;
    }
    
    KeReleaseSpinLock(&g_MissionQueue.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

// ---------------------------------------------------------------------------
// Composite Mission Builders
// ---------------------------------------------------------------------------
NTSTATUS HicBuildMission_SpoofDeviceIdentity(PHIC_MISSION_REQUEST out, UINT64 correlationId)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(out, sizeof(HIC_MISSION_REQUEST));
    out->Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
    out->Priority = HIC_PRIORITY_HIGH;
    out->CorrelationId = correlationId;
    out->TotalTimeoutMs = 10000; // 10s
    out->VcpuMask = 0xFFFFFFFF;
    out->StepCount = 0;
    
    // Step 0: Snapshot
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_SNAPSHOT,
        .TimeoutUs = 100000,
        .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_MSR_WRITE,
        .TargetId = 0x10, // IA32_TIME_STAMP_COUNTER
        .PayloadValue = 0, // Will be randomized
        .TimeoutUs = 50000,
        .RequiresBarrier = TRUE,
        .IsCritical = TRUE
    };
    
    // Step 5: CPUID leaf masks
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CPUID_MASK,
        .TargetId = (1 << 16) | (0 << 8) | 2, // Leaf 1, ECX
        .PayloadValue = 0, // Hide hypervisor bit
        .PayloadConfig = 0x1, // Mask bit 0
        .TimeoutUs = 50000,
        .RequiresBarrier = TRUE,
        .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_PCI_CONFIG,
        .TargetId = (0 << 24) | (0 << 16) | (0 << 8) | 0x00, // Bus 0, Dev 0, Func 0, Offset 0 (Vendor ID)
        .PayloadValue = 0x8086,
        .TimeoutUs = 100000,
        .RequiresFlush = TRUE,
        .IsCritical = TRUE
    };
    
    // Step 7: Cache flush + barriers
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CACHE_FLUSH,
        .TargetId = 0xFFFF000000000000ULL,
        .PayloadValue = 0x100000000ULL,
        .TimeoutUs = 200000,
        .IsCritical = TRUE
    };
    
    // Step 8: Verify latency
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_LATENCY,
        .PayloadValue = 5000, // 5000 cycles budget
        .TimeoutUs = 100000,
        .IsCritical = TRUE
    };
    
    // Step 9: Verify integrity
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_INTEGRITY,
        .TimeoutUs = 100000,
        .IsCritical = TRUE
    };
    
    // Step 10: Release snapshot (commit)
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_RELEASE_SNAPSHOT,
        .TimeoutUs = 10000,
        .IsCritical = FALSE
    };
    
    return STATUS_SUCCESS;
}

NTSTATUS HicBuildMission_SpoofNetworkStack(PHIC_MISSION_REQUEST out, UINT64 correlationId)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(out, sizeof(HIC_MISSION_REQUEST));
    out->Type = HIC_MISSION_SPOOF_NETWORK_STACK;
    out->Priority = HIC_PRIORITY_HIGH;
    out->CorrelationId = correlationId;
    out->TotalTimeoutMs = 8000;
    out->VcpuMask = 0xFFFFFFFF;
    out->StepCount = 0;
    
    // Snapshot
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_SNAPSHOT, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_MMIO_TRAP,
        .TargetId = 0xDCA00000, // RTL8125 BAR2 (from P5d)
        .PayloadValue = SVM_MMIO_MODE_READ_INTERCEPT,
        .TimeoutUs = 100000,
        .RequiresBarrier = TRUE,
        .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_PCI_CONFIG,
        .TargetId = (0 << 24) | (1 << 16) | (0 << 8) | 0x00, // Example NIC
        .PayloadValue = 0x10EC8168, // Realtek RTL8125
        .TimeoutUs = 100000,
        .RequiresFlush = TRUE,
        .IsCritical = TRUE
    };
    
    // Cache flush
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CACHE_FLUSH,
        .TargetId = 0xFFFF000000000000ULL,
        .PayloadValue = 0x100000000ULL,
        .TimeoutUs = 200000,
        .IsCritical = TRUE
    };
    
    // Verify
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_LATENCY, .PayloadValue = 3000, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_INTEGRITY, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_RELEASE_SNAPSHOT, .TimeoutUs = 10000, .IsCritical = FALSE
    };
    
    return STATUS_SUCCESS;
}

NTSTATUS HicBuildMission_SpoofStorageStack(PHIC_MISSION_REQUEST out, UINT64 correlationId)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(out, sizeof(HIC_MISSION_REQUEST));
    out->Type = HIC_MISSION_SPOOF_STORAGE_STACK;
    out->Priority = HIC_PRIORITY_HIGH;
    out->CorrelationId = correlationId;
    out->TotalTimeoutMs = 8000;
    out->VcpuMask = 0xFFFFFFFF;
    out->StepCount = 0;
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_SNAPSHOT, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    

    // Additional: PCI config for storage controller
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_PCI_CONFIG,
        .TargetId = (0 << 24) | (17 << 16) | (0 << 8) | 0x00, // Example NVMe
        .PayloadValue = 0x144D1987, // Samsung
        .TimeoutUs = 100000,
        .RequiresFlush = TRUE,
        .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_EPT_REMAP,
        .TargetId = 0x77860000, // Example ACPI region
        .PayloadValue = 0, // Will be set to shadow page
        .TimeoutUs = 200000,
        .RequiresBarrier = TRUE,
        .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CACHE_FLUSH,
        .TargetId = 0xFFFF000000000000ULL,
        .PayloadValue = 0x100000000ULL,
        .TimeoutUs = 200000,
        .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_LATENCY, .PayloadValue = 3000, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_INTEGRITY, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_RELEASE_SNAPSHOT, .TimeoutUs = 10000, .IsCritical = FALSE
    };
    
    return STATUS_SUCCESS;
}

NTSTATUS HicBuildMission_StealthProfileSwitch(PHIC_MISSION_REQUEST out, AD_STEALTH_PROFILE profile, UINT64 correlationId)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(out, sizeof(HIC_MISSION_REQUEST));
    out->Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
    out->Priority = HIC_PRIORITY_CRITICAL;
    out->CorrelationId = correlationId;
    out->TotalTimeoutMs = 5000;
    out->VcpuMask = 0xFFFFFFFF;
    out->StepCount = 0;
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_SNAPSHOT, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    // Anti-detection profile switch is atomic via existing API
    // We wrap it in a mission for correlation/telemetry
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_MSR_WRITE, // Placeholder - actual switch via AntiDetectionSetProfile
        .TargetId = (UINT32)profile,
        .TimeoutUs = 100000,
        .RequiresBarrier = TRUE,
        .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_LATENCY, .PayloadValue = 2000, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_INTEGRITY, .TimeoutUs = 100000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_RELEASE_SNAPSHOT, .TimeoutUs = 10000, .IsCritical = FALSE
    };
    
    return STATUS_SUCCESS;
}

NTSTATUS HicBuildMission_HardwareReprofile(PHIC_MISSION_REQUEST out, UINT64 correlationId)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(out, sizeof(HIC_MISSION_REQUEST));
    out->Type = HIC_MISSION_HARDWARE_REPROFILE;
    out->Priority = HIC_PRIORITY_CRITICAL;
    out->CorrelationId = correlationId;
    out->TotalTimeoutMs = 15000;
    out->VcpuMask = 0xFFFFFFFF;
    out->StepCount = 0;
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_SNAPSHOT, .TimeoutUs = 200000, .IsCritical = TRUE
    };
    
    // Full reprofile: MSR + CPUID + CR + PCI + EPT + MMIO
    // This is a template - actual values come from hardware discovery
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_MSR_WRITE, .TargetId = 0x10, .PayloadValue = 0,
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_MSR_WRITE, .TargetId = 0x3A, .PayloadValue = 0, // IA32_FEATURE_CONTROL
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    
    // CPUID masks
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CPUID_MASK, .TargetId = (1<<16)|(0<<8)|2, .PayloadValue = 0, .PayloadConfig = 0x1,
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CPUID_MASK, .TargetId = (0x40000000<<16)|(0<<8)|0, .PayloadValue = 0, .PayloadConfig = 0xFFFFFFFF, // Hypervisor leaf
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    
    // CR shadows
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CR_SHADOW, .TargetId = 0, .PayloadValue = 0x80050033, .PayloadConfig = 0xFFFFFFFF,
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CR_SHADOW, .TargetId = 4, .PayloadValue = 0x00000678, .PayloadConfig = 0xFFFFFFFF,
        .TimeoutUs = 50000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    

    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_PCI_CONFIG, .TargetId = (0<<24)|(0<<16)|(0<<8)|0x00, .PayloadValue = 0x8086,
        .TimeoutUs = 100000, .RequiresFlush = TRUE, .IsCritical = TRUE
    };
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_PCI_CONFIG, .TargetId = (0<<24)|(2<<16)|(0<<8)|0x00, .PayloadValue = 0x8086,
        .TimeoutUs = 100000, .RequiresFlush = TRUE, .IsCritical = TRUE
    };
    
    // EPT remaps for SMBIOS/ACPI
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_EPT_REMAP, .TargetId = 0x77862000, .PayloadValue = 0, // SMBIOS
        .TimeoutUs = 200000, .RequiresBarrier = TRUE, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_CACHE_FLUSH, .TargetId = 0xFFFF000000000000ULL, .PayloadValue = 0x100000000ULL,
        .TimeoutUs = 500000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_LATENCY, .PayloadValue = 10000, .TimeoutUs = 200000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_VERIFY_INTEGRITY, .TimeoutUs = 200000, .IsCritical = TRUE
    };
    
    out->Steps[out->StepCount++] = (HIC_MISSION_STEP){
        .Type = HIC_OP_STEP_RELEASE_SNAPSHOT, .TimeoutUs = 10000, .IsCritical = FALSE
    };
    
    return STATUS_SUCCESS;
}