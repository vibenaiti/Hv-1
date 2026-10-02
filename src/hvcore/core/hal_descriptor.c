// ============================================================================
// core/hal_descriptor.c — HAL SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "hal/hal_runtime_api.h"

static NTSTATUS HvHalModuleStart(VOID)
{
    return HvHalStart();
}

static VOID HvHalModuleStop(VOID)
{
    HvHalStop();
}

static NTSTATUS HvHalModuleQuery(
    _Inout_opt_ PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_opt_ PULONG ReturnedLength
    )
{
    return HvHalQuery(Buffer, BufferLength, ReturnedLength);
}

static const PCSTR HalDependencies[] = {
    "Lifecycle",
    "HardwareDiscovery"
};

const HV_MODULE_DESCRIPTOR HvHalModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = ARRAYSIZE(HalDependencies),
    .Name = "HAL",
    .Dependencies = HalDependencies,
    .Start = HvHalModuleStart,
    .Stop = HvHalModuleStop,
    .Query = HvHalModuleQuery
};