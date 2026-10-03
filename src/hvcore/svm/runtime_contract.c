// ============================================================================
// svm/runtime_contract.c — compile-only runtime boundary contract.
//
// This unit verifies that runtime consumers can include the narrow API without
// importing the full VMCB layout or the monolithic backend header.
// ============================================================================
#include <ntddk.h>
#include "svm/svm_runtime_api.h"

C_ASSERT(sizeof(PVCPU) == sizeof(PVOID));
C_ASSERT(sizeof(PGUEST_REGS) == sizeof(PVOID));

VOID HvSvmRuntimeContractReference(VOID)
{
    BOOLEAN (*launch)(PVCPU) = SvmAsmLaunchGuest;
    BOOLEAN (*eject)(PVCPU) = SvmAsmEject;
    ULONG (*dispatch)(PGUEST_REGS, PVCPU) = HvSvmDispatchExitFast;
    UINT64 (*prepare)(PVCPU, UINT64, UINT64) = SvmPrepareLaunch;
    BOOLEAN (*native_return)(PVCPU) = SvmPrepareNativeReturn;
    BOOLEAN (*np)(PVCPU, UINT64, UINT64) = SvmShadowHandleNpf;

    UNREFERENCED_PARAMETER(launch);
    UNREFERENCED_PARAMETER(eject);
    UNREFERENCED_PARAMETER(dispatch);
    UNREFERENCED_PARAMETER(prepare);
    UNREFERENCED_PARAMETER(native_return);
    UNREFERENCED_PARAMETER(np);
}
