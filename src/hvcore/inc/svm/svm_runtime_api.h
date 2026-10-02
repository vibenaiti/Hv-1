// ============================================================================
// svm_runtime_api.h — narrow SVM runtime boundary.
//
// Consumers that need only backend entry points include this header instead of
// pulling the full VMCB layout. The implementation remains behind the backend
// boundary and is not part of the lab-safe driver.
// ============================================================================
#pragma once

#include "../core/hvcore_types.h"
#include "../abi/hvcore_base.h"

BOOLEAN SvmAsmLaunchGuest(PVCPU vcpu);
BOOLEAN SvmAsmEject(PVCPU vcpu);
VOID    SvmAsmHypercallFlush(VOID);
VOID    SvmAsmVmSave(UINT64 vmcbPa);
VOID    SvmAsmVmLoad(UINT64 vmcbPa);
VOID    SvmAsmStgi(VOID);
VOID    SvmAsmProbeGuest(VOID);

ULONG   HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu);
ULONG   HvSvmDispatchExitFailure(PGUEST_REGS regs, PVCPU vcpu);
UINT64  SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip);
BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu);

BOOLEAN SvmShadowHandleNpf(PVCPU vcpu, UINT64 gpa, UINT64 info1);
BOOLEAN SvmShadowHandleDb(PVCPU vcpu);
BOOLEAN SvmMmioHandleNpf(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 info1);
BOOLEAN SvmShadowHandleMsr(PVCPU vcpu, PGUEST_REGS regs);
VOID    SvmShadowArmSelfProtectMsrpm(PVOID msrpm);
BOOLEAN SvmShadowApplyCpuidRules(PVCPU vcpu, UINT32 leaf, UINT32 subleaf,
                                 UINT32 info[4]);
VOID    SvmShadowSetCpuidIntercept(BOOLEAN on);

VOID    HvP3Check(PHV_P3_CHECK r);

UINT64  SvmAsmLar(UINT64 selector);
UINT64  SvmAsmLsl(UINT64 selector);
UINT16  SvmAsmReadCs(VOID);
UINT16  SvmAsmReadSs(VOID);
UINT16  SvmAsmReadDs(VOID);
UINT16  SvmAsmReadEs(VOID);
