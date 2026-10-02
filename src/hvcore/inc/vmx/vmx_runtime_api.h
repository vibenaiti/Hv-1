// ============================================================================
// vmx_runtime_api.h — narrow VT-x runtime boundary.
//
// Consumers can validate the assembly ABI without importing VMCS/EPT state.
// ============================================================================
#pragma once

#include "../core/hvcore_types.h"

BOOLEAN HvAsmLaunchGuest(VOID);
BOOLEAN HvAsmEject(PVCPU vcpu);
VOID    HvAsmExitEntry(VOID);
UINT64  HvAsmLar(UINT64 selector);
UINT64  HvAsmLsl(UINT64 selector);
UINT16  HvAsmStr(VOID);
UINT16  HvAsmSldt(VOID);
UINT16  HvAsmReadCs(VOID);
UINT16  HvAsmReadSs(VOID);
UINT16  HvAsmReadDs(VOID);
UINT16  HvAsmReadEs(VOID);
UINT16  HvAsmReadFs(VOID);
UINT16  HvAsmReadGs(VOID);