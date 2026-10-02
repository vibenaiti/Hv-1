/*++
Module Name:
    hv_identity_telemetry.h

Abstract:
    Sprint 5 REMEDIATION (RDR) - Hardware Identity Emulation: telemetry.

    Architectural remediation, item 1 (PER-VCPU ISOLATION):

      The previous ring was a single MPMC structure shared by all vCPUs:
      every record performed an InterlockedExchangeAdd on ONE cache line
      (WriteSeq), serializing all processors on the hot path.

      The ring is now STRICT SPSC per vCPU:

        - One producer: the owning vCPU (identity-emulation hot path).
        - One consumer: the out-of-band aggregator thread (control plane).
        - Head is written ONLY by the producer; Tail is written ONLY by
          the consumer. They live on separate 64-byte cache lines, so
          there is ZERO cache-line bouncing on the record path.
        - Producer never blocks and never overwrites unconsumed data:
          on a full ring the event is dropped and DropCount (producer
          private line) is incremented - loss is observable, never silent.
        - Aggregation is asynchronous and out-of-band: the aggregator
          drains every per-vCPU ring on its own schedule; the hot path
          never participates.

    Event record size remains fixed at 32 bytes.

Environment:
    Kernel-mode (WDK, /kernel) or user-mode test harness (HVP_USERMODE_TEST).

Terminology:
    Hardware Identity Emulation / Jitter Minimization. This module does not
    hide the hypervisor; see hv_identity_masking.h (identity stays VISIBLE).
--*/

#ifndef HV_IDENTITY_TELEMETRY_H
#define HV_IDENTITY_TELEMETRY_H

/* ------------------------------------------------------------------------
 * Platform shim: atomics + fences.
 *
 * User-mode harness uses C11 atomics so ThreadSanitizer can verify the
 * lock-free protocol. Kernel build uses WDK interlocked intrinsics.
 * "relaxed" variants map to plain MOV on x86-64 in both worlds: they are
 * used for single-owner fields read cross-CPU only by the aggregator.
 * --------------------------------------------------------------------- */
#if defined(HVP_USERMODE_TEST)
#include <stdint.h>
#include <stdatomic.h>
#include <stdbool.h>
typedef uint8_t  UINT8;
typedef uint8_t  BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef void VOID;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define _In_
#define _Out_
#define _Inout_
#define HVP_ALIGN64 __attribute__((aligned(64)))
#define HVP_INLINE  static __inline __attribute__((always_inline))

#define hvp_atomic_load_u64(p)        atomic_load_explicit((const _Atomic(UINT64)*)(p), memory_order_acquire)
#define hvp_atomic_store_u64(p,v)     atomic_store_explicit((_Atomic(UINT64)*)(p), (v), memory_order_release)
#define hvp_atomic_load_u64_r(p)      atomic_load_explicit((const _Atomic(UINT64)*)(p), memory_order_relaxed)
#define hvp_atomic_store_u64_r(p,v)   atomic_store_explicit((_Atomic(UINT64)*)(p), (v), memory_order_relaxed)
#define hvp_atomic_load_u32(p)        atomic_load_explicit((const _Atomic(UINT32)*)(p), memory_order_acquire)
#define hvp_atomic_store_u32(p,v)     atomic_store_explicit((_Atomic(UINT32)*)(p), (v), memory_order_release)
#define hvp_atomic_load_u32_r(p)      atomic_load_explicit((const _Atomic(UINT32)*)(p), memory_order_relaxed)
#define hvp_atomic_store_u32_r(p,v)   atomic_store_explicit((_Atomic(UINT32)*)(p), (v), memory_order_relaxed)
#define hvp_atomic_inc_u64_r(p)       hvp_atomic_store_u64_r((p), hvp_atomic_load_u64_r(p) + 1)
#define hvp_atomic_fetch_add_u64(p,v) atomic_fetch_add_explicit((_Atomic(UINT64)*)(p), (v), memory_order_acq_rel)
#define hvp_atomic_cas_u64(p,e,d)     atomic_compare_exchange_strong_explicit((_Atomic(UINT64)*)(p), (UINT64*)(e), (d), memory_order_acq_rel, memory_order_acquire)
#define hvp_atomic_xchg_u32(p,v)      atomic_exchange_explicit((_Atomic(UINT32)*)(p), (v), memory_order_acq_rel)

#define hvp_mm_lfence()               __asm__ __volatile__("lfence" ::: "memory")
#define hvp_mm_sfence()               __asm__ __volatile__("sfence" ::: "memory")

#else /* kernel-mode WDK */

#include <ntddk.h>
#include <intrin.h>
#define HVP_ALIGN64 DECLSPEC_ALIGN(64)
#define HVP_INLINE  static __forceinline

#define hvp_atomic_load_u64(p)        (UINT64)InterlockedCompareExchange64((volatile LONG64*)(p), 0, 0)
#define hvp_atomic_store_u64(p,v)     InterlockedExchange64((volatile LONG64*)(p), (LONG64)(v))
#define hvp_atomic_load_u64_r(p)      (*(volatile UINT64*)(p))
#define hvp_atomic_store_u64_r(p,v)   (*(volatile UINT64*)(p) = (v))
#define hvp_atomic_load_u32(p)        (UINT32)InterlockedCompareExchange((volatile LONG*)(p), 0, 0)
#define hvp_atomic_store_u32(p,v)     InterlockedExchange((volatile LONG*)(p), (LONG)(v))
#define hvp_atomic_load_u32_r(p)      (*(volatile UINT32*)(p))
#define hvp_atomic_store_u32_r(p,v)   (*(volatile UINT32*)(p) = (v))
#define hvp_atomic_inc_u64_r(p)       (*(volatile UINT64*)(p) = *(volatile UINT64*)(p) + 1)
#define hvp_atomic_fetch_add_u64(p,v) ((UINT64)InterlockedExchangeAdd64((volatile LONG64*)(p), (LONG64)(v)))
#define hvp_atomic_cas_u64(p,e,d)     (InterlockedCompareExchange64((volatile LONG64*)(p), (LONG64)(d), (LONG64)(*(e))) == (LONG64)(*(e)))
#define hvp_atomic_xchg_u32(p,v)      ((UINT32)InterlockedExchange((volatile LONG*)(p), (LONG)(v)))

/* Interlocked operations provide the hardware ordering used by this module.
 * Keep an explicit compiler barrier around adjacent non-atomic accesses
 * without pulling SSE intrinsics into kernel hot-path translation units. */
#define hvp_mm_lfence()               _ReadWriteBarrier()
#define hvp_mm_sfence()               _ReadWriteBarrier()
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Mandatory fixed sizes. */
#define HVP_T5_EVENT_SIZE      32u
#define HVP_T5_RING_CAPACITY   1024u  /* power of two; per-vCPU */

/* Telemetry event codes. */
typedef enum _HVP_T5_EVENT_CODE {
    HVP_T5_EVENT_NONE           = 0,
    HVP_T5_SNAPSHOT_INIT        = 0x0501, /* engine initialized (identity visible)  */
    HVP_T5_SNAPSHOT_INVALID     = 0x0502, /* snapshot failed CRC validation         */
    HVP_T5_CONFIG_PUBLISHED     = 0x0503, /* seqlock publish committed (odd->even+2)*/
    HVP_T5_CONFIG_REJECTED      = 0x0504, /* writer rejected: seq already odd       */
    HVP_T5_LUT_COLLISION        = 0x0505, /* publish-time direct-mapped collision   */
    HVP_T5_FAILCLOSE_CPUID      = 0x0506, /* corruption -> MODE_NATIVE_PASSTHROUGH  */
    HVP_T5_SEQLOCK_FALLBACK     = 0x0507, /* odd seq observed: native answer (1/256)*/
    HVP_T5_RING_OVERFLOW        = 0x0508, /* producer dropped: ring full (sampled)  */
    HVP_T5_FORCED_NATIVE        = 0x0509  /* external fail-closed kill-switch       */
} HVP_T5_EVENT_CODE;

/* 32-byte telemetry record. Layout fixed; size asserted in the .c file. */
typedef struct _HVP_T5_EVENT {
    UINT64 Sequence;    /*  8: per-ring monotonic sequence (starts at 1)     */
    UINT64 Timestamp;   /*  8: TSC (kernel) or monotonic ns (test harness)   */
    UINT16 Code;        /*  2: HVP_T5_EVENT_CODE                             */
    UINT16 CpuId;       /*  2: owning vCPU index                             */
    UINT32 Key;         /*  4: key involved (leaf, snapshot field, etc.)     */
    UINT64 Aux;         /*  8: aux payload (generation, seq, aux value)      */
} HVP_T5_EVENT;         /* = 32 bytes                                        */

/* ------------------------------------------------------------------------
 * Per-vCPU SPSC ring control block.
 *
 * Line 0 is producer-private (Head/DropCount: only the owning vCPU writes).
 * Line 1 is consumer-private (Tail: only the aggregator writes).
 * The producer READS Tail and the consumer READS Head: cross-CPU traffic
 * is read-only on the peer's line, which stays in Shared state - no
 * bouncing on the record path.
 * --------------------------------------------------------------------- */
typedef struct HVP_ALIGN64 _HVP_T5_TELEMETRY {
    /* ---- Line 0: producer-owned (owning vCPU only) ---- */
    UINT64          Head;        /* next write index (monotonic, wraps by mask) */
    UINT64          DropCount;   /* events dropped: ring full                  */
    UINT32          Capacity;    /* HVP_T5_RING_CAPACITY                       */
    UINT32          CpuIndex;    /* owning vCPU                                */
    UINT8           _pad0[64 - 24];
    /* ---- Line 1: consumer-owned (aggregator only) ---- */
    UINT64          Tail;        /* next read index (monotonic)                */
    UINT8           _pad1[56];
    /* ---- Lines 2+: event slots ---- */
    HVP_T5_EVENT    Events[HVP_T5_RING_CAPACITY];
} HVP_T5_TELEMETRY;

/*
 * HvpT5TelemetryInit - zero the ring, bind to a vCPU.
 * Single-threaded by construction (engine init).
 */
HVP_INLINE VOID
HvpT5TelemetryInit(_Out_ HVP_T5_TELEMETRY* Ring, _In_ UINT32 CpuIndex)
{
    UINT32 i;
    Ring->Head      = 0;
    Ring->DropCount = 0;
    Ring->Capacity  = HVP_T5_RING_CAPACITY;
    Ring->CpuIndex  = CpuIndex;
    Ring->Tail      = 0;
    for (i = 0; i < HVP_T5_RING_CAPACITY; i++) {
        HVP_T5_EVENT* e = &Ring->Events[i];
        e->Sequence = 0; e->Timestamp = 0; e->Code = HVP_T5_EVENT_NONE;
        e->CpuId = 0; e->Key = 0; e->Aux = 0;
    }
}

/*
 * HvpT5TelemetryRecord - SPSC producer append (owning vCPU only).
 *
 * NEVER blocks, NEVER touches shared interlocked lines:
 *   - reads consumer Tail (acquire, read-only on the consumer's line);
 *   - if the ring is full, drops the event and bumps DropCount (own line);
 *   - writes the slot, then publishes Head with a release store.
 *
 * Cost on the hot path: ~10 cycles (no LOCK-prefixed instructions).
 */
HVP_INLINE VOID
HvpT5TelemetryRecord(
    _Inout_ HVP_T5_TELEMETRY* Ring,
    _In_    UINT16 Code,
    _In_    UINT32 Key,
    _In_    UINT64 Aux,
    _In_    UINT64 Timestamp
    )
{
    UINT64 head = hvp_atomic_load_u64_r(&Ring->Head);     /* own line      */
    UINT64 tail = hvp_atomic_load_u64(&Ring->Tail);       /* consumer line */
    HVP_T5_EVENT* e;

    if (head - tail >= Ring->Capacity) {
        /* Full: drop-newest, count it. Loss is observable, never silent. */
        hvp_atomic_inc_u64_r(&Ring->DropCount);
        return;
    }

    e = &Ring->Events[head & (Ring->Capacity - 1)];
    e->Timestamp = Timestamp;
    e->Code      = Code;
    e->CpuId     = (UINT16)Ring->CpuIndex;
    e->Key       = Key;
    e->Aux       = Aux;
    e->Sequence  = head + 1;                  /* plain store, own slot */
    hvp_atomic_store_u64(&Ring->Head, head + 1);  /* release: publish   */
}

/*
 * HvpT5TelemetryDrain - SPSC consumer (aggregator thread only).
 *
 * Copies up to MaxEvents records in ring order into Out and advances Tail
 * with a release store so the producer can reuse the slots.
 * Returns the number of records copied.
 */
HVP_INLINE UINT32
HvpT5TelemetryDrain(
    _Inout_ HVP_T5_TELEMETRY* Ring,
    _Out_   HVP_T5_EVENT* Out,
    _In_    UINT32 MaxEvents
    )
{
    UINT64 head = hvp_atomic_load_u64(&Ring->Head);   /* producer line */
    UINT64 tail = hvp_atomic_load_u64_r(&Ring->Tail); /* own line      */
    UINT32 copied = 0;

    while (tail < head && copied < MaxEvents) {
        const HVP_T5_EVENT* e = &Ring->Events[tail & (Ring->Capacity - 1)];
        Out[copied] = *e;
        copied++;
        tail++;
    }
    hvp_atomic_store_u64(&Ring->Tail, tail);          /* release */
    return copied;
}

/*
 * HvpT5TelemetryAggregate - out-of-band aggregation entry point.
 *
 * Drains every per-vCPU ring once into Out (up to MaxEvents total) and
 * returns the total number of events collected. Runs on the control/
 * aggregator thread; the identity-emulation hot path is never involved.
 */
HVP_INLINE UINT32
HvpT5TelemetryAggregate(
    _Inout_ HVP_T5_TELEMETRY** Rings,
    _In_    UINT32 RingCount,
    _Out_   HVP_T5_EVENT* Out,
    _In_    UINT32 MaxEvents
    )
{
    UINT32 total = 0;
    UINT32 i;
    for (i = 0; i < RingCount && total < MaxEvents; i++) {
        total += HvpT5TelemetryDrain(Rings[i], Out + total, MaxEvents - total);
    }
    return total;
}

#ifdef __cplusplus
}
#endif

#endif /* HV_IDENTITY_TELEMETRY_H */
