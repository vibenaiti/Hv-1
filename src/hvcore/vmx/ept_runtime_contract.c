// ============================================================================
// vmx/ept_runtime_contract.c — compile-only EPT API contract.
// ============================================================================
#include <ntddk.h>
#include "ept/ept_runtime_api.h"

C_ASSERT(sizeof(PEPT_STATE) == sizeof(PVOID));

VOID HvEptRuntimeContractReference(VOID)
{
    PEPT_STATE (*build)(VOID) = EptBuildIdentity;
    VOID (*destroy)(PEPT_STATE) = EptDestroy;
    BOOLEAN (*split)(PEPT_STATE, UINT64) = EptSplit2Mb;
    UINT64* (*get_pte)(PEPT_STATE, UINT64) = EptGetPte;
    VOID (*invalidate)(UINT64) = EptInvalidate;
    NTSTATUS (*write_pte)(PEPT_STATE, UINT64, UINT64) = EptWritePte;
    UINT64 (*read_pte)(PEPT_STATE, UINT64) = EptReadPte;
    VOID (*invalidate_single)(UINT64) = EptInvSingleContext;
    UINT64 (*get_eptp)(PEPT_STATE) = EptGetEptp;
    UINT64 (*get_max_gpa)(PEPT_STATE) = EptGetMaxGpa;
    BOOLEAN (*is_mapped)(PEPT_STATE, UINT64) = EptIsGpaMapped;

    UNREFERENCED_PARAMETER(build);
    UNREFERENCED_PARAMETER(destroy);
    UNREFERENCED_PARAMETER(split);
    UNREFERENCED_PARAMETER(get_pte);
    UNREFERENCED_PARAMETER(invalidate);
    UNREFERENCED_PARAMETER(write_pte);
    UNREFERENCED_PARAMETER(read_pte);
    UNREFERENCED_PARAMETER(invalidate_single);
    UNREFERENCED_PARAMETER(get_eptp);
    UNREFERENCED_PARAMETER(get_max_gpa);
    UNREFERENCED_PARAMETER(is_mapped);
}
