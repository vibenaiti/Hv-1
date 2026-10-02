// ============================================================================
// core/ept_descriptor.c — EPT SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "ept/ept_runtime_api.h"

static NTSTATUS HvEptModuleStart(VOID)
{
    // EPT runtime is stateless; build happens on demand per VM.
    return STATUS_SUCCESS;
}

static VOID HvEptModuleStop(VOID)
{
    // No global state to clean up.
}

static NTSTATUS HvEptModuleQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    // Report capability: EPT API available.
    if (!buffer || bufferLength < sizeof(UINT32)) {
        if (returnedLength) *returnedLength = sizeof(UINT32);
        return STATUS_BUFFER_TOO_SMALL;
    }
    UINT32* out = (UINT32*)buffer;
    *out = 1;  // EPT capability present
    if (returnedLength) *returnedLength = sizeof(UINT32);
    return STATUS_SUCCESS;
}

static const PCSTR g_EptDependencies[] = {
    "HAL"
};

const HV_MODULE_DESCRIPTOR HvEptModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = ARRAYSIZE(g_EptDependencies),
    .Name = "EPT",
    .Dependencies = g_EptDependencies,
    .Start = HvEptModuleStart,
    .Stop = HvEptModuleStop,
    .Query = HvEptModuleQuery,
};