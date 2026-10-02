// ============================================================================
// vmm_transparency.h — VMM Transparency Module
// CPUID/MSR/CR masking, FEATURE_CONTROL emulation, VBS/HVCI EPT bypass, VMCS Shadowing
// ============================================================================
#ifndef VMM_TRANSPARENCY_H
#define VMM_TRANSPARENCY_H

#include "core/hvcore_types.h"
#include "hvdef.h"

// ============================================================================
// VMM Transparency Constants
// ============================================================================
#define VMM_TRANSPARENCY_MAGIC    0x564D4D54  // 'VMMT'
#define VMM_TRANSPARENCY_VERSION  1

// ============================================================================
// VMM Transparency State
// ============================================================================
typedef struct _VMM_TRANSPARENCY_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    BOOLEAN VbsDetected;
    BOOLEAN HvciDetected;
    BOOLEAN HvciBypassActive;
    UINT32 CpuidMasksApplied;
    UINT32 MsrMasksApplied;
    UINT32 CrMasksApplied;
    UINT32 VmcsShadowEnabled;
    UINT64 CpuidMaskedCount;
    UINT64 MsrMaskedCount;
    UINT64 CrMaskedCount;
    UINT64 HvciViolationsBlocked;
    UINT64 HvciViolationsAllowed;
    UINT64 VmcsShadowSyncCount;
    UINT64 VmcsShadowSyncFailures;
} VMM_TRANSPARENCY_STATE, *PVMM_TRANSPARENCY_STATE;

// CPUID Leaf Masks (for VMM Transparency)
#define VMM_CPUID_LEAF_0_MAX          0x0000000D
#define VMM_CPUID_LEAF_1_ECX_MASK     0xFFFFFFFE  // Clear hypervisor bit
#define VMM_CPUID_LEAF_1_EDX_MASK     0xFFFFFFFF
#define VMM_CPUID_LEAF_7_EBX_MASK     0xFFFFFFFF
#define VMM_CPUID_LEAF_7_ECX_MASK     0xFFFFFFFF
#define VMM_CPUID_LEAF_7_EDX_MASK     0xFFFFFFFF

// CPUID 0x40000000+ (HV Interface) - zero out
#define VMM_CPUID_HV_INTERFACE_START  0x40000000
#define VMM_CPUID_HV_INTERFACE_END    0x400000FF

// MSR Masks for VMM Transparency
#define VMM_MSR_IA32_FEATURE_CONTROL  0x0000003A
#define VMM_MSR_IA32_VMX_BASIC        0x00000480
#define VMM_MSR_IA32_VMX_PINBASED_CTLS 0x00000481
#define VMM_MSR_IA32_VMX_PROCBASED_CTLS 0x00000482
#define VMM_MSR_IA32_VMX_EXIT_CTLS    0x00000483
#define VMM_MSR_IA32_VMX_ENTRY_CTLS   0x00000484
#define VMM_MSR_IA32_VMX_MISC         0x00000485

// ============================================================================
// VMM Transparency API
// ============================================================================
NTSTATUS VmmTransparencyGlobalInit(VOID);
VOID VmmTransparencyGlobalCleanup(VOID);
NTSTATUS VmmTransparencyVcpuInit(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state);
VOID VmmTransparencyVcpuCleanup(PVCPU vcpu);

BOOLEAN VmmHandleCpuid(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state);
BOOLEAN VmmHandleMsr(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state, BOOLEAN isWrite);
BOOLEAN VmmHandleCrAccess(PVCPU vcpu, PGUEST_REGS regs, PVMM_TRANSPARENCY_STATE state, BOOLEAN isWrite);
BOOLEAN VmmHandleVbsEptViolation(PVCPU vcpu, UINT64 gpa, UINT64 qual, PVMM_TRANSPARENCY_STATE state);
BOOLEAN VmmInitVmcsShadowing(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state);
VOID VmmSyncVmcs12ToVmcs02(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state);
VOID VmmSyncVmcs02ToVmcs12(PVCPU vcpu, PVMM_TRANSPARENCY_STATE state);
VOID VmmTransparencyCleanup(PVMM_TRANSPARENCY_STATE state);
VOID VmmTransparencyDumpState(PVMM_TRANSPARENCY_STATE state);

#endif // VMM_TRANSPARENCY_H