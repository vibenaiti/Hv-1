// ============================================================================
// core/svm_descriptor.c — SVM SafeLab module descriptor v1.
// ============================================================================
#include <ntddk.h>
#include "core/hv_module_api.h"
#include "svm/svm_runtime_api.h"

NTSTATUS SvmModuleStart(VOID)
{
    // SVM module is stateless; per-vCPU setup done by SVM backend.
    return STATUS_SUCCESS;
}

VOID SvmModuleStop(VOID)
{
    // No global state to clean up.
}

NTSTATUS SvmModuleQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(PVOID)) {
        if (returnedLength) *returnedLength = sizeof(PVOID);
        return STATUS_BUFFER_TOO_SMALL;
    }
    // Return opaque VMCB pointer (not allocated here; per-vCPU in backend).
    *(PVOID*)buffer = (PVOID)0;
    if (returnedLength) *returnedLength = sizeof(PVOID);
    return STATUS_SUCCESS;
}

static PCSTR SvmDeps[] = {
    "HAL",
    "NPT"
};

const HV_MODULE_DESCRIPTOR SvmModuleDescriptor = {
    .Size = sizeof(HV_MODULE_DESCRIPTOR),
    .Version = HV_MODULE_API_VERSION,
    .Flags = HV_MODULE_FLAG_READ_ONLY | HV_MODULE_FLAG_COMPILE_ONLY,
    .DependencyCount = 2,
    .Name = "SVM",
    .Dependencies = SvmDeps,
    .Start = SvmModuleStart,
    .Stop = SvmModuleStop,
    .Query = SvmModuleQuery,
};