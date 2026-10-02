// ============================================================================
// core/module_contract.c — compile-only static module ABI contract.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"

C_ASSERT(HV_MODULE_API_VERSION == 1u);
C_ASSERT(sizeof(PHV_MODULE_DESCRIPTOR) == sizeof(PVOID));

VOID HvModuleContractReference(VOID)
{
    PHV_MODULE_START start = (PHV_MODULE_START)0;
    PHV_MODULE_STOP stop = (PHV_MODULE_STOP)0;
    PHV_MODULE_QUERY query = (PHV_MODULE_QUERY)0;

    UNREFERENCED_PARAMETER(start);
    UNREFERENCED_PARAMETER(stop);
    UNREFERENCED_PARAMETER(query);
}
