// ============================================================================
// vmx/runtime_contract.c — compile-only VT-x assembly ABI contract.
// ============================================================================
#include <ntddk.h>
#include "vmx/vmx_runtime_api.h"

C_ASSERT(sizeof(PVCPU) == sizeof(PVOID));

VOID HvVmxRuntimeContractReference(VOID)
{
    BOOLEAN (*launch)(VOID) = HvAsmLaunchGuest;
    BOOLEAN (*eject)(PVCPU) = HvAsmEject;
    VOID (*entry)(VOID) = HvAsmExitEntry;
    UINT64 (*lar)(UINT64) = HvAsmLar;
    UINT64 (*lsl)(UINT64) = HvAsmLsl;
    UINT16 (*str)(VOID) = HvAsmStr;
    UINT16 (*sldt)(VOID) = HvAsmSldt;
    UINT16 (*read_cs)(VOID) = HvAsmReadCs;
    UINT16 (*read_ss)(VOID) = HvAsmReadSs;
    UINT16 (*read_ds)(VOID) = HvAsmReadDs;
    UINT16 (*read_es)(VOID) = HvAsmReadEs;
    UINT16 (*read_fs)(VOID) = HvAsmReadFs;
    UINT16 (*read_gs)(VOID) = HvAsmReadGs;

    UNREFERENCED_PARAMETER(launch);
    UNREFERENCED_PARAMETER(eject);
    UNREFERENCED_PARAMETER(entry);
    UNREFERENCED_PARAMETER(lar);
    UNREFERENCED_PARAMETER(lsl);
    UNREFERENCED_PARAMETER(str);
    UNREFERENCED_PARAMETER(sldt);
    UNREFERENCED_PARAMETER(read_cs);
    UNREFERENCED_PARAMETER(read_ss);
    UNREFERENCED_PARAMETER(read_ds);
    UNREFERENCED_PARAMETER(read_es);
    UNREFERENCED_PARAMETER(read_fs);
    UNREFERENCED_PARAMETER(read_gs);
}