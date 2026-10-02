// ============================================================================
// hal/runtime_contract.c — compile-only HAL API contract.
// ============================================================================
#include <ntddk.h>
#include "hal/hal_runtime_api.h"

C_ASSERT(sizeof(PHV_HAL_OPS) == sizeof(PVOID));

VOID HvHalRuntimeContractReference(VOID)
{
    NTSTATUS (*start)(VOID) = HvHalStart;
    NTSTATUS (*stop)(VOID) = HvHalStop;
    NTSTATUS (*query)(PVOID, ULONG, PULONG) = HvHalQuery;

    UNREFERENCED_PARAMETER(start);
    UNREFERENCED_PARAMETER(stop);
    UNREFERENCED_PARAMETER(query);
}