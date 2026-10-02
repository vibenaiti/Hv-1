// ============================================================================
// svm/contract.c — compile-only SVM ABI contract gate.
//
// This translation unit intentionally does not enter SVM root mode, touch
// privileged MSRs, allocate VMCBs, or link the legacy svm.c implementation.
// It validates that the decomposed SVM/EPT/NPT interfaces and architectural
// layouts remain independently consumable by a kernel translation unit.
// ============================================================================
#include <ntddk.h>
#include "../inc/core/hvcore_types.h"
#include "../inc/abi/hvcore_base.h"
#include "../inc/hardware/hv_hal.h"
#include "../inc/hvdef.h"
#include "../inc/ept.h"
#include "../inc/npt.h"
#include "../inc/hv_svm.h"
#include "../inc/svm/svm_probe.h"

C_ASSERT(sizeof(SVM_CAPABILITY_STATE) == 16);

C_ASSERT(sizeof(SVM_VMCB) == PAGE_SIZE);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.ExitCode) == 0x70);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rip) == 0x578);
C_ASSERT(FIELD_OFFSET(SVM_VCPU, Npt) > FIELD_OFFSET(SVM_VCPU, HostSavePa));

VOID HvSvmContractReference(VOID)
{
    // Keep the public backend symbols type-checked without generating code
    // that could be mistaken for a runtime launch path.
    BOOLEAN (*launch)(PVCPU) = SvmAsmLaunchGuest;
    BOOLEAN (*eject)(PVCPU) = SvmAsmEject;
    PEPT_STATE (*build_npt)(VOID) = NptBuildIdentity;
    VOID (*destroy_npt)(PEPT_STATE) = NptDestroy;
    UNREFERENCED_PARAMETER(launch);
    UNREFERENCED_PARAMETER(eject);
    UNREFERENCED_PARAMETER(build_npt);
    UNREFERENCED_PARAMETER(destroy_npt);
}
