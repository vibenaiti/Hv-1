// ============================================================================
// svm/probe.c — read-only AMD-V capability probe.
//
// This unit reads CPUID only. It does not touch MSRs, allocate backend state,
// change control registers, or enter SVM root mode.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "svm/svm_probe.h"

#define SVM_PROBE_EXT_FEATURES 0x80000001U
#define SVM_PROBE_REVISION     0x8000000AU
#define SVM_FEATURE_BIT        (1U << 2)
#define SVM_NPT_BIT            (1U << 0)
#define SVM_NRIPS_BIT          (1U << 3)

BOOLEAN
SvmProbeCpuid(
    _Out_ PSVM_CAPABILITY_STATE State
    )
{
    int info[4] = {0};
    UINT32 maxExtended;
    BOOLEAN supported;

    if (State == NULL) {
        return FALSE;
    }

    RtlZeroMemory(State, sizeof(*State));

    __cpuidex(info, 0x80000000, 0);
    maxExtended = (UINT32)info[0];
    State->MaxExtendedLeaf = maxExtended;
    if (maxExtended < SVM_PROBE_REVISION) {
        return FALSE;
    }

    __cpuidex(info, SVM_PROBE_EXT_FEATURES, 0);
    State->SvmSupported = ((UINT32)info[2] & SVM_FEATURE_BIT) != 0;
    if (!State->SvmSupported) {
        return FALSE;
    }

    __cpuidex(info, SVM_PROBE_REVISION, 0);
    State->Revision = (UINT32)info[0] & 0xFFU;
    State->AsidCount = (UINT32)info[1];
    State->NptSupported = ((UINT32)info[3] & SVM_NPT_BIT) != 0;
    State->NripsSupported = ((UINT32)info[3] & SVM_NRIPS_BIT) != 0;

    supported = State->Revision != 0 &&
                State->AsidCount >= 2 &&
                State->NptSupported;
    return supported;
}
