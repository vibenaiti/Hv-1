// ============================================================================
// svm_probe.h — read-only AMD-V capability probe contract.
// ============================================================================
#pragma once

#include <ntddk.h>

typedef struct _SVM_CAPABILITY_STATE {
    UINT32 MaxExtendedLeaf;
    UINT32 Revision;
    UINT32 AsidCount;
    BOOLEAN SvmSupported;
    BOOLEAN NptSupported;
    BOOLEAN NripsSupported;
    UCHAR Reserved;
} SVM_CAPABILITY_STATE, *PSVM_CAPABILITY_STATE;

C_ASSERT(sizeof(SVM_CAPABILITY_STATE) == 16);

BOOLEAN
SvmProbeCpuid(
    _Out_ PSVM_CAPABILITY_STATE State
    );
