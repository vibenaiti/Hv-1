// ============================================================================
// hal.c — vendor detect + seleção de backend + utilidades compartilhadas.
// Binário único: os DOIS backends são compilados; quem decide é a CPU em
// runtime. Hardware sem backend aplicável => HvHalSelect retorna NULL =>
// HvStart falha controlado (STATUS_NOT_SUPPORTED), como já provado no
// fail-fast original.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hardware/hv_hal.h"

PHV_HAL_OPS g_Hal = NULL;

// ---------------------------------------------------------------------------
// Vendor via CPUID.0 (EBX/EDX/ECX = "GenuineIntel" | "AuthenticAMD")
// ---------------------------------------------------------------------------
UINT32 HvHalVendor(VOID)
{
    // CPUID.0: EBX/EDX/ECX (nessa ordem!) — "GenuineIntel" | "AuthenticAMD".
    // Hex explícito: multi-char literal é endianness-trap.
    int info[4] = {0};
    __cpuid(info, 0);
    UINT32 ebx = (UINT32)info[1], edx = (UINT32)info[3], ecx = (UINT32)info[2];
    if (ebx == 0x756E6547 && edx == 0x49656E69 && ecx == 0x6E74656C)
        return HV_VENDOR_INTEL;   // "Genu"+"ineI"+"ntel"
    if (ebx == 0x68747541 && edx == 0x69746E65 && ecx == 0x444D4163)
        return HV_VENDOR_AMD;     // "Auth"+"enti"+"cAMD"
    KdPrint(("HvCore: vendor desconhecido %08X %08X %08X\n", ebx, edx, ecx));
    return HV_VENDOR_UNKNOWN;
}

// ---------------------------------------------------------------------------
// Seleção: por vendor apenas. O probe de capacidade é responsabilidade de
// ops->IsSupported (chamado pelo HvStart) — cada backend sonda a SI próprio.
// No lab-safe, backends não são linkados => retorna NULL (sem root mode).
// ---------------------------------------------------------------------------
PHV_HAL_OPS HvHalSelect(VOID)
{
    // Lab-safe: backends não linkados. Build monolítico define g_VmxOps/g_SvmOps.
    return NULL;
}

// ---------------------------------------------------------------------------
// Página 4KB zeroed + PA (utilidade dos backends; alocação SEMPRE em PASSIVE)
// ---------------------------------------------------------------------------
PVOID HvHalAllocPage(UINT64* paOut, ULONG tag)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, tag);
    if (!va) return NULL;
    RtlZeroMemory(va, PAGE_SIZE);
    *paOut = (UINT64)MmGetPhysicalAddress(va).QuadPart;
    return va;
}

// ---------------------------------------------------------------------------
// HAL Runtime API (SafeLab extension) — definitions
// Lab-safe: HvHalStart valida vendor apenas; não requer backend linkado.
// ---------------------------------------------------------------------------
NTSTATUS HvHalStart(VOID)
{
    UINT32 vendor = HvHalVendor();
    if (vendor == HV_VENDOR_UNKNOWN) return STATUS_NOT_SUPPORTED;

    // Lab-safe: backends não linkados => reportar capability sem root mode
    return STATUS_SUCCESS;
}

VOID HvHalStop(VOID)
{
    // HAL is stateless; backend vCPU state is managed by lifecycle.
    g_Hal = NULL;
}

NTSTATUS HvHalQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(UINT32)) {
        if (returnedLength) *returnedLength = sizeof(UINT32);
        return STATUS_BUFFER_TOO_SMALL;
    }
    UINT32* out = (UINT32*)buffer;
    *out = HvHalVendor();
    if (returnedLength) *returnedLength = sizeof(UINT32);
    return STATUS_SUCCESS;
}
