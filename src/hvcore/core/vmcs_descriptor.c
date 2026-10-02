// ============================================================================
// core/vmcs_descriptor.c — VMCS SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "hv_vmx.h"

NTSTATUS VmcsModuleStart(VOID)
{
    // VMCS module is stateless; per-vCPU setup done by VMX backend.
    return STATUS_SUCCESS;
}

VOID VmcsModuleStop(VOID)
{
    // No global state to clean up.
}

NTSTATUS VmcsModuleQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(PVOID)) {
        if (returnedLength) *returnedLength = sizeof(PVOID);
        return STATUS_BUFFER_TOO_SMALL;
    }
    // Return opaque VMCS pointer (not allocated here; per-vCPU in backend).
    *(PVOID*)buffer = (PVOID)0;
    if (returnedLength) *returnedLength = sizeof(PVOID);
    return STATUS_SUCCESS;
}

static PCSTR VmcsDeps[] = {
    "HAL",
    "EPT"
};

const HV_MODULE_DESCRIPTOR VmcsModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = 2,
    .Name = "VMCS",
    .Dependencies = VmcsDeps,
    .Start = VmcsModuleStart,
    .Stop = VmcsModuleStop,
    .Query = VmcsModuleQuery,
};