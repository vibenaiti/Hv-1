// ============================================================================
// lifecycle/runtime_contract.c — compile-only lifecycle API contract.
// ============================================================================
#include <ntddk.h>
#include "lifecycle/lifecycle_runtime_api.h"

C_ASSERT(sizeof(HV_STATE_CODE) == sizeof(ULONG));

VOID HvLifecycleRuntimeContractReference(VOID)
{
    NTSTATUS (*start)(VOID) = HvStart;
    NTSTATUS (*stop)(VOID) = HvStop;

    UNREFERENCED_PARAMETER(start);
    UNREFERENCED_PARAMETER(stop);
}
