// ============================================================================
// svm/npt_runtime_contract.c — compile-only NPT API contract.
// ============================================================================
#include <ntddk.h>
#include "npt/npt_runtime_api.h"

C_ASSERT(sizeof(PEPT_STATE) == sizeof(PVOID));

VOID HvNptRuntimeContractReference(VOID)
{
    PEPT_STATE (*build)(VOID) = NptBuildIdentity;
    VOID (*destroy)(PEPT_STATE) = NptDestroy;
    BOOLEAN (*split)(PEPT_STATE, UINT64) = NptSplit2Mb;
    UINT64* (*get_pte)(PEPT_STATE, UINT64) = NptGetPte;

    UNREFERENCED_PARAMETER(build);
    UNREFERENCED_PARAMETER(destroy);
    UNREFERENCED_PARAMETER(split);
    UNREFERENCED_PARAMETER(get_pte);
}
