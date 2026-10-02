#pragma once

//
// HicMemGuard — Kernel Memory Integrity Protection
// Driver-side memory sanitization and corruption detection
//

#ifndef HIC_MEM_GUARD_H
#define HIC_MEM_GUARD_H

#include <ntddk.h>
#include <wdf.h>

//
// Configuration
//
#define HIC_MEM_GUARD_TAG             'dgMH'  // 'HM Gd' reversed
#define HIC_MEM_CANARY_TAG            'yncH'  // 'Hcny' reversed
#define HIC_MEM_POOL_TAG              'lopH'  // 'Hpol' reversed

#define HIC_CANARY_SIZE               8       // 64-bit canary
#define HIC_CANARY_PATTERN            0xDEADBEEFCAFEBABEULL
#define HIC_REDZONE_SIZE              16      // Redzone before/after allocation
#define HIC_REDZONE_PATTERN           0xFEEDFACEDEADBEEFULL

#define HIC_MAX_POOL_ALLOCATION       (1024 * 1024)  // 1MB max single alloc
#define HIC_POOL_QUOTA_LIMIT          (16 * 1024 * 1024)  // 16MB total quota

//
// Memory Allocation Header (prepended to every allocation)
// Layout: [Header][Redzone][User Data][Redzone][Canary]
//
typedef struct _HIC_MEM_HEADER {
    // Tracking
    LIST_ENTRY          ListEntry;           // Global allocation list
    ULONG_PTR           AllocationId;        // Unique allocation ID
    SIZE_T              RequestedSize;       // Size requested by caller
    SIZE_T              ActualSize;          // Total allocated size (incl. guards)
    PVOID               CallerAddress;       // Return address of allocator
    PVOID               CallerCaller;        // Second frame for debugging

    // Timing
    LARGE_INTEGER       AllocTime;           // Allocation timestamp
    LARGE_INTEGER       FreeTime;            // Free timestamp (0 if active)

    // Integrity
    ULONG64             HeaderCanary;        // Canary at start of header
    ULONG64             TrailerCanary;       // Canary at end of user data
    ULONG               Checksum;            // Header checksum

    // State
    BOOLEAN             IsFreed;             // Double-free detection
    BOOLEAN             IsQuarantined;       // In quarantine after free
    UCHAR               PoolType;            // NonPagedPool, etc.
    UCHAR               Reserved[3];

    // Debug
    CHAR                Tag[4];              // Allocation tag
    ULONG               LineNumber;          // Source line (if available)
    PCHAR               FileName;            // Source file (if available)
} HIC_MEM_HEADER, *PHIC_MEM_HEADER;

C_ASSERT(sizeof(HIC_MEM_HEADER) % 16 == 0);  // Cache-line aligned

//
// Global Memory Tracker
//
typedef struct _HIC_MEM_TRACKER {
    // Synchronization
    KSPIN_LOCK          Lock;                // Protects all fields below
    LIST_ENTRY          AllocationList;      // Active allocations
    LIST_ENTRY          QuarantineList;      // Freed but not returned to pool

    // Statistics
    ULONG64             TotalAllocations;    // Lifetime counter
    ULONG64             TotalFrees;          // Lifetime counter
    SIZE_T              CurrentBytes;        // Currently allocated bytes
    SIZE_T              PeakBytes;           // Peak allocated bytes
    SIZE_T              QuarantineBytes;     // Bytes in quarantine

    // Limits
    SIZE_T              QuotaLimit;          // Max bytes allowed
    ULONG               MaxAllocations;      // Max concurrent allocations

    // Integrity
    ULONG64             GlobalCanary;        // Tracker integrity canary
    ULONG               CorruptionCount;     // Detected corruptions
    ULONG               DoubleFreeCount;     // Detected double-frees
    ULONG               OobAccessCount;      // Detected OOB accesses
    ULONG               QuarantineHits;      // Access to quarantined memory

    // Configuration
    BOOLEAN             EnableRedzones;      // Enable redzone checking
    BOOLEAN             EnableCanaries;      // Enable canary checking
    BOOLEAN             EnableQuarantine;    // Enable quarantine on free
    BOOLEAN             FailOnCorruption;    // Bugcheck on corruption (debug)

    // Callbacks
    PVOID               CorruptionCallback;  // Optional callback on corruption
} HIC_MEM_TRACKER, *PHIC_MEM_TRACKER;

//
// Memory Operation Result Codes
//
typedef enum _HIC_MEM_STATUS {
    HIC_MEM_OK                    = 0x00000000,
    HIC_MEM_ERROR_INVALID_PARAM   = 0xC0010001,
    HIC_MEM_ERROR_INSUFFICIENT    = 0xC0010002,
    HIC_MEM_ERROR_QUOTA_EXCEEDED  = 0xC0010003,
    HIC_MEM_ERROR_CORRUPTION      = 0xC0010004,
    HIC_MEM_ERROR_DOUBLE_FREE     = 0xC0010005,
    HIC_MEM_ERROR_OOB_ACCESS      = 0xC0010006,
    HIC_MEM_ERROR_QUARANTINE_HIT  = 0xC0010007,
    HIC_MEM_ERROR_CANARY_FAILED   = 0xC0010008,
    HIC_MEM_ERROR_REDZONE_FAILED  = 0xC0010009,
    HIC_MEM_ERROR_CHECKSUM_FAILED = 0xC001000A,
    HIC_MEM_ERROR_ALIGNMENT       = 0xC001000B,
    HIC_MEM_ERROR_NOT_TRACKED     = 0xC001000C,
} HIC_MEM_STATUS;

//
// Safe Allocation Functions
//

// Allocate with full protection
_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemAllocate(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T Size,
    _In_ ULONG Tag,
    _Outptr_result_bytebuffer_(Size) PVOID* Buffer
);

// Allocate with explicit caller tracking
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
);

// Free with validation
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemFree(
    _In_ _Post_invalid_ PVOID Buffer
);

// Reallocate with validation
_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
HicMemReallocate(
    _Inout_ PVOID* Buffer,
    _In_ SIZE_T NewSize,
    _In_ ULONG Tag
);

//
// Validation Functions
//

// Validate a single allocation (check canaries, redzones, checksum)
_IRQL_requires_max_(DISPATCH_LEVEL)
HIC_MEM_STATUS
HicMemValidateAllocation(
    _In_ PVOID Buffer,
    _In_ BOOLEAN DeepCheck
);

// Validate all tracked allocations
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemValidateAll(
    _In_ BOOLEAN DeepCheck
);

//
// Quarantine Management
//

// Move freed allocation to quarantine (delayed free)
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemQuarantine(
    _In_ PHIC_MEM_HEADER Header
);

// Process quarantine (actually free old entries)
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemProcessQuarantine(
    _In_ SIZE_T MaxAgeMs
);

//
// Tracker Management
//

// Initialize global tracker
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
HicMemTrackerInitialize(
    _In_ SIZE_T QuotaLimit,
    _In_ ULONG MaxAllocations
);

// Shutdown tracker (frees all, reports leaks)
_IRQL_requires_(PASSIVE_LEVEL)
VOID
HicMemTrackerShutdown(
    _Out_opt_ PULONG64 LeakCount,
    _Out_opt_ PSIZE_T LeakBytes
);

// Get tracker statistics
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
);

//
// Corruption Reporting
//

typedef struct _HIC_CORRUPTION_REPORT {
    ULONG               Type;                // HIC_MEM_STATUS
    PVOID               Address;             // Address of corruption
    SIZE_T              Offset;              // Offset from allocation start
    ULONG64             ExpectedValue;       // Expected canary/pattern
    ULONG64             ActualValue;         // Actual value found
    PVOID               AllocationBase;      // Start of allocation
    SIZE_T              AllocationSize;      // Size of allocation
    LARGE_INTEGER       Timestamp;           // Detection time
    PVOID               CallerAddress;       // Allocator caller
    CHAR                AllocationTag[4];    // Allocation tag
} HIC_CORRUPTION_REPORT, *PHIC_CORRUPTION_REPORT;

// Report corruption (logs, callbacks, optional bugcheck)
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemReportCorruption(
    _In_ const HIC_CORRUPTION_REPORT* Report
);

//
// Stack Canary Support (for critical stack frames)
//

// Push canary onto stack (call at function entry)
#define HIC_STACK_CANARY_PUSH() \
    ULONG64 __hic_stack_canary = HIC_CANARY_PATTERN ^ (ULONG64)_ReturnAddress(); \
    __hic_stack_canary

// Verify canary (call before function exit)
#define HIC_STACK_CANARY_VERIFY(canary) \
    do { \
        ULONG64 __expected = HIC_CANARY_PATTERN ^ (ULONG64)_ReturnAddress(); \
        if ((canary) != __expected) { \
            HicMemReportStackCorruption(__expected, (canary)); \
        } \
    } while (0)

// Report stack canary corruption
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
HicMemReportStackCorruption(
    _In_ ULONG64 Expected,
    _In_ ULONG64 Actual
);

//
// Convenience Macros
//

#define HicMemAlloc(Size, Tag) \
    HicMemAllocateEx(NonPagedPoolNx, Size, Tag, _ReturnAddress(), NULL, __LINE__, __FILE__)

#define HicMemAllocPaged(Size, Tag) \
    HicMemAllocateEx(PagedPool, Size, Tag, _ReturnAddress(), NULL, __LINE__, __FILE__)

#define HicMemFreePtr(Ptr) \
    do { if (Ptr) { HicMemFree(Ptr); (Ptr) = NULL; } } while (0)

//
// Debugging Support
//

#if DBG
#define HIC_MEM_ASSERT(expr) \
    do { if (!(expr)) { DbgBreakPoint(); } } while (0)
#else
#define HIC_MEM_ASSERT(expr)
#endif

#endif // HIC_MEM_GUARD_H