#include "hic_mem_guard.h"

//
// Global tracker instance
//
static HIC_MEM_TRACKER g_MemTracker = { 0 };
static BOOLEAN g_TrackerInitialized = FALSE;
static ULONG64 g_AllocationCounter = 0;

//
// Internal helper functions
//

// Compute simple checksum of header (excluding checksum field itself)
static ULONG
HicMemComputeChecksum(
    _In_ PHIC_MEM_HEADER Header
) {
    ULONG checksum = 0;
    PUCHAR bytes = (PUCHAR)Header;
    SIZE_T size = sizeof(HIC_MEM_HEADER) - sizeof(ULONG);  // Exclude checksum field

    for (SIZE_T i = 0; i < size; ++i) {
        checksum = (checksum << 5) | (checksum >> 27);  // Rotate left 5
        checksum += bytes[i];
    }
    return checksum;
}

// Verify header checksum
static BOOLEAN
HicMemVerifyChecksum(
    _In_ PHIC_MEM_HEADER Header
) {
    ULONG saved = Header->Checksum;
    Header->Checksum = 0;
    ULONG computed = HicMemComputeChecksum(Header);
    Header->Checksum = saved;
    return computed == saved;
}

// Update header checksum
static VOID
HicMemUpdateChecksum(
    _In_ PHIC_MEM_HEADER Header
) {
    Header->Checksum = 0;
    Header->Checksum = HicMemComputeChecksum(Header);
}

// Get allocation base from user pointer
static PHIC_MEM_HEADER
HicMemGetHeader(
    _In_ PVOID UserBuffer
) {
    return (PHIC_MEM_HEADER)((PUCHAR)UserBuffer - sizeof(HIC_MEM_HEADER) - HIC_REDZONE_SIZE);
}

// Get user buffer from header
static PVOID
HicMemGetUserBuffer(
    _In_ PHIC_MEM_HEADER Header
) {
    return (PUCHAR)Header + sizeof(HIC_MEM_HEADER) + HIC_REDZONE_SIZE;
}

// Get trailer canary address
static PULONG64
HicMemGetTrailerCanary(
    _In_ PHIC_MEM_HEADER Header
) {
    return (PULONG64)((PUCHAR)HicMemGetUserBuffer(Header) + Header->RequestedSize);
}

// Get redzone pointers
static PULONG64
HicMemGetRedzoneBefore(
    _In_ PHIC_MEM_HEADER Header
) {
    return (PULONG64)((PUCHAR)Header + sizeof(HIC_MEM_HEADER));
}

static PULONG64
HicMemGetRedzoneAfter(
    _In_ PHIC_MEM_HEADER Header
) {
    return (PULONG64)((PUCHAR)HicMemGetUserBuffer(Header) + Header->RequestedSize + HIC_REDZONE_SIZE);
}

// Fill redzones with pattern
static VOID
HicMemFillRedzones(
    _In_ PHIC_MEM_HEADER Header
) {
    PULONG64 before = HicMemGetRedzoneBefore(Header);
    PULONG64 after = HicMemGetRedzoneAfter(Header);

    *before = HIC_REDZONE_PATTERN;
    *after = HIC_REDZONE_PATTERN;
}

// Verify redzones
static BOOLEAN
HicMemVerifyRedzones(
    _In_ PHIC_MEM_HEADER Header
) {
    PULONG64 before = HicMemGetRedzoneBefore(Header);
    PULONG64 after = HicMemGetRedzoneAfter(Header);

    return (*before == HIC_REDZONE_PATTERN) && (*after == HIC_REDZONE_PATTERN);
}

// Initialize canaries
static VOID
HicMemInitCanaries(
    _In_ PHIC_MEM_HEADER Header
) {
    Header->HeaderCanary = HIC_CANARY_PATTERN ^ (ULONG64)Header;
    *HicMemGetTrailerCanary(Header) = HIC_CANARY_PATTERN ^ (ULONG64)HicMemGetUserBuffer(Header);
}

// Verify canaries
static BOOLEAN
HicMemVerifyCanaries(
    _In_ PHIC_MEM_HEADER Header
) {
    ULONG64 expectedHeader = HIC_CANARY_PATTERN ^ (ULONG64)Header;
    ULONG64 expectedTrailer = HIC_CANARY_PATTERN ^ (ULONG64)HicMemGetUserBuffer(Header);

    return (Header->HeaderCanary == expectedHeader) &&
           (*HicMemGetTrailerCanary(Header) == expectedTrailer);
}

// Report corruption with full context
static VOID
HicMemReportCorruptionInternal(
    _In_ HIC_MEM_STATUS Type,
    _In_ PHIC_MEM_HEADER Header,
    _In_ SIZE_T Offset,
    _In_ ULONG64 Expected,
    _In_ ULONG64 Actual
) {
    HIC_CORRUPTION_REPORT report = { 0 };
    report.Type = Type;
    report.Address = (PUCHAR)Header + sizeof(HIC_MEM_HEADER) + HIC_REDZONE_SIZE + Offset;
    report.Offset = Offset;
    report.ExpectedValue = Expected;
    report.ActualValue = Actual;
    report.AllocationBase = HicMemGetUserBuffer(Header);
    report.AllocationSize = Header->RequestedSize;
    KeQuerySystemTime(&report.Timestamp);
    report.CallerAddress = Header->CallerAddress;
    RtlCopyMemory(report.AllocationTag, Header->Tag, 4);

    HicMemReportCorruption(&report);

    // Update stats
    InterlockedIncrement(&g_MemTracker.CorruptionCount);

    if (Type == HIC_MEM_ERROR_DOUBLE_FREE) {
        InterlockedIncrement(&g_MemTracker.DoubleFreeCount);
    } else if (Type == HIC_MEM_ERROR_OOB_ACCESS) {
        InterlockedIncrement(&g_MemTracker.OobAccessCount);
    } else if (Type == HIC_MEM_ERROR_CANARY_FAILED) {
        InterlockedIncrement(&g_MemTracker.CorruptionCount);
    }
}

//
// Public API Implementation
//

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
HicMemTrackerInitialize(
    _In_ SIZE_T QuotaLimit,
    _In_ ULONG MaxAllocations
) {
    if (g_TrackerInitialized) {
        return STATUS_ALREADY_INITIALIZED;
    }

    RtlZeroMemory(&g_MemTracker, sizeof(g_MemTracker));

    KeInitializeSpinLock(&g_MemTracker.Lock);
    InitializeListHead(&g_MemTracker.AllocationList);
    InitializeListHead(&g_MemTracker.QuarantineList);

    g_MemTracker.QuotaLimit = (QuotaLimit > 0) ? QuotaLimit : HIC_POOL_QUOTA_LIMIT;
    g_MemTracker.MaxAllocations = (MaxAllocations > 0) ? MaxAllocations : 10000;
    g_MemTracker.GlobalCanary = HIC_CANARY_PATTERN ^ (ULONG64)&g_MemTracker;

    g_MemTracker.EnableRedzones = TRUE;
    g_MemTracker.EnableCanaries = TRUE;
    g_MemTracker.EnableQuarantine = TRUE;
    g_MemTracker.FailOnCorruption = FALSE;  // Set TRUE in debug builds if desired

    g_TrackerInitialized = TRUE;

    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
               "[HicMemGuard] Tracker initialized: Quota=%zu, MaxAllocs=%u\n",
               g_MemTracker.QuotaLimit, g_MemTracker.MaxAllocations);

    return STATUS_SUCCESS;
}

_IRQL_requires_(PASSIVE_LEVEL)
VOID
HicMemTrackerShutdown(
    _Out_opt_ PULONG64 LeakCount,
    _Out_opt_ PSIZE_T LeakBytes
) {
    if (!g_TrackerInitialized) return;

    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    ULONG64 leaks = 0;
    SIZE_T leakBytes = 0;

    // Check active allocations (leaks)
    PLIST_ENTRY entry = g_MemTracker.AllocationList.Flink;
    while (entry != &g_MemTracker.AllocationList) {
        PHIC_MEM_HEADER header = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
        entry = entry->Flink;

        leaks++;
        leakBytes += header->RequestedSize;

        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "[HicMemGuard] LEAK DETECTED: Addr=%p, Size=%zu, Tag=%.4s, AllocId=%llu\n",
                   HicMemGetUserBuffer(header), header->RequestedSize,
                   header->Tag, header->AllocationId);

        // Free the leaked allocation
        RemoveEntryList(&header->ListEntry);
        ExFreePoolWithTag(header, HIC_MEM_POOL_TAG);
    }

    // Process quarantine
    entry = g_MemTracker.QuarantineList.Flink;
    while (entry != &g_MemTracker.QuarantineList) {
        PHIC_MEM_HEADER header = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
        entry = entry->Flink;

        RemoveEntryList(&header->ListEntry);
        g_MemTracker.QuarantineBytes -= header->ActualSize;
        ExFreePoolWithTag(header, HIC_MEM_POOL_TAG);
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);

    if (LeakCount) *LeakCount = leaks;
    if (LeakBytes) *LeakBytes = leakBytes;

    g_TrackerInitialized = FALSE;

    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
               "[HicMemGuard] Tracker shutdown: Leaks=%llu, LeakBytes=%zu\n",
               leaks, leakBytes);
}

_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemAllocate(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T Size,
    _In_ ULONG Tag,
    _Outptr_result_bytebuffer_(Size) PVOID* Buffer
) {
    return HicMemAllocateEx(PoolType, Size, Tag, _ReturnAddress(), NULL, 0, NULL, Buffer);
}

_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemAllocateEx(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T Size,
    _In_ ULONG Tag,
    _In_opt_ PVOID CallerAddress,
    _In_opt_ PVOID CallerCaller,
    _In_ ULONG LineNumber,
    _In_opt_ PCHAR FileName,
    _Outptr_result_bytebuffer_(Size) PVOID* Buffer
) {
    if (!Buffer) return STATUS_INVALID_PARAMETER;
    *Buffer = NULL;

    if (Size == 0 || Size > HIC_MAX_POOL_ALLOCATION) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (!g_TrackerInitialized) {
        // Fallback to standard allocation if tracker not initialized
        *Buffer = ExAllocatePoolWithTag(PoolType, Size, Tag);
        return *Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }

    // Calculate total size: Header + RedzoneBefore + UserData + RedzoneAfter + TrailerCanary
    SIZE_T totalSize = sizeof(HIC_MEM_HEADER) +
                       HIC_REDZONE_SIZE +
                       Size +
                       HIC_REDZONE_SIZE +
                       HIC_CANARY_SIZE;

    // Align to 16 bytes for cache efficiency
    totalSize = (totalSize + 15) & ~15ULL;

    // Check quota
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    if (g_MemTracker.CurrentBytes + totalSize > g_MemTracker.QuotaLimit ||
        g_MemTracker.TotalAllocations >= g_MemTracker.MaxAllocations) {
        KeReleaseInStackQueuedSpinLock(&lockHandle);
        return STATUS_QUOTA_EXCEEDED;
    }

    // Allocate raw memory
    PHIC_MEM_HEADER header = (PHIC_MEM_HEADER)ExAllocatePoolWithTag(PoolType, totalSize, HIC_MEM_POOL_TAG);
    if (!header) {
        KeReleaseInStackQueuedSpinLock(&lockHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Initialize header
    RtlZeroMemory(header, sizeof(HIC_MEM_HEADER));
    header->AllocationId = InterlockedIncrement64(&g_AllocationCounter);
    header->RequestedSize = Size;
    header->ActualSize = totalSize;
    header->CallerAddress = CallerAddress;
    header->CallerCaller = CallerCaller;
    header->LineNumber = LineNumber;
    header->FileName = FileName;
    KeQuerySystemTime(&header->AllocTime);
    header->PoolType = (UCHAR)PoolType;
    header->IsFreed = FALSE;
    header->IsQuarantined = FALSE;
    *(PULONG)header->Tag = Tag;

    // Initialize protection structures
    HicMemInitCanaries(header);
    HicMemFillRedzones(header);
    HicMemUpdateChecksum(header);

    // Add to tracking list
    InsertTailList(&g_MemTracker.AllocationList, &header->ListEntry);
    g_MemTracker.TotalAllocations++;
    g_MemTracker.CurrentBytes += totalSize;
    if (g_MemTracker.CurrentBytes > g_MemTracker.PeakBytes) {
        g_MemTracker.PeakBytes = g_MemTracker.CurrentBytes;
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);

    // Return user buffer pointer
    *Buffer = HicMemGetUserBuffer(header);

    // Sanitize user buffer (zero it)
    RtlZeroMemory(*Buffer, Size);

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemFree(
    _In_ _Post_invalid_ PVOID Buffer
) {
    if (!Buffer) return STATUS_INVALID_PARAMETER;

    if (!g_TrackerInitialized) {
        ExFreePoolWithTag(Buffer, HIC_MEM_POOL_TAG);  // Best effort
        return STATUS_SUCCESS;
    }

    PHIC_MEM_HEADER header = HicMemGetHeader(Buffer);

    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    // Verify this is a tracked allocation
    BOOLEAN found = FALSE;
    PLIST_ENTRY entry = g_MemTracker.AllocationList.Flink;
    while (entry != &g_MemTracker.AllocationList) {
        PHIC_MEM_HEADER h = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
        if (h == header) {
            found = TRUE;
            break;
        }
        entry = entry->Flink;
    }

    if (!found) {
        // Check quarantine
        entry = g_MemTracker.QuarantineList.Flink;
        while (entry != &g_MemTracker.QuarantineList) {
            PHIC_MEM_HEADER h = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
            if (h == header) {
                InterlockedIncrement(&g_MemTracker.QuarantineHits);
                HicMemReportCorruptionInternal(HIC_MEM_ERROR_QUARANTINE_HIT, header, 0, 0, 0);
                KeReleaseInStackQueuedSpinLock(&lockHandle);
                return HIC_MEM_ERROR_QUARANTINE_HIT;
            }
            entry = entry->Flink;
        }

        KeReleaseInStackQueuedSpinLock(&lockHandle);
        HicMemReportCorruptionInternal(HIC_MEM_ERROR_NOT_TRACKED, header, 0, 0, 0);
        return HIC_MEM_ERROR_NOT_TRACKED;
    }

    // Validate before free
    if (g_MemTracker.EnableCanaries) {
        if (!HicMemVerifyCanaries(header)) {
            HicMemReportCorruptionInternal(HIC_MEM_ERROR_CANARY_FAILED, header, 0,
                                           HIC_CANARY_PATTERN ^ (ULONG64)header,
                                           header->HeaderCanary);
        }
    }

    if (g_MemTracker.EnableRedzones) {
        if (!HicMemVerifyRedzones(header)) {
            ULONG64 before = *HicMemGetRedzoneBefore(header);
            ULONG64 after = *HicMemGetRedzoneAfter(header);
            HicMemReportCorruptionInternal(HIC_MEM_ERROR_REDZONE_FAILED, header, 0,
                                           HIC_REDZONE_PATTERN,
                                           (before != HIC_REDZONE_PATTERN) ? before : after);
        }
    }

    if (!HicMemVerifyChecksum(header)) {
        HicMemReportCorruptionInternal(HIC_MEM_ERROR_CHECKSUM_FAILED, header, 0, 0, 0);
    }

    // Check for double free
    if (header->IsFreed) {
        HicMemReportCorruptionInternal(HIC_MEM_ERROR_DOUBLE_FREE, header, 0, 0, 0);
        KeReleaseInStackQueuedSpinLock(&lockHandle);
        return HIC_MEM_ERROR_DOUBLE_FREE;
    }

    // Mark as freed
    header->IsFreed = TRUE;
    KeQuerySystemTime(&header->FreeTime);

    // Remove from active list
    RemoveEntryList(&header->ListEntry);
    g_MemTracker.CurrentBytes -= header->ActualSize;
    g_MemTracker.TotalFrees++;

    if (g_MemTracker.EnableQuarantine) {
        // Move to quarantine
        header->IsQuarantined = TRUE;
        InsertTailList(&g_MemTracker.QuarantineList, &header->ListEntry);
        g_MemTracker.QuarantineBytes += header->ActualSize;
    } else {
        // Free immediately
        ExFreePoolWithTag(header, HIC_MEM_POOL_TAG);
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);

    return STATUS_SUCCESS;
}

_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemReallocate(
    _Inout_ PVOID* Buffer,
    _In_ SIZE_T NewSize,
    _In_ ULONG Tag
) {
    if (!Buffer || !*Buffer) return STATUS_INVALID_PARAMETER;

    PVOID oldBuffer = *Buffer;
    PHIC_MEM_HEADER oldHeader = HicMemGetHeader(oldBuffer);

    if (NewSize == oldHeader->RequestedSize) {
        return STATUS_SUCCESS;
    }

    // Allocate new
    PVOID newBuffer = NULL;
    NTSTATUS status = HicMemAllocateEx(NonPagedPoolNx, NewSize, Tag,
                                        _ReturnAddress(), NULL, 0, NULL, &newBuffer);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Copy data (up to min of old/new size)
    SIZE_T copySize = min(oldHeader->RequestedSize, NewSize);
    RtlCopyMemory(newBuffer, oldBuffer, copySize);

    // Free old
    HicMemFree(oldBuffer);

    *Buffer = newBuffer;
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
HIC_MEM_STATUS
HicMemValidateAllocation(
    _In_ PVOID Buffer,
    _In_ BOOLEAN DeepCheck
) {
    if (!Buffer) return HIC_MEM_ERROR_INVALID_PARAM;

    if (!g_TrackerInitialized) return HIC_MEM_OK;

    PHIC_MEM_HEADER header = HicMemGetHeader(Buffer);

    // Quick canary check
    if (g_MemTracker.EnableCanaries) {
        if (!HicMemVerifyCanaries(header)) {
            return HIC_MEM_ERROR_CANARY_FAILED;
        }
    }

    // Quick redzone check
    if (g_MemTracker.EnableRedzones) {
        if (!HicMemVerifyRedzones(header)) {
            return HIC_MEM_ERROR_REDZONE_FAILED;
        }
    }

    // Checksum
    if (!HicMemVerifyChecksum(header)) {
        return HIC_MEM_ERROR_CHECKSUM_FAILED;
    }

    // Double-free check
    if (header->IsFreed) {
        return HIC_MEM_ERROR_DOUBLE_FREE;
    }

    if (DeepCheck) {
        // Verify allocation is in our tracking list
        KLOCK_QUEUE_HANDLE lockHandle;
        KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

        BOOLEAN found = FALSE;
        PLIST_ENTRY entry = g_MemTracker.AllocationList.Flink;
        while (entry != &g_MemTracker.AllocationList) {
            PHIC_MEM_HEADER h = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
            if (h == header) {
                found = TRUE;
                break;
            }
            entry = entry->Flink;
        }

        KeReleaseInStackQueuedSpinLock(&lockHandle);

        if (!found) {
            return HIC_MEM_ERROR_NOT_TRACKED;
        }
    }

    return HIC_MEM_OK;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemValidateAll(
    _In_ BOOLEAN DeepCheck
) {
    if (!g_TrackerInitialized) return;

    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    PLIST_ENTRY entry = g_MemTracker.AllocationList.Flink;
    while (entry != &g_MemTracker.AllocationList) {
        PHIC_MEM_HEADER header = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
        entry = entry->Flink;  // Advance before potential corruption report

        if (g_MemTracker.EnableCanaries) {
            if (!HicMemVerifyCanaries(header)) {
                HicMemReportCorruptionInternal(HIC_MEM_ERROR_CANARY_FAILED, header, 0,
                                               HIC_CANARY_PATTERN ^ (ULONG64)header,
                                               header->HeaderCanary);
            }
        }

        if (g_MemTracker.EnableRedzones) {
            if (!HicMemVerifyRedzones(header)) {
                ULONG64 before = *HicMemGetRedzoneBefore(header);
                ULONG64 after = *HicMemGetRedzoneAfter(header);
                HicMemReportCorruptionInternal(HIC_MEM_ERROR_REDZONE_FAILED, header, 0,
                                               HIC_REDZONE_PATTERN,
                                               (before != HIC_REDZONE_PATTERN) ? before : after);
            }
        }

        if (!HicMemVerifyChecksum(header)) {
            HicMemReportCorruptionInternal(HIC_MEM_ERROR_CHECKSUM_FAILED, header, 0, 0, 0);
        }
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemQuarantine(
    _In_ PHIC_MEM_HEADER Header
) {
    if (!Header || Header->IsQuarantined) return;

    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    if (!Header->IsQuarantined) {
        RemoveEntryList(&Header->ListEntry);
        Header->IsQuarantined = TRUE;
        InsertTailList(&g_MemTracker.QuarantineList, &Header->ListEntry);
        g_MemTracker.QuarantineBytes += Header->ActualSize;
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemProcessQuarantine(
    _In_ SIZE_T MaxAgeMs
) {
    if (!g_TrackerInitialized) return;

    LARGE_INTEGER now;
    KeQuerySystemTime(&now);

    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_MemTracker.Lock, &lockHandle);

    PLIST_ENTRY entry = g_MemTracker.QuarantineList.Flink;
    while (entry != &g_MemTracker.QuarantineList) {
        PHIC_MEM_HEADER header = CONTAINING_RECORD(entry, HIC_MEM_HEADER, ListEntry);
        entry = entry->Flink;

        // Check age
        LONGLONG ageMs = (now.QuadPart - header->FreeTime.QuadPart) / 10000;  // 100ns to ms
        if (ageMs >= (LONGLONG)MaxAgeMs) {
            RemoveEntryList(&header->ListEntry);
            g_MemTracker.QuarantineBytes -= header->ActualSize;
            ExFreePoolWithTag(header, HIC_MEM_POOL_TAG);
        }
    }

    KeReleaseInStackQueuedSpinLock(&lockHandle);
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemTrackerGetStats(
    _Out_ PULONG64 TotalAllocs,
    _Out_ PULONG64 TotalFrees,
    _Out_ PSIZE_T CurrentBytes,
    _Out_ PSIZE_T PeakBytes,
    _Out_ PULONG CorruptionCount,
    _Out_ PULONG DoubleFreeCount,
    _Out_ PULONG OobAccessCount
) {
    if (TotalAllocs) *TotalAllocs = g_MemTracker.TotalAllocations;
    if (TotalFrees) *TotalFrees = g_MemTracker.TotalFrees;
    if (CurrentBytes) *CurrentBytes = g_MemTracker.CurrentBytes;
    if (PeakBytes) *PeakBytes = g_MemTracker.PeakBytes;
    if (CorruptionCount) *CorruptionCount = g_MemTracker.CorruptionCount;
    if (DoubleFreeCount) *DoubleFreeCount = g_MemTracker.DoubleFreeCount;
    if (OobAccessCount) *OobAccessCount = g_MemTracker.OobAccessCount;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemReportCorruption(
    _In_ const HIC_CORRUPTION_REPORT* Report
) {
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
               "[HicMemGuard] CORRUPTION DETECTED!\n"
               "  Type: 0x%08X\n"
               "  Address: %p\n"
               "  Offset: %zu\n"
               "  Expected: 0x%016llX\n"
               "  Actual: 0x%016llX\n"
               "  AllocBase: %p\n"
               "  AllocSize: %zu\n"
               "  Tag: %.4s\n"
               "  Caller: %p\n",
               Report->Type,
               Report->Address,
               Report->Offset,
               Report->ExpectedValue,
               Report->ActualValue,
               Report->AllocationBase,
               Report->AllocationSize,
               Report->AllocationTag,
               Report->CallerAddress);

    // Invoke callback if registered
    if (g_MemTracker.CorruptionCallback) {
        typedef VOID(*CorruptionCallback_t)(const HIC_CORRUPTION_REPORT*);
        ((CorruptionCallback_t)g_MemTracker.CorruptionCallback)(Report);
    }

    // Optional bugcheck in debug
    if (g_MemTracker.FailOnCorruption) {
        KeBugCheckEx(0xDEADBEEF, Report->Type, (ULONG_PTR)Report->Address,
                     Report->Offset, (ULONG_PTR)Report->AllocationBase);
    }
}

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemReportStackCorruption(
    _In_ ULONG64 Expected,
    _In_ ULONG64 Actual
) {
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
               "[HicMemGuard] STACK CANARY CORRUPTION!\n"
               "  Expected: 0x%016llX\n"
               "  Actual: 0x%016llX\n",
               Expected, Actual);

    HIC_CORRUPTION_REPORT report = { 0 };
    report.Type = HIC_MEM_ERROR_CANARY_FAILED;
    report.Address = _ReturnAddress();
    report.ExpectedValue = Expected;
    report.ActualValue = Actual;
    KeQuerySystemTime(&report.Timestamp);

    HicMemReportCorruption(&report);
}

//
// Integration with existing driver components
//

// Wrapper for session context allocation
_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicAllocateSessionContext(
    _In_ SIZE_T Size,
    _Outptr_ PVOID* Context
) {
    return HicMemAllocateEx(NonPagedPoolNx, Size, HIC_MEM_GUARD_TAG,
                             _ReturnAddress(), NULL, 0, NULL, Context);
}

// Wrapper for session context free
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicFreeSessionContext(
    _In_ _Post_invalid_ PVOID Context
) {
    return HicMemFree(Context);
}

// Wrapper for command buffer allocation
_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicAllocateCommandBuffer(
    _In_ SIZE_T Size,
    _Outptr_ PVOID* Buffer
) {
    return HicMemAllocateEx(NonPagedPoolNx, Size, 'dmcH',  // 'Hcmd'
                             _ReturnAddress(), NULL, 0, NULL, Buffer);
}

// Wrapper for command buffer free
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicFreeCommandBuffer(
    _In_ _Post_invalid_ PVOID Buffer
) {
    return HicMemFree(Buffer);
}