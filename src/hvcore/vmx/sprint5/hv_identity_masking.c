/*++
Module Name:
    hv_identity_masking.c

Abstract:
    Sprint 5 reliability implementation for the transparent identity engine.

    The engine is deliberately transparent: CPUID.1:ECX[31] remains set and
    the HVCore identification leaves remain explicit.  Corruption and
    seqlock contention fail closed to native passthrough without modifying the
    caller supplied register block.
--*/

#include "hv_identity_masking.h"

#if defined(HVP_USERMODE_TEST)
#include <stddef.h>
#include <string.h>
#else
#include <stddef.h>
#endif

#define HVP_SNAPSHOT_CRC_BYTES 60u
#define HVP_CPUID_HV_BIT       (1u << 31)
#define HVP_HV_LEAF_BASE       0x40000000u
#define HVP_TRANSPARENT_COUNT  3u

#if defined(__GNUC__) && !defined(__clang__)
#define HVP_NOVECTOR __attribute__((optimize("no-tree-vectorize")))
#else
#define HVP_NOVECTOR
#endif

#if defined(_MSC_VER)
C_ASSERT(sizeof(HVP_IDENTITY_SNAPSHOT) == HVP_IDENTITY_SNAPSHOT_SIZE);
C_ASSERT(sizeof(HVP_LUT_ENTRY) == 32u);
C_ASSERT(sizeof(HVP_T5_EVENT) == HVP_T5_EVENT_SIZE);
#else
_Static_assert(sizeof(HVP_IDENTITY_SNAPSHOT) == HVP_IDENTITY_SNAPSHOT_SIZE,
               "snapshot size");
_Static_assert(sizeof(HVP_LUT_ENTRY) == 32u, "LUT entry size");
_Static_assert(sizeof(HVP_T5_EVENT) == HVP_T5_EVENT_SIZE,
               "telemetry event size");
_Static_assert(offsetof(HVP_IDENTITY_SNAPSHOT, Crc32) == 12u,
               "CRC field offset");
#endif

static VOID
HvpZeroMemory(_Out_ VOID *Destination, _In_ UINT32 Length)
{
#if defined(HVP_USERMODE_TEST)
    (void)memset(Destination, 0, (size_t)Length);
#else
    RtlZeroMemory(Destination, Length);
#endif
}

static VOID
HvpCopyMemory(_Out_ VOID *Destination, _In_ const VOID *Source, _In_ UINT32 Length)
{
#if defined(HVP_USERMODE_TEST)
    (void)memcpy(Destination, Source, (size_t)Length);
#else
    RtlCopyMemory(Destination, Source, Length);
#endif
}

static UINT32
HvpSnapshotCrc(_In_ const HVP_IDENTITY_SNAPSHOT *Snapshot)
{
    HVP_IDENTITY_SNAPSHOT copy = *Snapshot;
    copy.Crc32 = 0;
    return HvpCrc32(&copy, HVP_SNAPSHOT_CRC_BYTES);
}

static BOOLEAN
HvpSnapshotFieldsValid(_In_ const HVP_IDENTITY_SNAPSHOT *Snapshot)
{
    if (Snapshot->Magic != HVP_SNAPSHOT_MAGIC ||
        Snapshot->Version != HVP_SNAPSHOT_VERSION ||
        (Snapshot->Flags & HVP_SNAP_FLAG_VALID) == 0u) {
        return FALSE;
    }
    return (BOOLEAN)(HvpSnapshotCrc(Snapshot) == Snapshot->Crc32);
}

static VOID
HvpSetPassthrough(_Out_ HVP_LUT_ENTRY *Entry)
{
    Entry->AndEax = UINT32_MAX; Entry->OrEax = 0u;
    Entry->AndEbx = UINT32_MAX; Entry->OrEbx = 0u;
    Entry->AndEcx = UINT32_MAX; Entry->OrEcx = 0u;
    Entry->AndEdx = UINT32_MAX; Entry->OrEdx = 0u;
}

static VOID
HvpSetPolicyPassthrough(_Out_ HVP_CPUID_POLICY *Policy,
                        _In_ UINT32 Leaf,
                        _In_ UINT32 SubLeaf)
{
    HvpZeroMemory(Policy, (UINT32)sizeof(*Policy));
    Policy->Leaf = Leaf;
    Policy->SubLeaf = SubLeaf;
    Policy->AndEax = UINT32_MAX;
    Policy->AndEbx = UINT32_MAX;
    Policy->AndEcx = UINT32_MAX;
    Policy->AndEdx = UINT32_MAX;
}

static BOOLEAN
HvpPolicySameMask(_In_ const HVP_CPUID_POLICY *Left,
                  _In_ const HVP_CPUID_POLICY *Right)
{
    return (BOOLEAN)(Left->AndEax == Right->AndEax &&
                     Left->OrEax  == Right->OrEax  &&
                     Left->AndEbx == Right->AndEbx &&
                     Left->OrEbx  == Right->OrEbx  &&
                     Left->AndEcx == Right->AndEcx &&
                     Left->OrEcx  == Right->OrEcx  &&
                     Left->AndEdx == Right->AndEdx &&
                     Left->OrEdx  == Right->OrEdx);
}

static VOID
HvpPolicyToEntry(_Out_ HVP_LUT_ENTRY *Entry,
                 _In_ const HVP_CPUID_POLICY *Policy)
{
    Entry->AndEax = Policy->AndEax; Entry->OrEax = Policy->OrEax;
    Entry->AndEbx = Policy->AndEbx; Entry->OrEbx = Policy->OrEbx;
    Entry->AndEcx = Policy->AndEcx; Entry->OrEcx = Policy->OrEcx;
    Entry->AndEdx = Policy->AndEdx; Entry->OrEdx = Policy->OrEdx;
}

static UINT32
HvpFourCc(_In_ const char Text[4])
{
    const UINT8 *bytes = (const UINT8 *)Text;
    return (UINT32)bytes[0] | ((UINT32)bytes[1] << 8) |
           ((UINT32)bytes[2] << 16) | ((UINT32)bytes[3] << 24);
}

static VOID
HvpMakeTransparentPolicies(_Out_ HVP_CPUID_POLICY Policies[HVP_TRANSPARENT_COUNT])
{
    HvpSetPolicyPassthrough(&Policies[0], 1u, 0u);
    Policies[0].AndEcx = ~HVP_CPUID_HV_BIT;
    Policies[0].OrEcx = HVP_CPUID_HV_BIT;

    HvpSetPolicyPassthrough(&Policies[1], HVP_HV_LEAF_BASE, 0u);
    Policies[1].AndEax = 0u;
    Policies[1].AndEbx = 0u;
    Policies[1].AndEcx = 0u;
    Policies[1].AndEdx = 0u;
    Policies[1].OrEax = 0x40000001u;
    Policies[1].OrEbx = HvpFourCc("HVCo");
    Policies[1].OrEcx = HvpFourCc("reHV");
    Policies[1].OrEdx = HvpFourCc("Core");

    HvpSetPolicyPassthrough(&Policies[2], HVP_HV_LEAF_BASE + 1u, 0u);
    Policies[2].AndEax = 0u;
    Policies[2].AndEbx = 0u;
    Policies[2].AndEcx = 0u;
    Policies[2].AndEdx = 0u;
    Policies[2].OrEax = HVP_SNAPSHOT_VERSION;
}

UINT32
HvpCrc32(_In_ const void *Data, _In_ UINT32 Length)
{
    const UINT8 *bytes = (const UINT8 *)Data;
    UINT32 crc = UINT32_MAX;
    UINT32 i;

    if (Data == NULL && Length != 0u) {
        return 0u;
    }
    for (i = 0u; i < Length; ++i) {
        UINT32 bit;
        crc ^= bytes[i];
        for (bit = 0u; bit < 8u; ++bit) {
            UINT32 mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

UINT32
HvpIdentityBuildTransparentPolicy(_Out_ HVP_CPUID_POLICY *Out,
                                  _In_ UINT32 Capacity)
{
    HVP_CPUID_POLICY policies[HVP_TRANSPARENT_COUNT];
    UINT32 count = HVP_TRANSPARENT_COUNT;

    if (Out == NULL || Capacity == 0u) {
        return 0u;
    }
    HvpMakeTransparentPolicies(policies);
    if (Capacity < count) {
        count = Capacity;
    }
    HvpCopyMemory(Out, policies, count * (UINT32)sizeof(policies[0]));
    return count;
}

BOOLEAN
HvpIdentitySnapshotValid(_In_ const HVP_IDENTITY_ENGINE *Engine)
{
    HVP_IDENTITY_SNAPSHOT snapshot;
    UINT64 seq1;
    UINT64 seq2;

    if (Engine == NULL) {
        return FALSE;
    }
    seq1 = hvp_atomic_load_u64(&Engine->Seq);
    if ((seq1 & 1u) != 0u) {
        return FALSE;
    }
    snapshot.Magic = Engine->Snapshot.Magic;
    snapshot.Version = Engine->Snapshot.Version;
    snapshot.Flags = Engine->Snapshot.Flags;
    snapshot.Crc32 = Engine->Snapshot.Crc32;
    snapshot.Generation = Engine->Snapshot.Generation;
    snapshot.LutChecksum = Engine->Snapshot.LutChecksum;
    snapshot.PolicyCount = Engine->Snapshot.PolicyCount;
    snapshot.TscFrequency = Engine->Snapshot.TscFrequency;
    snapshot.MaxVendorLeaf = Engine->Snapshot.MaxVendorLeaf;
    snapshot.Reserved2 = Engine->Snapshot.Reserved2;
    snapshot.Reserved3 = Engine->Snapshot.Reserved3;
    snapshot.Reserved4 = Engine->Snapshot.Reserved4;
    if (!HvpSnapshotFieldsValid(&snapshot)) {
        return FALSE;
    }
    if (snapshot.LutChecksum != HvpCrc32(Engine->Lut,
                                         (UINT32)sizeof(Engine->Lut))) {
        return FALSE;
    }
    seq2 = hvp_atomic_load_u64(&Engine->Seq);
    return (BOOLEAN)(seq1 == seq2 && (seq2 & 1u) == 0u);
}

static VOID
HvpTelemetry(_Inout_ HVP_IDENTITY_ENGINE *Engine,
             _In_ UINT16 Code,
             _In_ UINT32 Key,
             _In_ UINT64 Aux)
{
    if (Engine->Telemetry != NULL) {
        HvpT5TelemetryRecord(Engine->Telemetry, Code, Key, Aux,
                             hvp_atomic_load_u64_r(&Engine->Seq));
    }
}

static HVP_IDENTITY_STATUS
HvpStagePolicy(_Inout_ HVP_IDENTITY_ENGINE *Engine,
               _Inout_ UINT64 Keys[HVP_LUT_ENTRIES],
               _Inout_ UINT8 Used[HVP_LUT_ENTRIES],
               _In_ const HVP_CPUID_POLICY *Policy)
{
    UINT32 index = HVP_LUT_INDEX(Policy->Leaf, Policy->SubLeaf);
    UINT64 key = ((UINT64)Policy->Leaf << 32) | (UINT64)Policy->SubLeaf;
    UINT32 i;

    for (i = 0u; i < HVP_LUT_ENTRIES; ++i) {
        if (Used[i] != 0u && Keys[i] == key) {
            HVP_CPUID_POLICY prior;
            HvpZeroMemory(&prior, (UINT32)sizeof(prior));
            prior.AndEax = Engine->ScratchLut[index].AndEax;
            prior.OrEax = Engine->ScratchLut[index].OrEax;
            prior.AndEbx = Engine->ScratchLut[index].AndEbx;
            prior.OrEbx = Engine->ScratchLut[index].OrEbx;
            prior.AndEcx = Engine->ScratchLut[index].AndEcx;
            prior.OrEcx = Engine->ScratchLut[index].OrEcx;
            prior.AndEdx = Engine->ScratchLut[index].AndEdx;
            prior.OrEdx = Engine->ScratchLut[index].OrEdx;
            if (!HvpPolicySameMask(Policy, &prior)) {
                return HVP_IDENTITY_LUT_COLLISION;
            }
            return HVP_IDENTITY_OK;
        }
    }
    if (Used[index] != 0u) {
        HVP_CPUID_POLICY prior;
        HvpZeroMemory(&prior, (UINT32)sizeof(prior));
        prior.AndEax = Engine->ScratchLut[index].AndEax;
        prior.OrEax = Engine->ScratchLut[index].OrEax;
        prior.AndEbx = Engine->ScratchLut[index].AndEbx;
        prior.OrEbx = Engine->ScratchLut[index].OrEbx;
        prior.AndEcx = Engine->ScratchLut[index].AndEcx;
        prior.OrEcx = Engine->ScratchLut[index].OrEcx;
        prior.AndEdx = Engine->ScratchLut[index].AndEdx;
        prior.OrEdx = Engine->ScratchLut[index].OrEdx;
        if (!HvpPolicySameMask(Policy, &prior)) {
            return HVP_IDENTITY_LUT_COLLISION;
        }
        return HVP_IDENTITY_OK;
    }
    HvpPolicyToEntry(&Engine->ScratchLut[index], Policy);
    Keys[index] = key;
    Used[index] = 1u;
    return HVP_IDENTITY_OK;
}

static UINT32
HvpCountProgrammed(_In_ const HVP_LUT_ENTRY *Lut)
{
    HVP_LUT_ENTRY pass;
    UINT32 count = 0u;
    UINT32 i;
    HvpSetPassthrough(&pass);
    for (i = 0u; i < HVP_LUT_ENTRIES; ++i) {
        const UINT8 *left = (const UINT8 *)&Lut[i];
        const UINT8 *right = (const UINT8 *)&pass;
        UINT32 j;
        BOOLEAN different = FALSE;
        for (j = 0u; j < (UINT32)sizeof(HVP_LUT_ENTRY); ++j) {
            if (left[j] != right[j]) {
                different = TRUE;
                break;
            }
        }
        if (different) {
            ++count;
        }
    }
    return count;
}

HVP_IDENTITY_STATUS
HvpIdentityPublishConfig(_Inout_ HVP_IDENTITY_ENGINE *Engine,
                         _In_ const HVP_CPUID_POLICY *Policies,
                         _In_ UINT32 PolicyCount,
                         _In_ UINT64 Generation,
                         _In_ UINT64 TscFrequency)
{
    HVP_CPUID_POLICY transparent[HVP_TRANSPARENT_COUNT];
    UINT64 keys[HVP_LUT_ENTRIES];
    UINT8 used[HVP_LUT_ENTRIES];
    HVP_IDENTITY_SNAPSHOT snapshot;
    UINT64 expected;
    UINT32 i;
    HVP_IDENTITY_STATUS status;

    if (Engine == NULL || (Policies == NULL && PolicyCount != 0u)) {
        return HVP_IDENTITY_INVALID_ARG;
    }
    expected = hvp_atomic_load_u64(&Engine->Seq);
    if ((expected & 1u) != 0u) {
        HvpTelemetry(Engine, HVP_T5_CONFIG_REJECTED, 0u, expected);
        return HVP_IDENTITY_WRITER_BUSY;
    }
    if (!hvp_atomic_cas_u64(&Engine->Seq, &expected, expected + 1u)) {
        HvpTelemetry(Engine, HVP_T5_CONFIG_REJECTED, 0u, expected);
        return HVP_IDENTITY_WRITER_BUSY;
    }

    HvpMakeTransparentPolicies(transparent);
    HvpZeroMemory(used, (UINT32)sizeof(used));
    HvpZeroMemory(keys, (UINT32)sizeof(keys));
    for (i = 0u; i < HVP_LUT_ENTRIES; ++i) {
        HvpSetPassthrough(&Engine->ScratchLut[i]);
    }

    for (i = 0u; i < HVP_TRANSPARENT_COUNT; ++i) {
        status = HvpStagePolicy(Engine, keys, used, &transparent[i]);
        if (status != HVP_IDENTITY_OK) {
            HvpTelemetry(Engine, HVP_T5_LUT_COLLISION, transparent[i].Leaf,
                         transparent[i].SubLeaf);
            hvp_mm_sfence();
            hvp_atomic_store_u64(&Engine->Seq, expected + 2u);
            return status;
        }
    }
    for (i = 0u; i < PolicyCount; ++i) {
        HVP_CPUID_POLICY mandatory;
        BOOLEAN reserved = FALSE;
        UINT32 m;
        for (m = 0u; m < HVP_TRANSPARENT_COUNT; ++m) {
            if (Policies[i].Leaf == transparent[m].Leaf &&
                Policies[i].SubLeaf == transparent[m].SubLeaf) {
                mandatory = transparent[m];
                reserved = TRUE;
                break;
            }
        }
        if (reserved && !HvpPolicySameMask(&Policies[i], &mandatory)) {
            HvpTelemetry(Engine, HVP_T5_LUT_COLLISION, Policies[i].Leaf,
                         Policies[i].SubLeaf);
            hvp_mm_sfence();
            hvp_atomic_store_u64(&Engine->Seq, expected + 2u);
            return HVP_IDENTITY_LUT_COLLISION;
        }
        status = HvpStagePolicy(Engine, keys, used, &Policies[i]);
        if (status != HVP_IDENTITY_OK) {
            HvpTelemetry(Engine, HVP_T5_LUT_COLLISION, Policies[i].Leaf,
                         Policies[i].SubLeaf);
            hvp_mm_sfence();
            hvp_atomic_store_u64(&Engine->Seq, expected + 2u);
            return status;
        }
    }

    snapshot.Magic = HVP_SNAPSHOT_MAGIC;
    snapshot.Version = HVP_SNAPSHOT_VERSION;
    snapshot.Flags = HVP_SNAP_FLAG_VALID;
    snapshot.Crc32 = 0u;
    snapshot.Generation = Generation;
    snapshot.LutChecksum = HvpCrc32(Engine->ScratchLut,
                                    (UINT32)sizeof(Engine->ScratchLut));
    snapshot.PolicyCount = HvpCountProgrammed(Engine->ScratchLut);
    snapshot.TscFrequency = TscFrequency;
    snapshot.MaxVendorLeaf = HVP_HV_LEAF_BASE + 1u;
    snapshot.Reserved2 = 0u;
    snapshot.Reserved3 = 0u;
    snapshot.Reserved4 = 0u;
    snapshot.Crc32 = HvpSnapshotCrc(&snapshot);

    HvpCopyMemory(Engine->Lut, Engine->ScratchLut,
                  (UINT32)sizeof(Engine->Lut));
    Engine->ValidatedSnapshot = snapshot;
    Engine->Snapshot = snapshot;
    hvp_mm_sfence();
    hvp_atomic_store_u32(&Engine->Mode, HVP_MODE_EMULATE);
    HvpTelemetry(Engine, HVP_T5_CONFIG_PUBLISHED, 0u, Generation);
    hvp_mm_sfence();
    hvp_atomic_store_u64(&Engine->Seq, expected + 2u);
    return HVP_IDENTITY_OK;
}

HVP_IDENTITY_STATUS
HvpIdentityInit(_Inout_ HVP_IDENTITY_ENGINE *Engine,
                _Inout_ HVP_T5_TELEMETRY *Telemetry,
                _In_ UINT32 CpuIndex)
{
    HVP_CPUID_POLICY policies[HVP_TRANSPARENT_COUNT];
    UINT32 count;
    HVP_IDENTITY_STATUS status;

    if (Engine == NULL || Telemetry == NULL) {
        return HVP_IDENTITY_INVALID_ARG;
    }
    HvpZeroMemory(Engine, (UINT32)sizeof(*Engine));
    HvpT5TelemetryInit(Telemetry, CpuIndex);
    Engine->Telemetry = Telemetry;
    Engine->CpuIndex = CpuIndex;
    hvp_atomic_store_u64(&Engine->Seq, 0u);
    hvp_atomic_store_u32(&Engine->Mode, HVP_MODE_NATIVE_PASSTHROUGH);

    count = HvpIdentityBuildTransparentPolicy(policies,
                                               HVP_TRANSPARENT_COUNT);
    status = HvpIdentityPublishConfig(Engine, policies, count, 1u, 0u);
    if (status == HVP_IDENTITY_OK) {
        HvpTelemetry(Engine, HVP_T5_SNAPSHOT_INIT, 0u,
                     Engine->Snapshot.Generation);
    } else {
        HvpIdentityForceNative(Engine);
    }
    return status;
}

static VOID
HvpFallback(_Inout_ HVP_IDENTITY_ENGINE *Engine, _In_ UINT16 Event,
            _In_ UINT32 Leaf, _In_ UINT64 Aux)
{
    ++Engine->NativeFallbackCount;
    HvpTelemetry(Engine, Event, Leaf, Aux);
}

HVP_NOVECTOR
HVP_IDENTITY_STATUS
HvpIdentityCpuid(_Inout_ HVP_IDENTITY_ENGINE *Engine,
                 _In_ UINT32 Leaf,
                 _In_ UINT32 SubLeaf,
                 _Inout_ HVP_CPUID_REGS *Regs)
{
    HVP_LUT_ENTRY entry;
    HVP_CPUID_REGS native;
    HVP_CPUID_REGS answer;
    UINT64 seq;
    UINT64 seq2;
    UINT64 integrity;
    UINT32 index;

    if (Engine == NULL || Regs == NULL) {
        return HVP_IDENTITY_INVALID_ARG;
    }
    if (hvp_atomic_load_u32(&Engine->Mode) != HVP_MODE_EMULATE) {
        ++Engine->PassthroughCount;
        return HVP_IDENTITY_NATIVE;
    }
    seq = hvp_atomic_load_u64(&Engine->Seq);
    if ((seq & 1u) != 0u) {
        HvpFallback(Engine, HVP_T5_SEQLOCK_FALLBACK, Leaf, seq);
        return HVP_IDENTITY_NATIVE;
    }

    /* Publish validates the mandatory CRC before storing both copies.
     * A branchless field comparison detects every post-publish mutation
     * without recomputing the bit-at-a-time CRC on each VM exit. */
    integrity =
        (UINT64)(Engine->Snapshot.Magic ^
                 Engine->ValidatedSnapshot.Magic) |
        (UINT64)(Engine->Snapshot.Version ^
                 Engine->ValidatedSnapshot.Version) |
        (UINT64)(Engine->Snapshot.Flags ^
                 Engine->ValidatedSnapshot.Flags) |
        (UINT64)(Engine->Snapshot.Crc32 ^
                 Engine->ValidatedSnapshot.Crc32) |
        (Engine->Snapshot.Generation ^
         Engine->ValidatedSnapshot.Generation) |
        (UINT64)(Engine->Snapshot.LutChecksum ^
                 Engine->ValidatedSnapshot.LutChecksum) |
        (UINT64)(Engine->Snapshot.PolicyCount ^
                 Engine->ValidatedSnapshot.PolicyCount) |
        (Engine->Snapshot.TscFrequency ^
         Engine->ValidatedSnapshot.TscFrequency) |
        (UINT64)(Engine->Snapshot.MaxVendorLeaf ^
                 Engine->ValidatedSnapshot.MaxVendorLeaf) |
        (UINT64)(Engine->Snapshot.Reserved2 ^
                 Engine->ValidatedSnapshot.Reserved2) |
        (Engine->Snapshot.Reserved3 ^
         Engine->ValidatedSnapshot.Reserved3) |
        (Engine->Snapshot.Reserved4 ^
         Engine->ValidatedSnapshot.Reserved4);
    if (integrity != 0u) {
        ++Engine->CrcFailCount;
        ++Engine->FailCloseCount;
        HvpIdentityForceNative(Engine);
        HvpTelemetry(Engine, HVP_T5_SNAPSHOT_INVALID, Leaf, seq);
        HvpTelemetry(Engine, HVP_T5_FAILCLOSE_CPUID, Leaf, seq);
        return HVP_IDENTITY_FAIL_CLOSED;
    }

    native.Eax = Regs->Eax;
    native.Ebx = Regs->Ebx;
    native.Ecx = Regs->Ecx;
    native.Edx = Regs->Edx;
    index = HVP_LUT_INDEX(Leaf, SubLeaf);
    entry.AndEax = Engine->Lut[index].AndEax;
    entry.OrEax = Engine->Lut[index].OrEax;
    entry.AndEbx = Engine->Lut[index].AndEbx;
    entry.OrEbx = Engine->Lut[index].OrEbx;
    entry.AndEcx = Engine->Lut[index].AndEcx;
    entry.OrEcx = Engine->Lut[index].OrEcx;
    entry.AndEdx = Engine->Lut[index].AndEdx;
    entry.OrEdx = Engine->Lut[index].OrEdx;
    answer.Eax = (native.Eax & entry.AndEax) | entry.OrEax;
    answer.Ebx = (native.Ebx & entry.AndEbx) | entry.OrEbx;
    answer.Ecx = (native.Ecx & entry.AndEcx) | entry.OrEcx;
    answer.Edx = (native.Edx & entry.AndEdx) | entry.OrEdx;

    seq2 = hvp_atomic_load_u64(&Engine->Seq);
    if (seq2 != seq || (seq2 & 1u) != 0u ||
        hvp_atomic_load_u32(&Engine->Mode) != HVP_MODE_EMULATE) {
        HvpFallback(Engine, HVP_T5_SEQLOCK_FALLBACK, Leaf, seq2);
        return HVP_IDENTITY_NATIVE;
    }
    Regs->Eax = answer.Eax;
    Regs->Ebx = answer.Ebx;
    Regs->Ecx = answer.Ecx;
    Regs->Edx = answer.Edx;
    ++Engine->EmulatedCount;
    return HVP_IDENTITY_OK;
}

VOID
HvpIdentityForceNative(_Inout_ HVP_IDENTITY_ENGINE *Engine)
{
    if (Engine == NULL) {
        return;
    }
    hvp_mm_sfence();
    (void)hvp_atomic_xchg_u32(&Engine->Mode, HVP_MODE_NATIVE_PASSTHROUGH);
    hvp_mm_lfence();
    HvpTelemetry(Engine, HVP_T5_FORCED_NATIVE, 0u, 0u);
}

VOID
HvpIdentityAggregateTotals(_In_ HVP_IDENTITY_ENGINE **Engines,
                           _In_ UINT32 Count,
                           _Out_ HVP_IDENTITY_TOTALS *Totals)
{
    UINT32 i;

    if (Totals == NULL) {
        return;
    }
    HvpZeroMemory(Totals, (UINT32)sizeof(*Totals));
    if (Engines == NULL) {
        return;
    }
    for (i = 0u; i < Count; ++i) {
        const HVP_IDENTITY_ENGINE *engine = Engines[i];
        if (engine == NULL) {
            continue;
        }
        Totals->Emulated += engine->EmulatedCount;
        Totals->Passthrough += engine->PassthroughCount;
        Totals->NativeFallback += engine->NativeFallbackCount;
        Totals->FailClose += engine->FailCloseCount;
        Totals->CrcFail += engine->CrcFailCount;
        if (engine->Telemetry != NULL) {
            Totals->TelemetryDrops +=
                hvp_atomic_load_u64(&engine->Telemetry->DropCount);
        }
    }
}
