/*++
Module Name:
    hv_identity_masking.h

Abstract:
    Sprint 5 REMEDIATION (RDR) - Hardware Identity Emulation engine,
    refactored per the five mandatory architectural requirements:

    1. PER-VCPU ISOLATION
       One HVP_IDENTITY_ENGINE per vCPU. Hot-path counters and the SPSC
       telemetry ring (hv_identity_telemetry.h) are owned by exactly one
       vCPU; aggregation is asynchronous and out-of-band. No cache line
       is written by more than one CPU: zero cache-line bouncing.

    2. < 50 CYCLES, DETERMINISTIC
       Direct-mapped LUT indexed by bits of EAX/ECX (no hash, no search,
       no data-dependent branch). Hot path is linear and branchless: the
       answer is (native & And) | Or per register - pure bitwise masks.
       RDTSCP/LFENCE cycle-accurate profiling lives in the test harness
       (hv_identity_masking_test.c), never in the engine itself.

    3. STRICT SEQLOCK
       Seq even = stable, odd = writer active.
       Reader: acquire-load Seq; odd -> IMMEDIATE native fallback (no
               spin, no retry loop on the hot path); re-check Seq after
               the read; mismatch -> discard, native fallback.
       Writer: CAS even->odd only; if Seq already odd, the writer is
               REJECTED (HVP_IDENTITY_WRITER_BUSY); publish ends with a
               release store of (claimed_seq + 2).

    4. INTEGRAL FAIL-CLOSED
       The 64-byte snapshot carries a MANDATORY CRC32 (field Crc32 over
       bytes [0,60)). Publish validates the CRC and preserves an immutable
       validated copy; the hot path compares every field against that copy
       before committing an answer. On failure the engine switches atomically
       to MODE_NATIVE_PASSTHROUGH (SFENCE/LFENCE ordered) and the guest
       receives the untouched native values: zero emulated output during
       or after corruption.

    5. ZERO-SIDE-EFFECT ABI
       HvpIdentityCpuid is a leaf function: integer registers only, no
       XMM/YMM/ZMM, no heavy register saving, stack stays aligned, guest
       RFLAGS untouched. All mask application is scalar by construction.
       WDK build: /kernel; hot path emits no vector instructions.

    TRANSPARENT IDENTITY (mandatory, non-negotiable):
       The hypervisor identity remains VISIBLE:
         - CPUID.1:ECX[31] (hypervisor-present) is FORCED TO 1;
         - leaves 0x40000000-0x400000FF report vendor "HVCoreHVCore" and
           the interface version leaf 0x40000001;
         - corruption or contention NEVER fabricates values: the engine
           falls back to native passthrough.
       Goal: jitter minimization and transparent, deterministic answers
       for mission-critical workloads. This module does not conceal the
       hypervisor.

Environment:
    Kernel-mode (WDK, /kernel) or user-mode test harness (HVP_USERMODE_TEST).
--*/

#ifndef HV_IDENTITY_MASKING_H
#define HV_IDENTITY_MASKING_H

#include "hv_identity_telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Mandatory fixed sizes ------------------------------------------- */
#define HVP_IDENTITY_SNAPSHOT_SIZE   64u
#define HVP_IDENTITY_NAME_MAX        32u
#define HVP_LUT_ENTRIES              512u   /* direct-mapped, power of two */

/* ---- Engine modes ----------------------------------------------------- */
#define HVP_MODE_NATIVE_PASSTHROUGH  0u     /* fail-closed ground state    */
#define HVP_MODE_EMULATE             1u

/* ---- Snapshot --------------------------------------------------------- */
#define HVP_SNAPSHOT_MAGIC           0x35564948u  /* 'HIV5' */
#define HVP_SNAPSHOT_VERSION         0x00050002u

#define HVP_SNAP_FLAG_VALID          0x00000001u

/*
 * 64-byte integrity snapshot. Crc32 is MANDATORY and covers bytes [0,60).
 * LutChecksum chains the integrity of the 16 KB LUT into the 64-byte
 * snapshot: the writer computes it over the LUT at publish time; any
 * post-publish LUT corruption is detected on the next publish/validate
 * cycle, and snapshot corruption is detected on EVERY answer.
 */
typedef struct HVP_ALIGN64 _HVP_IDENTITY_SNAPSHOT {
    UINT32 Magic;          /*  4: HVP_SNAPSHOT_MAGIC                       */
    UINT32 Version;        /*  4: HVP_SNAPSHOT_VERSION                     */
    UINT32 Flags;          /*  4: HVP_SNAP_FLAG_*                          */
    UINT32 Crc32;          /*  4: MANDATORY - CRC32 of bytes [0,60)        */
    UINT64 Generation;     /*  8: monotonic publish generation             */
    UINT32 LutChecksum;    /*  4: writer-computed CRC32 of the active LUT  */
    UINT32 PolicyCount;    /*  4: programmed (non-passthrough) entries     */
    UINT64 TscFrequency;   /*  8: informational, telemetry scaling         */
    UINT32 MaxVendorLeaf;  /*  4: 0x40000001 (hypervisor interface range)  */
    UINT32 Reserved2;      /*  4                                           */
    UINT64 Reserved3;      /*  8                                           */
    UINT64 Reserved4;      /*  8                                           */
} HVP_IDENTITY_SNAPSHOT;   /* = 64 bytes                                   */

/* ---- CPUID register block --------------------------------------------- */
typedef struct _HVP_CPUID_REGS {
    UINT32 Eax, Ebx, Ecx, Edx;
} HVP_CPUID_REGS;

/* ---- Direct-mapped LUT ------------------------------------------------ */
/*
 * Index built strictly from EAX/ECX bits (no hash):
 *   bits [5:0] = EAX[5:0]        (leaf low bits)
 *   bits [7:6] = EAX[31:30]      (basic / hypervisor / extended ranges)
 *   bit  [8]   = ECX[0]          (subleaf parity)
 * Collisions between distinct keys needing DIFFERENT masks are detected
 * at publish time and reject the publish (HVP_IDENTITY_LUT_COLLISION);
 * the hot path itself never probes, never retries, never branches on key.
 */
#define HVP_LUT_INDEX(leaf, subleaf) \
    ( ((((UINT32)(leaf)) & 0x3Fu)                    ) | \
      ((((UINT32)(leaf)) >> 24) & 0xC0u              ) | \
      ((((UINT32)(subleaf)) & 1u) << 8)              )

/*
 * 32-byte entry. Semantics per register: out = (native & And) | Or.
 * A passthrough entry is And=0xFFFFFFFF, Or=0 for all four registers:
 * the SAME branchless expression yields the native value, so LUT-hit and
 * emulation flow through one identical instruction stream (<10 cycles
 * of jitter between them).
 */
typedef struct _HVP_LUT_ENTRY {
    UINT32 AndEax, OrEax;
    UINT32 AndEbx, OrEbx;
    UINT32 AndEcx, OrEcx;
    UINT32 AndEdx, OrEdx;
} HVP_LUT_ENTRY;   /* = 32 bytes */

/* ---- Status codes ------------------------------------------------------ */
typedef enum _HVP_IDENTITY_STATUS {
    HVP_IDENTITY_OK              = 0,   /* emulated answer committed        */
    HVP_IDENTITY_NATIVE          = 1,   /* native passthrough answer        */
    HVP_IDENTITY_FAIL_CLOSED     = 2,   /* corruption detected; native now  */
    HVP_IDENTITY_WRITER_BUSY     = 3,   /* publish rejected: Seq already odd*/
    HVP_IDENTITY_LUT_COLLISION   = 4,   /* publish rejected: slot collision */
    HVP_IDENTITY_INVALID_ARG     = -1,
    HVP_IDENTITY_SNAPSHOT_BAD    = -2
} HVP_IDENTITY_STATUS;

/* ---- Policy (control-plane input to publish) --------------------------- */
typedef struct _HVP_CPUID_POLICY {
    UINT32 Leaf;
    UINT32 SubLeaf;
    UINT32 AndEax, OrEax;
    UINT32 AndEbx, OrEbx;
    UINT32 AndEcx, OrEcx;
    UINT32 AndEdx, OrEdx;
} HVP_CPUID_POLICY;

/* ---- Per-vCPU engine ---------------------------------------------------- */
/*
 * One engine per vCPU. Line ownership:
 *   Line 0 (Seq/Mode)   : written only by the control writer under the
 *                         seqlock protocol; read by the owning vCPU.
 *   Line 1 (Snapshot)   : written only under the seqlock; CRC-validated
 *                         by the owning vCPU before every answer.
 *   Line 2 (Counters)   : written ONLY by the owning vCPU; read by the
 *                         out-of-band aggregator. Single-writer lines.
 *   ScratchLut          : writer-only staging area (publish time).
 *   Lut                 : written only under the seqlock; read on the
 *                         hot path with relaxed loads (single writer).
 */
typedef struct HVP_ALIGN64 _HVP_IDENTITY_ENGINE {
    /* ---- Line 0: hot control ---- */
    UINT64                 Seq;          /* strict seqlock (atomic)        */
    UINT32                 Mode;         /* HVP_MODE_* (atomic)            */
    UINT32                 CpuIndex;     /* owning vCPU                    */
    UINT8                  _pad0[48];
    /* ---- Line 1: integrity snapshot (CRC32 protected) ---- */
    HVP_IDENTITY_SNAPSHOT  Snapshot;     /* 64 bytes                       */
    /* ---- Line 2: immutable validated snapshot used by hot readers ---- */
    HVP_IDENTITY_SNAPSHOT  ValidatedSnapshot;
    /* ---- Line 3: owner-vCPU counters + borrowed telemetry ---- */
    UINT64                 EmulatedCount;
    UINT64                 PassthroughCount;
    UINT64                 NativeFallbackCount;
    UINT64                 FailCloseCount;
    UINT64                 CrcFailCount;
    HVP_T5_TELEMETRY*      Telemetry;    /* borrowed, per-vCPU SPSC ring   */
    UINT8                  _pad2[16];
    /* ---- Writer-only scratch LUT (publish staging, 16 KB) ---- */
    HVP_LUT_ENTRY          ScratchLut[HVP_LUT_ENTRIES];
    /* ---- Active direct-mapped LUT (16 KB) ---- */
    HVP_LUT_ENTRY          Lut[HVP_LUT_ENTRIES];
} HVP_IDENTITY_ENGINE;

/* ---- API ---------------------------------------------------------------- */

/*
 * HvpIdentityInit - initialize a per-vCPU engine (single-threaded).
 * Binds the per-vCPU SPSC telemetry ring and installs the default
 * TRANSPARENT policy (hypervisor-present bit forced to 1, "HVCoreHVCore"
 * vendor leaves). Engine starts in MODE_NATIVE_PASSTHROUGH and moves to
 * MODE_EMULATE only after the initial publish validates. Fail-closed at
 * birth: any init failure leaves the engine answering native.
 */
HVP_IDENTITY_STATUS
HvpIdentityInit(
    _Inout_ HVP_IDENTITY_ENGINE*  Engine,
    _Inout_ HVP_T5_TELEMETRY*     Telemetry,
    _In_    UINT32                CpuIndex
    );

/*
 * HvpIdentityBuildTransparentPolicy - fill Out with the default
 * transparent-identity policy (3 entries). Returns the entry count.
 */
UINT32
HvpIdentityBuildTransparentPolicy(
    _Out_ HVP_CPUID_POLICY* Out,
    _In_  UINT32 Capacity
    );

/*
 * HvpIdentityPublishConfig - control-plane writer (NOT the hot path).
 *
 * Builds the LUT from Policies into the writer-only scratch area,
 * rejects publishes whose keys collide with different masks, claims the
 * seqlock with a CAS even->odd (rejects if already odd), copies LUT +
 * snapshot with a fresh CRC32, then releases with Seq = claimed + 2.
 * On success the engine enters MODE_EMULATE.
 */
HVP_IDENTITY_STATUS
HvpIdentityPublishConfig(
    _Inout_ HVP_IDENTITY_ENGINE*  Engine,
    _In_    const HVP_CPUID_POLICY* Policies,
    _In_    UINT32                PolicyCount,
    _In_    UINT64                Generation,
    _In_    UINT64                TscFrequency
    );

/*
 * HvpIdentityCpuid - HOT PATH. Leaf function, integer registers only.
 *
 * Regs MUST be pre-filled with the native CPUID values for
 * (Leaf, SubLeaf) by the exit handler. The engine either commits the
 * emulated answer in-place or returns them UNTOUCHED (native), so a
 * failure can never leak a fabricated value:
 *
 *   Mode != EMULATE        -> HVP_IDENTITY_NATIVE, Regs untouched
 *   Seq odd (writer active)-> immediate fallback, Regs untouched
 *   Snapshot differs from the validated publish image
 *                          -> atomic fail-closed to MODE_NATIVE_PASSTHROUGH
 *                             (SFENCE/LFENCE), Regs untouched
 *   Seq changed mid-read   -> discard, Regs untouched
 *   otherwise              -> (native & And) | Or committed in-place
 */
HVP_IDENTITY_STATUS
HvpIdentityCpuid(
    _Inout_ HVP_IDENTITY_ENGINE* Engine,
    _In_    UINT32 Leaf,
    _In_    UINT32 SubLeaf,
    _Inout_ HVP_CPUID_REGS* Regs
    );

/*
 * HvpIdentityForceNative - external fail-closed kill-switch.
 * Atomic switch to MODE_NATIVE_PASSTHROUGH with SFENCE/LFENCE ordering.
 */
VOID
HvpIdentityForceNative(_Inout_ HVP_IDENTITY_ENGINE* Engine);

/* Full snapshot re-validation (control path / tests / aggregator). */
BOOLEAN
HvpIdentitySnapshotValid(_In_ const HVP_IDENTITY_ENGINE* Engine);

/* CRC32 (SSE4.2 hardware on x86-64; portable software fallback). Public
 * for tests. Self-consistent raw accumulator (no final XOR). */
UINT32
HvpCrc32(_In_ const void* Data, _In_ UINT32 Length);

/* Out-of-band counter aggregation across per-vCPU engines. */
typedef struct _HVP_IDENTITY_TOTALS {
    UINT64 Emulated;
    UINT64 Passthrough;
    UINT64 NativeFallback;
    UINT64 FailClose;
    UINT64 CrcFail;
    UINT64 TelemetryDrops;
} HVP_IDENTITY_TOTALS;

VOID
HvpIdentityAggregateTotals(
    _In_  HVP_IDENTITY_ENGINE** Engines,
    _In_  UINT32 Count,
    _Out_ HVP_IDENTITY_TOTALS* Totals
    );

#ifdef __cplusplus
}
#endif

#endif /* HV_IDENTITY_MASKING_H */
