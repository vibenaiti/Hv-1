// ============================================================================
// core_contract_probe.c — compile-time contract gate for VMX/SVM/EPT/NPT
//
// This translation unit performs no privileged instruction and is never loaded.
// It validates that the core headers can be consumed without the legacy module
// graph or user-mode SDK headers.
// ============================================================================
#include <ntddk.h>
#include "../hvcore/inc/core/hvcore_types.h"
#include "../hvcore/inc/abi/hvcore_base.h"
#include "../hvcore/inc/hardware/hv_hal.h"
#include "../hvcore/inc/hvdef.h"
#include "../hvcore/inc/hv_svm.h"
#include "../hvcore/inc/hv_vmx.h"
#include "../hvcore/inc/ept.h"
#include "../hvcore/inc/npt.h"

C_ASSERT(sizeof(GUEST_REGS) == 20 * sizeof(UINT64));
C_ASSERT(FIELD_OFFSET(VCPU, EjectRsp) == 0);
C_ASSERT(FIELD_OFFSET(VCPU, EjectRip) == sizeof(UINT64));
C_ASSERT(sizeof(SVM_SEGMENT) == 16);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control) == 0);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State) == 0x400);
C_ASSERT((GPA_4KB & (GPA_4KB - 1)) == 0);

static VOID
HvCoreContractProbe(VOID)
{
    HV_HAL_OPS* hal = (HV_HAL_OPS*)0;
    VMX_VCPU* vmx = (VMX_VCPU*)0;
    SVM_VMCB* svm = (SVM_VMCB*)0;
    EPT_STATE* ept = (EPT_STATE*)0;
    PEPT_STATE npt = (PEPT_STATE)0;

    UNREFERENCED_PARAMETER(hal);
    UNREFERENCED_PARAMETER(vmx);
    UNREFERENCED_PARAMETER(svm);
    UNREFERENCED_PARAMETER(ept);
    UNREFERENCED_PARAMETER(npt);
}
