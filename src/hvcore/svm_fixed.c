// ============================================================================
// svm.c — SVM backend for Phase C (minimal, SafeLab-only).
// Uses existing HAL interface + svm_arch.asm + npt.c via runtime API.
// Uses types from hv_svm.h (SVM_VCPU, PSVM_VMCB, etc.)
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hardware/hv_hal.h"
#include "hv_svm.h"
#include "svm/svm_runtime_api.h"
#include "npt/npt_runtime_api.h"
#include "ept.h"

#define HV_TAG_VMCB  'BMSH'
#define HV_TAG_HSAVE 'SMSH'
#define HV_TAG_SVM   'CVSH'

// SVM_DTR is local to svm.c - duplicate here for Phase C
#pragma pack(push, 1)
typedef struct _SVM_DTR {
    UINT16 Limit;
    UINT64 Base;
} SVM_DTR;
#pragma pack(pop)

// Assembly entry points (svm_arch.asm)
BOOLEAN SvmAsmLaunchGuest(PVCPU vcpu);
BOOLEAN SvmAsmEject(PVCPU vcpu);
VOID SvmAsmProbeGuest(VOID);
ULONG SvmDispatchExit(PGUEST_REGS regs, PVCPU vcpu);
UINT64 SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip);
BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu);
__declspec(noreturn) VOID SvmRestorePanic(PVCPU vcpu, UINT64 hostRflags);
BOOLEAN SvmShadowHandleNpf(PVCPU vcpu, UINT64 gpa, UINT64 errCode);

// VMCB helper functions (duplicated from svm.c for Phase C)
#define SVM_ATTR_CODE64_L          0x0200

static UINT16 SvmAttributes(UINT16 selector)
{
    if (!selector)
        return 0;

    UINT64 lar = SvmAsmLar(selector);
    return lar == ~0ULL ? 0 : (UINT16)SVM_LAR_TO_ATTR(lar);
}

static UINT32 SvmLimit(UINT16 selector)
{
    if (!selector)
        return 0;

    UINT64 limit = SvmAsmLsl(selector);
    return limit == ~0ULL ? 0 : (UINT32)limit;
}

static BOOLEAN SvmIsValidAttr(UINT16 attr)
{
    return attr != 0 && attr != 0xF0FF && (attr & 0x80) != 0;
}

static VOID SvmFillFlatSegment(PSVM_SEGMENT seg, UINT16 selector, BOOLEAN isStack)
{
    RtlZeroMemory(seg, sizeof(*seg));

    UINT16 attr = SvmAttributes(selector);
    if (isStack && !SvmIsValidAttr(attr)) {
        // Windows x64 commonly uses a null SS in long mode.  SVM still needs
        // a valid stack descriptor, so use the conventional kernel data
        // selector only when that descriptor is actually present and writable.
        UINT16 kernelData = SvmAttributes(0x18);
        if (SvmIsValidAttr(kernelData) &&
            (kernelData & 0x1A) == 0x12) {
            seg->Selector = 0x18;
            seg->Attributes = kernelData;
            seg->Limit = SvmLimit(0x18);
            seg->Base = 0;
        }
        return;
    }

    if (!SvmIsValidAttr(attr))
        return;

    seg->Selector = selector;
    seg->Attributes = attr;
    seg->Limit = SvmLimit(selector);
    seg->Base = 0;
}

// ---------------------------------------------------------------------------
// Capability probe (read-only, CPUID only) — for HAL.IsSupported
// ---------------------------------------------------------------------------
BOOLEAN SvmIsSupported(VOID)
{
    KdPrint(("HvCore/SVM: IsSupported called\n"));
    int info[4] = {0};
    __cpuidex(info, 0x80000000, 0);
    if ((UINT32)info[0] < 0x8000000A) {
        KdPrint(("HvCore/SVM: IsSupported maxExtended=0x%x < 0x8000000A\n", info[0]));
        return FALSE;
    }

    __cpuidex(info, 0x80000001, 0);
    if (!((UINT32)info[2] & (1U << 2))) {
        KdPrint(("HvCore/SVM: IsSupported SVM bit=0\n"));
        return FALSE;  // SVM bit
    }

    __cpuidex(info, 0x8000000A, 0);
    UINT32 svmFeatures = (UINT32)info[3];
    KdPrint(("HvCore/SVM: CPUID.8000000A revision=%u ASID=%u EDX=0x%08X\n",
             (UINT32)info[0], (UINT32)info[1], svmFeatures));
    if ((info[0] & 0xFF) == 0) {
        KdPrint(("HvCore/SVM: IsSupported revision=0\n"));
        return FALSE;           // revision
    }
    if ((UINT32)info[1] < 2) {
        KdPrint(("HvCore/SVM: IsSupported ASID count=%u < 2\n", info[1]));
        return FALSE;             // ASID count
    }
    if ((svmFeatures & (1U << 0)) == 0) {
        KdPrint(("HvCore/SVM: IsSupported NPT bit=0\n"));
        return FALSE;  // CPUID.8000000A EDX bit 0: nested paging
    }

    // Check VM_CR (MSR 0xC0010114) - SVMDIS bit means BIOS disabled SVM
    // VM_CR is an SVM MSR and can only be read when EFER.SVME=1
    UINT64 originalEfer = __readmsr(0xC0000080);
    __writemsr(0xC0000080, originalEfer | (1ULL << 12));
    UINT64 vmcr = __readmsr(0xC0010114);
    __writemsr(0xC0000080, originalEfer);
    KdPrint(("HvCore/SVM: IsSupported VM_CR=0x%llx\n", vmcr));
    if (vmcr & (1ULL << 4)) {
        KdPrint(("HvCore/SVM: IsSupported VM_CR.SVME_DISABLE=1\n"));
        return FALSE;  // VM_CR.SVME_DISABLE = 1 (bit 4)
    }

    KdPrint(("HvCore/SVM: IsSupported OK\n"));
    return TRUE;
}

// ---------------------------------------------------------------------------
// Profile-controlled MSRPM (PASSIVE/stopped-state construction only)
// ---------------------------------------------------------------------------
static LONG SvmMsrpmByteOffsetPhaseC(UINT32 msr)
{
    if (msr <= 0x1FFFU)
        return (LONG)(msr / 4U);
    if (msr >= 0xC0000000U && msr <= 0xC0001FFFU)
        return 0x800L + (LONG)((msr - 0xC0000000U) / 4U);
    if (msr >= 0xC0010000U && msr <= 0xC0011FFFU)
        return 0x1000L + (LONG)((msr - 0xC0010000U) / 4U);
    if (msr >= 0xC0020000U && msr <= 0xC0021FFFU)
        return 0x1800L + (LONG)((msr - 0xC0020000U) / 4U);
    return -1;
}

// Set/clear read/write intercept bits for a given MSR in the MSRPM bitmap
// Returns TRUE on success, FALSE if MSR not in supported range
BOOLEAN SvmSetMsrIntercept(
    _Inout_ PUCHAR bitmap,
    _In_ UINT32 msr,
    _In_ BOOLEAN interceptRead,
    _In_ BOOLEAN interceptWrite)
{
    LONG byteOff = SvmMsrpmByteOffsetPhaseC(msr);
    if (byteOff < 0)
        return FALSE;
    UINT32 bit = (msr % 4U) * 2U;  // bit 0 = read, bit 1 = write
    if (interceptRead)
        bitmap[byteOff] |= (UCHAR)(1U << bit);
    else
        bitmap[byteOff] &= (UCHAR)~(1U << bit);
    if (interceptWrite)
        bitmap[byteOff] |= (UCHAR)(1U << (bit + 1));
    else
        bitmap[byteOff] &= (UCHAR)~(1U << (bit + 1));
    return TRUE;
}

static BOOLEAN SvmProfileAllowsNativeMsrRead(
    _In_ const HVLAB_CONFIG_PROFILE* profile,
    _In_ UINT32 msr)
{
    if (!profile ||
        (profile->Mode != HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH &&
         profile->Mode != HVLAB_CONFIG_MODE_STRICT_NATIVE))
        return FALSE;
    for (ULONG i = 0; i < profile->MsrRuleCount; i++) {
        const HVLAB_MSR_RULE* rule = &profile->MsrRules[i];
        if (rule->Msr == msr &&
            rule->ReadAction == HVLAB_PROFILE_MSR_READ_NATIVE &&
            rule->WriteAction == HVLAB_PROFILE_MSR_WRITE_REJECT)
            return TRUE;
    }
    return FALSE;
}

VOID SvmBuildMsrpm(
    _Out_writes_bytes_(0x4000) PVOID msrpm,
    _In_ const HVLAB_CONFIG_PROFILE* profile)
{
    PUCHAR bitmap = (PUCHAR)msrpm;
    RtlZeroMemory(bitmap, 0x4000);

    if (!profile)
        return;

    // Required MSRs that must be intercepted (same as VMX kRequiredMsrs)
    static const UINT32 kRequiredMsrs[] = {
        0x00000010, 0x0000001B, 0x0000003A, 0x00000048, 0x00000049,
        0x000001A0, 0x000001D9, 0x00000277,
        0xC0000080, 0xC0000100, 0xC0000101, 0xC0000102,
        0xC0000103, 0xC0000104,
    };

    for (ULONG i = 0; i < ARRAYSIZE(kRequiredMsrs); i++) {
        SvmSetMsrIntercept(bitmap, kRequiredMsrs[i], TRUE, TRUE);
    }

    // Profile-controlled intercepts
    for (ULONG i = 0; i < profile->MsrRuleCount; i++) {
        const HVLAB_MSR_RULE* rule = &profile->MsrRules[i];
        if (rule->ReadAction == HVLAB_PROFILE_MSR_READ_INTERCEPT) {
            SvmSetMsrIntercept(bitmap, rule->Msr, TRUE, FALSE);
        }
        if (rule->WriteAction == HVLAB_PROFILE_MSR_WRITE_INTERCEPT) {
            SvmSetMsrIntercept(bitmap, rule->Msr, FALSE, TRUE);
        }
    }
}

// ---------------------------------------------------------------------------
// VcpuAlloc / VcpuFree
// ---------------------------------------------------------------------------
NTSTATUS SvmVcpuAlloc(PVCPU vcpu)
{
    // Allocate VMCB
    PSVM_VCPU svm = (PSVM_VCPU)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(SVM_VCPU), HV_TAG_VMCB);
    if (!svm) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(svm, sizeof(SVM_VCPU));

    // VMCB physical address
    svm->VmcbPa = MmGetPhysicalAddress(&svm->Vmcb).QuadPart;

    // Allocate HSAVE page
    svm->HsaveVa = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_HSAVE);
    if (!svm->HsaveVa) {
        ExFreePoolWithTag(svm, HV_TAG_VMCB);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(svm->HsaveVa, PAGE_SIZE);
    svm->HsavePa = MmGetPhysicalAddress(svm->HsaveVa).QuadPart;

    // MSRPM: 16KB (2 pages) - allocate contiguous
    svm->MsrpmVa = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x4000, HV_TAG_SVM);
    if (!svm->MsrpmVa) {
        ExFreePoolWithTag(svm->HsaveVa, HV_TAG_HSAVE);
        ExFreePoolWithTag(svm, HV_TAG_VMCB);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(svm->MsrpmVa, 0x4000);
    svm->MsrpmPa = MmGetPhysicalAddress(svm->MsrpmVa).QuadPart;

    // NPT Shadow per-vCPU state
    svm->NptShadow = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(NPT_SHADOW_VCPU_STATE), HV_TAG_SVM);
    if (!svm->NptShadow) {
        ExFreePoolWithTag(svm->MsrpmVa, HV_TAG_SVM);
        ExFreePoolWithTag(svm->HsaveVa, HV_TAG_HSAVE);
        ExFreePoolWithTag(svm, HV_TAG_VMCB);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(svm->NptShadow, sizeof(NPT_SHADOW_VCPU_STATE));

    vcpu->BackendPrivate = svm;
    return STATUS_SUCCESS;
}

VOID SvmVcpuFree(PVCPU vcpu)
{
    PSVM_VCPU svm = SVM_PRIV(vcpu);
    if (!svm) return;

    if (svm->NptShadow) ExFreePoolWithTag(svm->NptShadow, HV_TAG_SVM);
    if (svm->MsrpmVa) ExFreePoolWithTag(svm->MsrpmVa, HV_TAG_SVM);
    if (svm->HsaveVa) ExFreePoolWithTag(svm->HsaveVa, HV_TAG_HSAVE);
    if (svm) ExFreePoolWithTag(svm, HV_TAG_VMCB);

    vcpu->BackendPrivate = NULL;
}

// ---------------------------------------------------------------------------
// RootEnter / Launch / Eject / RootLeave
// ---------------------------------------------------------------------------
UINT32 SvmRootEnter(PVCPU vcpu)
{
    PSVM_VCPU svm = SVM_PRIV(vcpu);
    if (!svm) return 1;

    // Enable SVM (EFER.SVME)
    UINT64 efer = __readmsr(0xC0000080);
    efer |= (1ULL << 12);  // EFER.SVME
    __writemsr(0xC0000080, efer);
    svm->OriginalEfer = efer;

    // Load HSAVE PA
    __writemsr(0xC0010117, svm->HsavePa);  // MSR_AMD_VM_HSAVE_PA

    // Load VMCB PA
    __writemsr(0xC0010116, svm->VmcbPa);  // MSR_AMD_VMCB

    return 0;
}

UINT32 SvmLaunch(PVCPU vcpu)
{
    PSVM_VCPU svm = SVM_PRIV(vcpu);
    if (!svm) return 2;

    // Prepare VMCB for guest entry
    if (!SvmPrepareLaunch(vcpu, 0, 0)) {
        return 3;
    }

    // VMRUN
    BOOLEAN ok = SvmAsmLaunchGuest(vcpu);
    return ok ? 0 : 4;
}

VOID SvmEject(PVCPU vcpu)
{
    PSVM_VCPU svm = SVM_PRIV(vcpu);
    if (!svm) return;
    SvmAsmEject(vcpu);
}

VOID SvmRootLeave(PVCPU vcpu)
{
    PSVM_VCPU svm = SVM_PRIV(vcpu);
    if (!svm) return;

    // Disable SVM
    __writemsr(0xC0000080, svm->OriginalEfer);
}

// ---------------------------------------------------------------------------
// Exit handling (B3 policy)
// ---------------------------------------------------------------------------
VOID SvmTranslateExit(PVCPU vcpu, PGUEST_REGS regs, PHV_EXIT_CONTEXT ctx)
{
    KdPrint(("HvCore/SVM: TranslateExit not implemented for Phase C\n"));
    ctx->Kind = HvExitUnknown;
}

VOID SvmAdvanceGuestRip(PVCPU vcpu, PGUEST_REGS regs)
{
    regs->Rip += 2;  // Default: 2 bytes for VMCALL
}

// ---------------------------------------------------------------------------
// Nested paging (NPT)
// ---------------------------------------------------------------------------
PVOID SvmNpBuildIdentity(VOID)
{
    return NptBuildIdentity();
}

VOID SvmNpDestroy(PVOID np)
{
    NptDestroy(np);
}

VOID SvmNpInvalidate(PVCPU vcpu)
{
    NptInvalidate(vcpu);
}

// ---------------------------------------------------------------------------
// HAL vtable
// ---------------------------------------------------------------------------
HV_HAL_OPS g_SvmOps = {
    .IsSupported = SvmIsSupported,
    .VcpuAlloc = SvmVcpuAlloc,
    .VcpuFree = SvmVcpuFree,
    .RootEnter = SvmRootEnter,
    .Launch = SvmLaunch,
    .Eject = SvmEject,
    .RootLeave = SvmRootLeave,
    .TranslateExit = SvmTranslateExit,
    .AdvanceGuestRip = SvmAdvanceGuestRip,
    .NpBuildIdentity = SvmNpBuildIdentity,
    .NpDestroy = SvmNpDestroy,
    .NpInvalidate = SvmNpInvalidate,
    .GetEptState = NULL,
};