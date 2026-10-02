// ============================================================================
// core/npt_descriptor.c — NPT SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "npt/npt_runtime_api.h"

NTSTATUS NptModuleStart(VOID)
{
    // NPT is stateless; backend is selected by HAL at runtime.
    return STATUS_SUCCESS;
}

VOID NptModuleStop(VOID)
{
    // No global state to clean up.
}

NTSTATUS NptModuleQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(PEPT_STATE)) {
        if (returnedLength) *returnedLength = sizeof(PEPT_STATE);
        return STATUS_BUFFER_TOO_SMALL;
    }
    // Return opaque PEPT_STATE* built by NptBuildIdentity (not called here).
    *(PEPT_STATE*)buffer = (PEPT_STATE)0;
    if (returnedLength) *returnedLength = sizeof(PEPT_STATE);
    return STATUS_SUCCESS;
}

static PCSTR NptDeps[] = {
    "HAL",
    "SVM"
};

const HV_MODULE_DESCRIPTOR NptModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = 2,
    .Name = "NPT",
    .Dependencies = NptDeps,
    .Start = NptModuleStart,
    .Stop = NptModuleStop,
    .Query = NptModuleQuery,
};