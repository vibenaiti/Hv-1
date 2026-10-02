// ============================================================================
// core/lifecycle_descriptor.c — Lifecycle SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "lifecycle/lifecycle_runtime_api.h"

NTSTATUS LifecycleModuleStart(VOID)
{
    // Lifecycle module coordinates multi-backend start/stop.
    // Actual backend start is delegated to HAL/EPT/NPT/VMCS/SVM modules.
    return STATUS_SUCCESS;
}

VOID LifecycleModuleStop(VOID)
{
    // No global state to clean up.
}

NTSTATUS LifecycleModuleQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(ULONG)) {
        if (returnedLength) *returnedLength = sizeof(ULONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    // Return lifecycle state code.
    *(ULONG*)buffer = 0; // HV_STATE_UNINITIALIZED
    if (returnedLength) *returnedLength = sizeof(ULONG);
    return STATUS_SUCCESS;
}

static PCSTR LifecycleDeps[] = {
    "HAL",
    "EPT",
    "NPT",
    "VMCS",
    "SVM"
};

const HV_MODULE_DESCRIPTOR LifecycleModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = 5,
    .Name = "Lifecycle",
    .Dependencies = LifecycleDeps,
    .Start = LifecycleModuleStart,
    .Stop = LifecycleModuleStop,
    .Query = LifecycleModuleQuery,
};