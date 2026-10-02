// ============================================================================
// ghost_mode_engine.c — Ghost-Mode Stealth Engine Implementation
// Silent Telemetry, Shadow Command Path, Anti-Forensics
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "ghost_mode_engine.h"
#include "hvcore.h"
#include "timing_comp.h"
#include "hv_resilience.h"

// ============================================================================
// Global State
// ============================================================================
GHOST_MODE_STATE_CONTEXT g_GhostModeState = {0};

// ============================================================================
// Internal Helper Functions
// ============================================================================

// Xorshift64* for fast PRNG (used in jitter, key rotation, mimicry selection)
static __forceinline UINT64 GhostXorshift64(UINT64* state) {
    UINT64 x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

// Fast atomic buffer write with memory spreading
static BOOLEAN GhostTelemetryWriteAtomic(PGHOST_MODE_STATE_CONTEXT ctx, const VOID* data, UINT32 size) {
    if (!ctx->Telemetry.BufferInitialized || size > GHOST_TELEMETRY_BUFFER_SIZE / 4)
        return FALSE;

    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Telemetry.BufferLock, &oldIrql);

    UINT64 writeIdx = ctx->Telemetry.WriteIndex;
    UINT64 nextIdx = (writeIdx + size) % GHOST_TELEMETRY_BUFFER_SIZE;
    UINT64 readIdx = ctx->Telemetry.ReadIndex;

    // Check for overflow (would overwrite unread data)
    if ((nextIdx > writeIdx && nextIdx >= readIdx) ||
        (nextIdx <= writeIdx && (nextIdx >= readIdx || writeIdx < readIdx))) {
        
        // Rate limiting: drop performance/debug events first
        ctx->Telemetry.EventsDropped++;
        ctx->Telemetry.RateLimited = TRUE;
        KeReleaseSpinLock(&ctx->Telemetry.BufferLock, oldIrql);
        return FALSE;
    }

    // Write to ring buffer (spread across pages for cache line distribution)
    UINT8* buffer = ctx->Telemetry.RingBuffer;
    const UINT8* src = (const UINT8*)data;
    
    // Simple copy - in production would distribute across pages
    if (writeIdx + size <= GHOST_TELEMETRY_BUFFER_SIZE) {
        RtlCopyMemory(buffer + writeIdx, src, size);
    } else {
        UINT32 firstPart = GHOST_TELEMETRY_BUFFER_SIZE - (UINT32)writeIdx;
        RtlCopyMemory(buffer + writeIdx, src, firstPart);
        RtlCopyMemory(buffer, src + firstPart, size - firstPart);
    }

    ctx->Telemetry.WriteIndex = nextIdx;
    ctx->Telemetry.RateLimited = FALSE;
    KeReleaseSpinLock(&ctx->Telemetry.BufferLock, oldIrql);
    return TRUE;
}

// Initialize mimicry templates with realistic driver signatures
static VOID GhostCommInitMimicryPool(PGHOST_MODE_STATE_CONTEXT ctx) {
    // NDIS Receive template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_RX].Type = GHOST_MIMICRY_NETWORK_RX;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_RX].SignatureSize = 16;
    // Fake NDIS_NET_BUFFER_LIST header pattern
    UINT8 ndisRxSig[16] = {0x4E, 0x44, 0x49, 0x53, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_RX].Signature, ndisRxSig, 16);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_RX].MinPayloadSize = 64;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_RX].MaxPayloadSize = 1514;

    // NDIS Send template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_TX].Type = GHOST_MIMICRY_NETWORK_TX;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_TX].SignatureSize = 16;
    UINT8 ndisTxSig[16] = {0x4E, 0x44, 0x49, 0x53, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_TX].Signature, ndisTxSig, 16);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_TX].MinPayloadSize = 64;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_NETWORK_TX].MaxPayloadSize = 1514;

    // Storage Read template (SCSI CDB-like)
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_READ].Type = GHOST_MIMICRY_STORAGE_READ;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_READ].SignatureSize = 16;
    UINT8 storReadSig[16] = {0x53, 0x43, 0x53, 0x49, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_READ].Signature, storReadSig, 16);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_READ].MinPayloadSize = 512;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_READ].MaxPayloadSize = 4096;

    // Storage Write template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_WRITE].Type = GHOST_MIMICRY_STORAGE_WRITE;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_WRITE].SignatureSize = 16;
    UINT8 storWriteSig[16] = {0x53, 0x43, 0x53, 0x49, 0x2A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_WRITE].Signature, storWriteSig, 16);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_WRITE].MinPayloadSize = 512;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_STORAGE_WRITE].MaxPayloadSize = 4096;

    // USB Control template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_USB_CONTROL].Type = GHOST_MIMICRY_USB_CONTROL;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_USB_CONTROL].SignatureSize = 8;
    UINT8 usbCtrlSig[8] = {0x55, 0x53, 0x42, 0x43, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_USB_CONTROL].Signature, usbCtrlSig, 8);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_USB_CONTROL].MinPayloadSize = 8;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_USB_CONTROL].MaxPayloadSize = 256;

    // HID Input template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_HID_INPUT].Type = GHOST_MIMICRY_HID_INPUT;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_HID_INPUT].SignatureSize = 8;
    UINT8 hidSig[8] = {0x48, 0x49, 0x44, 0x20, 0x01, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_HID_INPUT].Signature, hidSig, 8);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_HID_INPUT].MinPayloadSize = 4;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_HID_INPUT].MaxPayloadSize = 64;

    // ACPI Event template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_ACPI_EVENT].Type = GHOST_MIMICRY_ACPI_EVENT;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_ACPI_EVENT].SignatureSize = 8;
    UINT8 acpiSig[8] = {0x41, 0x43, 0x50, 0x49, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_ACPI_EVENT].Signature, acpiSig, 8);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_ACPI_EVENT].MinPayloadSize = 16;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_ACPI_EVENT].MaxPayloadSize = 128;

    // WMI Query template
    ctx->Communication.MimicryPool[GHOST_MIMICRY_WMI_QUERY].Type = GHOST_MIMICRY_WMI_QUERY;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_WMI_QUERY].SignatureSize = 8;
    UINT8 wmiSig[8] = {0x57, 0x4D, 0x49, 0x20, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(ctx->Communication.MimicryPool[GHOST_MIMICRY_WMI_QUERY].Signature, wmiSig, 8);
    ctx->Communication.MimicryPool[GHOST_MIMICRY_WMI_QUERY].MinPayloadSize = 32;
    ctx->Communication.MimicryPool[GHOST_MIMICRY_WMI_QUERY].MaxPayloadSize = 256;

    // Initialize timestamps and use counts
    for (int i = 0; i < GHOST_COMM_MIMICRY_POOL_SIZE; i++) {
        ctx->Communication.MimicryPool[i].LastUsedTimestamp = 0;
        ctx->Communication.MimicryPool[i].UseCount = 0;
    }
}

// Select mimicry type based on payload size and rotation
static GHOST_MIMICRY_TYPE GhostCommSelectMimicryType(PGHOST_MODE_STATE_CONTEXT ctx, UINT32 payloadSize) {
    UINT64 bestScore = 0xFFFFFFFFFFFFFFFFULL;
    GHOST_MIMICRY_TYPE bestType = GHOST_MIMICRY_NETWORK_RX;
    
    for (int i = 0; i < GHOST_COMM_MIMICRY_POOL_SIZE; i++) {
        PGHOST_MIMICRY_TEMPLATE tmpl = &ctx->Communication.MimicryPool[i];
        if (payloadSize >= tmpl->MinPayloadSize && payloadSize <= tmpl->MaxPayloadSize) {
            // Score based on least recently used + use count
            UINT64 score = tmpl->LastUsedTimestamp + (tmpl->UseCount * 1000);
            if (score < bestScore) {
                bestScore = score;
                bestType = tmpl->Type;
            }
        }
    }
    return bestType;
}

// ============================================================================
// Initialization / Cleanup
// ============================================================================

NTSTATUS GhostModeInit(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    if (ctx->GlobalInitialized) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_ALREADY_INITIALIZED;
    }
    
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->CurrentState = GHOST_MODE_OFF;
    ctx->PreviousState = GHOST_MODE_OFF;
    
    // Initialize spin locks
    KeInitializeSpinLock(&ctx->Telemetry.BufferLock);
    KeInitializeSpinLock(&ctx->Communication.CommLock);
    KeInitializeSpinLock(&ctx->ShadowPath.ShadowLock);
    KeInitializeSpinLock(&ctx->GlobalLock);
    
    // Initialize shadow queue event
    KeInitializeEvent(&ctx->ShadowPath.CommandQueue.QueueEvent, NotificationEvent, FALSE);
    
    // Default thresholds
    ctx->Thresholds.MaxTelemetryOverheadCycles = 500;      // 500 cycles max per VM-exit
    ctx->Thresholds.MaxCommOverheadCycles = 1000;          // 1000 cycles max for comm
    ctx->Thresholds.SignatureDetectionThreshold = 1500;    // Combined threshold
    ctx->Thresholds.AutoEnterTotalSilence = TRUE;
    
    // Allocate telemetry buffer (spread across pages)
    ctx->Telemetry.RingBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, GHOST_TELEMETRY_BUFFER_SIZE, 'mTsG');
    if (!ctx->Telemetry.RingBuffer) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(ctx->Telemetry.RingBuffer, GHOST_TELEMETRY_BUFFER_SIZE);
    ctx->Telemetry.BufferInitialized = TRUE;
    
    // Initialize communication subsystem
    ctx->Communication.Dispatcher.CurrentXorKey = 0xDEADBEEF ^ (UINT32)KeQueryInterruptTimePrecise(NULL);
    ctx->Communication.Dispatcher.KeyRotationTimestamp = KeQueryInterruptTimePrecise(NULL);
    KeInitializeSpinLock(&ctx->Communication.Dispatcher.DispatchLock);
    
    // Initialize base function codes (from hvcore.h IOCTL definitions)
    ctx->Communication.Dispatcher.BaseFunctionCodes[0] = 0xA00; // HV_START
    ctx->Communication.Dispatcher.BaseFunctionCodes[1] = 0xA01; // HV_STOP
    ctx->Communication.Dispatcher.BaseFunctionCodes[2] = 0xA02; // HV_STATUS
    ctx->Communication.Dispatcher.BaseFunctionCodes[3] = 0xA03; // SHADOW_TEST
    ctx->Communication.Dispatcher.BaseFunctionCodes[4] = 0xA04; // SHADOW_LOAD_PROFILE
    ctx->Communication.Dispatcher.BaseFunctionCodes[5] = 0xA05; // SHADOW_UNLOAD_PROFILE
    ctx->Communication.Dispatcher.BaseFunctionCodes[6] = 0xA06; // SMBIOS_DISCOVER
    ctx->Communication.Dispatcher.BaseFunctionCodes[7] = 0xA07; // P3CHECK
    ctx->Communication.Dispatcher.BaseFunctionCodes[8] = 0xA08; // PCI_CFG
    ctx->Communication.Dispatcher.BaseFunctionCodes[9] = 0xA09; // MMIO_TRAP_SET
    ctx->Communication.Dispatcher.BaseFunctionCodes[10] = 0xA0A; // MMIO_TRAP_CLEAR
    ctx->Communication.Dispatcher.BaseFunctionCodes[11] = 0xA0B; // MMIO_STAT
    ctx->Communication.Dispatcher.BaseFunctionCodes[12] = 0xA0C; // MMIO_EMUL_SET
    ctx->Communication.Dispatcher.BaseFunctionCodes[13] = 0xA0D; // PHYS_WRITE
    
    // Initial mask
    GhostCommRotateXorKey();
    ctx->Communication.Initialized = TRUE;
    
    // Initialize mimicry pool
    GhostCommInitMimicryPool(ctx);
    
    // Initialize shadow command queue
    ctx->ShadowPath.CommandQueue.Head = 0;
    ctx->ShadowPath.CommandQueue.Tail = 0;
    ctx->ShadowPath.CommandQueue.WorkerActive = FALSE;
    ctx->ShadowPath.CommandQueue.ShutdownRequested = FALSE;
    KeInitializeSpinLock(&ctx->ShadowPath.CommandQueue.QueueLock);
    
    ctx->GlobalInitialized = TRUE;
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
    
    KdPrint(("GhostMode: Initialized (OFF state)\n"));
    return STATUS_SUCCESS;
}

VOID GhostModeCleanup(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    if (!ctx->GlobalInitialized) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return;
    }
    
    // Shutdown shadow worker thread
    if (ctx->ShadowPath.CommandQueue.WorkerActive) {
        ctx->ShadowPath.CommandQueue.ShutdownRequested = TRUE;
        KeSetEvent(&ctx->ShadowPath.CommandQueue.QueueEvent, 0, FALSE);
        // Note: In production, wait for thread termination with timeout
    }
    
    // Free telemetry buffer
    if (ctx->Telemetry.RingBuffer) {
        ExFreePoolWithTag(ctx->Telemetry.RingBuffer, 'mTsG');
        ctx->Telemetry.RingBuffer = NULL;
        ctx->Telemetry.BufferInitialized = FALSE;
    }
    
    // Free spread buffer pages
    for (int i = 0; i < GHOST_TELEMETRY_MEMORY_SPREAD_PAGES; i++) {
        if (ctx->Telemetry.BufferVa[i]) {
            MmFreeContiguousMemory(ctx->Telemetry.BufferVa[i]);
            ctx->Telemetry.BufferVa[i] = NULL;
        }
    }
    
    ctx->CurrentState = GHOST_MODE_OFF;
    ctx->GlobalInitialized = FALSE;
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
    
    KdPrint(("GhostMode: Cleaned up\n"));
}

NTSTATUS GhostModeActivate(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    if (!ctx->GlobalInitialized) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_UNSUCCESSFUL;
    }
    
    if (ctx->CurrentState == GHOST_MODE_ACTIVE || ctx->CurrentState == GHOST_MODE_STABILITY) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_SUCCESS; // Already active
    }
    
    ctx->PreviousState = ctx->CurrentState;
    ctx->CurrentState = GHOST_MODE_STANDBY;
    ctx->StateEnterTimestamp = KeQueryInterruptTimePrecise(NULL);
    ctx->StateTransitionCount++;
    
    // Start shadow worker thread
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    
    NTSTATUS status = PsCreateSystemThread(
        &ctx->ShadowPath.CommandQueue.WorkerThreadHandle,
        THREAD_ALL_ACCESS,
        &oa,
        NULL,
        NULL,
        (PKSTART_ROUTINE)GhostShadowProcessQueue,
        NULL
    );
    
    if (NT_SUCCESS(status)) {
        // Set low priority
        PETHREAD threadObj;
        status = ObReferenceObjectByHandle(
            ctx->ShadowPath.CommandQueue.WorkerThreadHandle,
            THREAD_SET_INFORMATION,
            *PsThreadType,
            KernelMode,
            (PVOID*)&threadObj,
            NULL
        );
        if (NT_SUCCESS(status)) {
            KPRIORITY priority = GHOST_SHADOW_THREAD_PRIORITY;
            ZwSetInformationThread(
                ctx->ShadowPath.CommandQueue.WorkerThreadHandle,
                ThreadPriority,
                &priority,
                sizeof(priority)
            );
            ObDereferenceObject(threadObj);
        }
        ctx->ShadowPath.CommandQueue.WorkerActive = TRUE;
    }
    
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
    
    KdPrint(("GhostMode: Activated -> STANDBY\n"));
    return STATUS_SUCCESS;
}

VOID GhostModeDeactivate(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    if (ctx->CurrentState == GHOST_MODE_OFF) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return;
    }
    
    ctx->PreviousState = ctx->CurrentState;
    ctx->CurrentState = GHOST_MODE_OFF;
    ctx->StateEnterTimestamp = KeQueryInterruptTimePrecise(NULL);
    ctx->StateTransitionCount++;
    
    // Signal worker thread to shutdown
    ctx->ShadowPath.CommandQueue.ShutdownRequested = TRUE;
    KeSetEvent(&ctx->ShadowPath.CommandQueue.QueueEvent, 0, FALSE);
    
    // Emergency flush critical telemetry
    GhostTelemetryEmergencyFlush();
    
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
    
    KdPrint(("GhostMode: Deactivated -> OFF\n");
}

// ============================================================================
// State Management
// ============================================================================

GHOST_MODE_STATE GhostModeGetState(VOID) {
    return g_GhostModeState.CurrentState;
}

NTSTATUS GhostModeSetState(GHOST_MODE_STATE newState) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    if (!ctx->GlobalInitialized) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_UNSUCCESSFUL;
    }
    
    // Validate state transitions
    BOOLEAN validTransition = FALSE;
    switch (ctx->CurrentState) {
        case GHOST_MODE_OFF:
            validTransition = (newState == GHOST_MODE_STANDBY);
            break;
        case GHOST_MODE_STANDBY:
            validTransition = (newState == GHOST_MODE_ACTIVE || newState == GHOST_MODE_OFF);
            break;
        case GHOST_MODE_ACTIVE:
            validTransition = (newState == GHOST_MODE_STABILITY || newState == GHOST_MODE_STANDBY || newState == GHOST_MODE_TOTAL_SILENCE);
            break;
        case GHOST_MODE_STABILITY:
            validTransition = (newState == GHOST_MODE_ACTIVE || newState == GHOST_MODE_TOTAL_SILENCE || newState == GHOST_MODE_OFF);
            break;
        case GHOST_MODE_TOTAL_SILENCE:
            validTransition = (newState == GHOST_MODE_OFF); // Only exit to OFF
            break;
    }
    
    if (!validTransition) {
        KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
        return STATUS_INVALID_DEVICE_STATE;
    }
    
    ctx->PreviousState = ctx->CurrentState;
    ctx->CurrentState = newState;
    ctx->StateEnterTimestamp = KeQueryInterruptTimePrecise(NULL);
    ctx->StateTransitionCount++;
    
    // Log state transition
    struct {
        GHOST_TELEMETRY_EVENT_TYPE type;
        GHOST_TELEMETRY_PRIORITY priority;
        UINT64 timestamp;
        GHOST_MODE_STATE oldState;
        GHOST_MODE_STATE newState;
    } event = {
        .type = GHOST_TEL_MODE_TRANSITION,
        .priority = GHOST_TEL_PRIO_STATE_CHANGE,
        .timestamp = ctx->StateEnterTimestamp,
        .oldState = ctx->PreviousState,
        .newState = newState
    };
    GhostTelemetryWriteAtomic(ctx, &event, sizeof(event));
    
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
    
    KdPrint(("GhostMode: State transition %d -> %d\n", ctx->PreviousState, newState));
    return STATUS_SUCCESS;
}

VOID GhostModeCheckStabilityThresholds(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (ctx->CurrentState != GHOST_MODE_ACTIVE && ctx->CurrentState != GHOST_MODE_STANDBY)
        return;
    
    // This would be called periodically from a timer or VM-exit path
    // Check if combined overhead exceeds signature detection threshold
    
    UINT64 telemetryOverhead = ctx->Telemetry.EventsDropped > 0 ? 
        (ctx->Telemetry.EventsDropped * 100) : 0; // Proxy for overhead
    UINT64 commOverhead = ctx->Communication.Dispatcher.CurrentXorKey ? 200 : 0; // Proxy
    
    UINT64 totalOverhead = telemetryOverhead + commOverhead;
    
    if (totalOverhead > ctx->Thresholds.SignatureDetectionThreshold) {
        if (ctx->CurrentState != GHOST_MODE_STABILITY) {
            GhostModeSetState(GHOST_MODE_STABILITY);
            KdPrint(("GhostMode: STABILITY threshold exceeded (overhead=%llu)\n", totalOverhead));
        }
        
        if (ctx->Thresholds.AutoEnterTotalSilence && totalOverhead > (ctx->Thresholds.SignatureDetectionThreshold * 2)) {
            GhostModeSetState(GHOST_MODE_TOTAL_SILENCE);
            KdPrint(("GhostMode: TOTAL SILENCE activated (overhead=%llu)\n", totalOverhead));
        }
    } else if (ctx->CurrentState == GHOST_MODE_STABILITY) {
        // Recovery: overhead normalized
        GhostModeSetState(GHOST_MODE_ACTIVE);
        KdPrint(("GhostMode: Recovered to ACTIVE (overhead=%llu)\n", totalOverhead));
    }
}

// ============================================================================
// Silent Telemetry
// ============================================================================

VOID GhostTelemetryLogEvent(
    GHOST_TELEMETRY_EVENT_TYPE type,
    GHOST_TELEMETRY_PRIORITY priority,
    PVCPU vcpu,
    PVOID data,
    UINT32 dataSize
) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized || ctx->CurrentState == GHOST_MODE_OFF)
        return;
    
    // In TOTAL_SILENCE, only log critical failures
    if (ctx->CurrentState == GHOST_MODE_TOTAL_SILENCE && 
        type != GHOST_TEL_CRITICAL_FAILURE) {
        return;
    }
    
    // Rate limiting: drop low-priority events under pressure
    if (ctx->Telemetry.RateLimited) {
        if (priority >= GHOST_TEL_PRIO_PERFORMANCE) {
            ctx->Telemetry.EventsDropped++;
            if (priority == GHOST_TEL_PRIO_PERFORMANCE)
                ctx->Telemetry.PerformanceEventCount++;
            return;
        }
    }
    
    // Build event structure
    struct {
        GHOST_TELEMETRY_EVENT_TYPE type;
        GHOST_TELEMETRY_PRIORITY priority;
        UINT64 timestamp;
        UINT32 vcpuIndex;
        UINT32 dataSize;
        UINT8 payload[256]; // Max inline payload
    } event = {0};
    
    event.type = type;
    event.priority = priority;
    event.timestamp = KeQueryInterruptTimePrecise(NULL);
    event.vcpuIndex = vcpu ? vcpu->CpuIndex : 0xFFFFFFFF;
    event.dataSize = min(dataSize, 256);
    
    if (data && event.dataSize > 0) {
        RtlCopyMemory(event.payload, data, event.dataSize);
    }
    
    // Update counters
    if (priority == GHOST_TEL_PRIO_CRITICAL_FAILURE)
        ctx->Telemetry.CriticalEventCount++;
    else if (priority == GHOST_TEL_PRIO_PERFORMANCE)
        ctx->Telemetry.PerformanceEventCount++;
    
    ctx->TotalTelemetryEvents++;
    
    // Atomic write to ring buffer
    GhostTelemetryWriteAtomic(ctx, &event, sizeof(GHOST_TELEMETRY_EVENT_TYPE) + 
                                        sizeof(GHOST_TELEMETRY_PRIORITY) + 
                                        sizeof(UINT64) + sizeof(UINT32) * 2 + event.dataSize);
}

// Called from idle loop or power state transitions
VOID GhostTelemetryProcessIdleWindow(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized || !ctx->Telemetry.BufferInitialized)
        return;
    
    UINT64 now = KeQueryInterruptTimePrecise(NULL);
    UINT64 elapsedMs = (now - ctx->Telemetry.LastFlushTimestamp) / 10000; // 100ns -> ms
    
    if (elapsedMs < GHOST_TELEMETRY_RATE_LIMIT_MS)
        return;
    
    // Process buffer during idle - in production would flush to secure storage
    // or transmit via covert channel. Here we just advance read index.
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Telemetry.BufferLock, &oldIrql);
    
    UINT64 readIdx = ctx->Telemetry.ReadIndex;
    UINT64 writeIdx = ctx->Telemetry.WriteIndex;
    
    if (readIdx != writeIdx) {
        // Simulate processing: just advance read pointer
        // Real implementation would encrypt and exfiltrate
        ctx->Telemetry.ReadIndex = writeIdx; // Consume all for now
        ctx->Telemetry.EventsFlushed += (writeIdx > readIdx) ? 
            (writeIdx - readIdx) : (GHOST_TELEMETRY_BUFFER_SIZE - readIdx + writeIdx);
        ctx->Telemetry.LastFlushTimestamp = now;
    }
    
    ctx->Telemetry.RateLimited = FALSE; // Reset rate limit after idle processing
    KeReleaseSpinLock(&ctx->Telemetry.BufferLock, oldIrql);
}

NTSTATUS GhostTelemetryFlushBuffer(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->Telemetry.BufferInitialized || !outBuffer || !outSize)
        return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Telemetry.BufferLock, &oldIrql);
    
    UINT64 readIdx = ctx->Telemetry.ReadIndex;
    UINT64 writeIdx = ctx->Telemetry.WriteIndex;
    UINT64 available = (writeIdx >= readIdx) ? (writeIdx - readIdx) : 
                       (GHOST_TELEMETRY_BUFFER_SIZE - readIdx + writeIdx);
    
    UINT32 copySize = (UINT32)min((UINT64)bufferSize, available);
    
    if (copySize > 0) {
        UINT8* buffer = ctx->Telemetry.RingBuffer;
        if (readIdx + copySize <= GHOST_TELEMETRY_BUFFER_SIZE) {
            RtlCopyMemory(outBuffer, buffer + readIdx, copySize);
        } else {
            UINT32 firstPart = GHOST_TELEMETRY_BUFFER_SIZE - (UINT32)readIdx;
            RtlCopyMemory(outBuffer, buffer + readIdx, firstPart);
            RtlCopyMemory((UINT8*)outBuffer + firstPart, buffer, copySize - firstPart);
        }
        ctx->Telemetry.ReadIndex = (readIdx + copySize) % GHOST_TELEMETRY_BUFFER_SIZE;
    }
    
    *outSize = copySize;
    KeReleaseSpinLock(&ctx->Telemetry.BufferLock, oldIrql);
    
    return STATUS_SUCCESS;
}

VOID GhostTelemetryEmergencyFlush(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    // In emergency, only keep critical failure events
    // This would encrypt and send critical events via most covert channel
    KdPrint(("GhostMode: EMERGENCY FLUSH - Critical events: %llu\n", ctx->Telemetry.CriticalEventCount));
    
    // Reset buffer but preserve critical event count
    ctx->Telemetry.WriteIndex = 0;
    ctx->Telemetry.ReadIndex = 0;
    ctx->Telemetry.EventsDropped = 0;
    ctx->Telemetry.PerformanceEventCount = 0;
}

// ============================================================================
// Obfuscated Communication
// ============================================================================

UINT32 GhostCommGetMaskedFunctionCode(UINT32 baseFunctionCode) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Communication.CommLock, &oldIrql);
    
    // Auto-rotate key if interval exceeded
    UINT64 now = KeQueryInterruptTimePrecise(NULL);
    if ((now - ctx->Communication.Dispatcher.KeyRotationTimestamp) / 10000 > GHOST_COMM_XOR_KEY_ROTATE_MS) {
        GhostCommRotateXorKey();
    }
    
    // Find matching base code
    UINT32 maskedCode = baseFunctionCode; // Default passthrough
    for (int i = 0; i < 16; i++) {
        if (ctx->Communication.Dispatcher.BaseFunctionCodes[i] == baseFunctionCode) {
            maskedCode = ctx->Communication.Dispatcher.MaskedFunctionCodes[i];
            break;
        }
    }
    
    KeReleaseSpinLock(&ctx->Communication.CommLock, oldIrql);
    return maskedCode;
}

NTSTATUS GhostCommObfuscatePayload(
    PVOID inputBuffer,
    UINT32 inputLength,
    PVOID outputBuffer,
    PUINT32 outputLength,
    GHOST_MIMICRY_TYPE mimicryType
) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!inputBuffer || !outputBuffer || !outputLength || inputLength > GHOST_COMM_MAX_PAYLOAD)
        return STATUS_INVALID_PARAMETER;
    
    PGHOST_MIMICRY_TEMPLATE tmpl = &ctx->Communication.MimicryPool[mimicryType];
    UINT32 totalSize = tmpl->SignatureSize + inputLength;
    
    if (totalSize > GHOST_COMM_MAX_PAYLOAD)
        return STATUS_BUFFER_TOO_SMALL;
    
    // Apply mimicry header
    RtlCopyMemory(outputBuffer, tmpl->Signature, tmpl->SignatureSize);
    
    // XOR encrypt payload with current key
    UINT8* payload = (UINT8*)outputBuffer + tmpl->SignatureSize;
    const UINT8* src = (const UINT8*)inputBuffer;
    UINT32 key = ctx->Communication.Dispatcher.CurrentXorKey;
    
    for (UINT32 i = 0; i < inputLength; i++) {
        payload[i] = src[i] ^ (UINT8)(key ^ (i * 0x9E3779B9));
    }
    
    *outputLength = totalSize;
    
    // Update mimicry stats
    tmpl->LastUsedTimestamp = KeQueryInterruptTimePrecise(NULL);
    tmpl->UseCount++;
    ctx->TotalCommandsObfuscated++;
    
    return STATUS_SUCCESS;
}

NTSTATUS GhostCommDeobfuscatePayload(
    PVOID inputBuffer,
    UINT32 inputLength,
    PVOID outputBuffer,
    PUINT32 outputLength
) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!inputBuffer || !outputBuffer || !outputLength || inputLength < 8)
        return STATUS_INVALID_PARAMETER;
    
    // Detect mimicry type from signature
    GHOST_MIMICRY_TYPE detectedType = GHOST_MIMICRY_NETWORK_RX;
    UINT32 signatureSize = 0;
    
    for (int i = 0; i < GHOST_COMM_MIMICRY_POOL_SIZE; i++) {
        PGHOST_MIMICRY_TEMPLATE tmpl = &ctx->Communication.MimicryPool[i];
        if (inputLength >= tmpl->SignatureSize &&
            RtlCompareMemory(inputBuffer, tmpl->Signature, tmpl->SignatureSize) == tmpl->SignatureSize) {
            detectedType = tmpl->Type;
            signatureSize = tmpl->SignatureSize;
            break;
        }
    }
    
    if (signatureSize == 0)
        return STATUS_DATA_ERROR; // Not our protocol
    
    UINT32 payloadSize = inputLength - signatureSize;
    if (payloadSize > GHOST_COMM_MAX_PAYLOAD)
        return STATUS_BUFFER_TOO_SMALL;
    
    // XOR decrypt with current key (or try recent keys for rotation tolerance)
    const UINT8* payload = (const UINT8*)inputBuffer + signatureSize;
    UINT8* dst = (UINT8*)outputBuffer;
    UINT32 key = ctx->Communication.Dispatcher.CurrentXorKey;
    
    for (UINT32 i = 0; i < payloadSize; i++) {
        dst[i] = payload[i] ^ (UINT8)(key ^ (i * 0x9E3779B9));
    }
    
    *outputLength = payloadSize;
    return STATUS_SUCCESS;
}

VOID GhostCommApplyJitter(VOID) {
    UINT32 jitterUs = GhostCommGenerateJitterUs();
    if (jitterUs > 0) {
        // Busy-wait for micro-jitter (KeStallExecutionProcessor has ~1µs granularity)
        KeStallExecutionProcessor(jitterUs);
    }
}

UINT32 GhostCommGenerateJitterUs(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    UINT64 jitter = GhostXorshift64(&ctx->Communication.JitterSeed);
    UINT32 range = GHOST_COMM_JITTER_MAX_US - GHOST_COMM_JITTER_MIN_US;
    UINT32 result = GHOST_COMM_JITTER_MIN_US + (UINT32)(jitter % range);
    
    ctx->TotalJitterCycles += result * 1000; // Approximate cycles (1µs ≈ 1000 cycles at 1GHz)
    ctx->Communication.LastJitterTimestamp = KeQueryInterruptTimePrecise(NULL);
    
    return result;
}

VOID GhostCommRotateXorKey(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Communication.Dispatcher.DispatchLock, &oldIrql);
    
    // Generate new XOR key from hardware entropy + time
    UINT64 entropy = __rdtsc() ^ KeQueryInterruptTimePrecise(NULL);
    ctx->Communication.Dispatcher.CurrentXorKey = (UINT32)(entropy ^ (entropy >> 32) ^ 0x9E3779B9);
    ctx->Communication.Dispatcher.KeyRotationTimestamp = KeQueryInterruptTimePrecise(NULL);
    
    // Remask all function codes
    for (int i = 0; i < 16; i++) {
        if (ctx->Communication.Dispatcher.BaseFunctionCodes[i] != 0) {
            ctx->Communication.Dispatcher.MaskedFunctionCodes[i] = 
                ctx->Communication.Dispatcher.BaseFunctionCodes[i] ^ ctx->Communication.Dispatcher.CurrentXorKey;
        }
    }
    
    KeReleaseSpinLock(&ctx->Communication.Dispatcher.DispatchLock, oldIrql);
}

// ============================================================================
// Shadow Command Path
// ============================================================================

NTSTATUS GhostShadowQueueCommand(
    UINT32 maskedFunctionCode,
    PVOID inputBuffer,
    UINT32 inputLength,
    PVOID outputBuffer,
    UINT32 outputLength,
    PVOID callerContext,
    GHOST_MIMICRY_TYPE mimicryType,
    BOOLEAN requiresResponse,
    BOOLEAN isCritical
) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized || !ctx->ShadowPath.CommandQueue.WorkerActive)
        return STATUS_UNSUCCESSFUL;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->ShadowPath.CommandQueue.QueueLock, &oldIrql);
    
    LONG head = ctx->ShadowPath.CommandQueue.Head;
    LONG nextHead = (head + 1) % GHOST_SHADOW_QUEUE_DEPTH;
    
    if (nextHead == ctx->ShadowPath.CommandQueue.Tail) {
        // Queue full
        ctx->ShadowPath.CommandsDropped++;
        KeReleaseSpinLock(&ctx->ShadowPath.CommandQueue.QueueLock, oldIrql);
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    PGHOST_SHADOW_COMMAND cmd = &ctx->ShadowPath.CommandQueue.Commands[head];
    cmd->CommandId = (UINT32)InterlockedIncrement64((PLONG64)&ctx->ShadowPath.CommandsProcessed);
    cmd->MaskedFunctionCode = maskedFunctionCode;
    cmd->InputBuffer = inputBuffer;
    cmd->InputLength = inputLength;
    cmd->OutputBuffer = outputBuffer;
    cmd->OutputLength = outputLength;
    cmd->CallerContext = callerContext;
    cmd->SubmitTimestamp = KeQueryInterruptTimePrecise(NULL);
    cmd->MimicryType = mimicryType;
    cmd->RequiresResponse = requiresResponse;
    cmd->IsCritical = isCritical;
    
    ctx->ShadowPath.CommandQueue.Head = nextHead;
    ctx->TotalShadowCommands++;
    
    KeReleaseSpinLock(&ctx->ShadowPath.CommandQueue.QueueLock, oldIrql);
    
    // Signal worker
    KeSetEvent(&ctx->ShadowPath.CommandQueue.QueueEvent, 0, FALSE);
    
    return STATUS_SUCCESS;
}

// Worker thread - processes commands in system context, not caller context
VOID GhostShadowProcessQueue(VOID) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    PGHOST_SHADOW_QUEUE queue = &ctx->ShadowPath.CommandQueue;
    
    while (!queue->ShutdownRequested) {
        // Wait for work with timeout to check shutdown flag
        LARGE_INTEGER timeout;
        timeout.QuadPart = -10000000; // 1 second
        
        NTSTATUS waitStatus = KeWaitForSingleObject(
            &queue->QueueEvent,
            Executive,
            KernelMode,
            FALSE,
            &timeout
        );
        
        if (queue->ShutdownRequested)
            break;
        
        if (waitStatus == STATUS_TIMEOUT)
            continue;
        
        // Process available commands
        KIRQL oldIrql;
        KeAcquireSpinLock(&queue->QueueLock, &oldIrql);
        
        while (queue->Tail != queue->Head) {
            PGHOST_SHADOW_COMMAND cmd = &queue->Commands[queue->Tail];
            queue->Tail = (queue->Tail + 1) % GHOST_SHADOW_QUEUE_DEPTH;
            
            KeReleaseSpinLock(&queue->QueueLock, oldIrql);
            
            // Apply jitter before processing
            GhostCommApplyJitter();
            
            // Process command (dispatch to actual handler)
            // In production: call the real IOCTL handler based on masked function code
            // For now, simulate processing
            
            // Apply mimicry to response if needed
            if (cmd->RequiresResponse && cmd->OutputBuffer) {
                UINT32 outLen = 0;
                GhostCommObfuscatePayload(
                    cmd->OutputBuffer,
                    cmd->OutputLength,
                    cmd->OutputBuffer,
                    &outLen,
                    cmd->MimicryType
                );
            }
            
            // Scrub context after processing
            GhostShadowScrubContext(cmd->CallerContext, NULL, 0);
            ctx->ShadowPath.ScrubOperations++;
            
            KeAcquireSpinLock(&queue->QueueLock, &oldIrql);
        }
        
        KeReleaseSpinLock(&queue->QueueLock, oldIrql);
    }
    
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// Scrub register context and stack to prevent forensic recovery
VOID GhostShadowScrubContext(PVOID contextRecord, PVOID stackBase, UINT32 stackSize) {
    // Scrub GPRs in context record
    if (contextRecord) {
        // CONTEXT structure - zero integer registers
        PUINT64 regs = (PUINT64)contextRecord;
        for (int i = 0; i < GHOST_SHADOW_SCRUB_REGISTERS; i++) {
            // Only scrub volatile registers (RAX, RCX, RDX, R8-R11)
            // Offsets depend on CONTEXT layout - simplified here
            if (i < 16) regs[i] = 0;
        }
    }
    
    // Scrub stack
    if (stackBase && stackSize > 0) {
        UINT32 scrubSize = min(stackSize, GHOST_SHADOW_STACK_SCRUB_BYTES);
        RtlZeroMemory(stackBase, scrubSize);
    }
}

// ============================================================================
// Integration Hooks
// ============================================================================

VOID GhostModeOnVmExit(PVCPU vcpu, UINT32 exitReason, UINT64 cycles) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized || ctx->CurrentState == GHOST_MODE_OFF)
        return;
    
    // Log VM-exit latency for telemetry
    if (cycles > 10000) { // Only log anomalies
        GhostTelemetryLogEvent(
            GHOST_TEL_VM_EXIT_LATENCY,
            GHOST_TEL_PRIO_PERFORMANCE,
            vcpu,
            &cycles,
            sizeof(cycles)
        );
    }
    
    // Check stability thresholds periodically
    static UINT64 checkCounter = 0;
    if ((++checkCounter % 1000) == 0) {
        GhostModeCheckStabilityThresholds();
    }
}

VOID GhostModeOnIoctlDispatch(UINT32 functionCode, PVCPU vcpu) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized)
        return;
    
    // Obfuscate the function code
    UINT32 maskedCode = GhostCommGetMaskedFunctionCode(functionCode);
    
    GhostTelemetryLogEvent(
        GHOST_TEL_IOCTL_DISPATCH,
        GHOST_TEL_PRIO_STATE_CHANGE,
        vcpu,
        &maskedCode,
        sizeof(maskedCode)
    );
}

VOID GhostModeOnMemoryScanDetected(PVCPU vcpu, UINT64 gpa) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized)
        return;
    
    GhostTelemetryLogEvent(
        GHOST_TEL_MEMORY_SCAN_DETECT,
        GHOST_TEL_PRIO_SECURITY_EVENT,
        vcpu,
        &gpa,
        sizeof(gpa)
    );
    
    // Potential trigger for STABILITY mode
    if (ctx->CurrentState == GHOST_MODE_ACTIVE) {
        GhostModeCheckStabilityThresholds();
    }
}

VOID GhostModeOnTimingAnomaly(PVCPU vcpu, UINT64 expectedCycles, UINT64 actualCycles) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized)
        return;
    
    struct {
        UINT64 expected;
        UINT64 actual;
        UINT64 delta;
    } anomaly = {
        .expected = expectedCycles,
        .actual = actualCycles,
        .delta = (actualCycles > expectedCycles) ? (actualCycles - expectedCycles) : (expectedCycles - actualCycles)
    };
    
    GhostTelemetryLogEvent(
        GHOST_TEL_TIMING_ANOMALY,
        GHOST_TEL_PRIO_SECURITY_EVENT,
        vcpu,
        &anomaly,
        sizeof(anomaly)
    );
}

VOID GhostModeOnCriticalFailure(UINT32 failureCode, PVOID context) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!ctx->GlobalInitialized)
        return;
    
    struct {
        UINT32 code;
        UINT64 timestamp;
    } failure = {
        .code = failureCode,
        .timestamp = KeQueryInterruptTimePrecise(NULL)
    };
    
    // Always log critical failures, even in TOTAL_SILENCE
    GhostTelemetryLogEvent(
        GHOST_TEL_CRITICAL_FAILURE,
        GHOST_TEL_PRIO_CRITICAL_FAILURE,
        NULL,
        &failure,
        sizeof(failure)
    );
    
    // Force emergency flush
    GhostTelemetryEmergencyFlush();
}

// ============================================================================
// Diagnostics
// ============================================================================

VOID GhostModeDumpState(PVOID buffer, UINT32 bufferSize, PUINT32 outSize) {
    PGHOST_MODE_STATE_CONTEXT ctx = &g_GhostModeState;
    
    if (!buffer || !outSize || bufferSize < sizeof(GHOST_MODE_STATE_CONTEXT)) {
        *outSize = sizeof(GHOST_MODE_STATE_CONTEXT);
        return;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->GlobalLock, &oldIrql);
    
    RtlCopyMemory(buffer, ctx, sizeof(GHOST_MODE_STATE_CONTEXT));
    *outSize = sizeof(GHOST_MODE_STATE_CONTEXT);
    
    KeReleaseSpinLock(&ctx->GlobalLock, oldIrql);
}

BOOLEAN GhostModeIsTotalSilence(VOID) {
    return g_GhostModeState.CurrentState == GHOST_MODE_TOTAL_SILENCE;
}