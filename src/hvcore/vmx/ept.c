// ============================================================================
// ept.c — EPT identity map 1:1 (2MB large), split 2MB->4KB, walk, INVEPT
// Invariantes (windows-hypervisor-dev):
//  - INVEPT single-context após QUALQUER escrita em entrada EPT.
//  - Registry PA->VA de todas as tabelas: walk seguro + teardown sem leak.
//  - Split: preencher a PT INTEIRA antes de publicar o PDE; idempotente.
//  - Mapa: RAM (MmGetPhysicalMemoryRanges) = WB; o resto = UC (MMIO seguro).
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "core/hvcore_types.h"
#include "hvdef.h"
#include "ept.h"

BOOLEAN HvAsmInvept(UINT64 type, PINVEPT_DESCRIPTOR descriptor);

#define EPT_ENTRIES 512
#define GPA_1GB     (1ULL << 30)
#define GPA_2MB     (2ULL * 1024 * 1024)
#define GPA_4KB     0x1000ULL

#define PML4_IDX(g) (((g) >> 39) & 0x1FF)
#define PDPT_IDX(g) (((g) >> 30) & 0x1FF)
#define PD_IDX(g)   (((g) >> 21) & 0x1FF)
#define PT_IDX(g)   (((g) >> 12) & 0x1FF)

// ---------------------------------------------------------------------------
// Registry PA->VA
// ---------------------------------------------------------------------------
static BOOLEAN EptRegister(PEPT_STATE ept, UINT64 pa, PVOID va)
{
    if (ept->RegistryCount >= ept->RegistryCap)
        return FALSE;
    ept->Registry[ept->RegistryCount].Pa = pa;
    ept->Registry[ept->RegistryCount].Va = va;
    ept->RegistryCount++;
    return TRUE;
}

// PA conhecido => VA. PA desconhecido => NULL (abortar, nunca ler físico
// arbitrário — entrada corrompida vira erro controlado).
static PVOID EptPaToVa(PEPT_STATE ept, UINT64 pa)
{
    for (ULONG i = 0; i < ept->RegistryCount; i++)
        if (ept->Registry[i].Pa == (pa & ~0xFFFULL))
            return ept->Registry[i].Va;
    return NULL;
}

static PVOID EptAllocTable(PEPT_STATE ept, UINT64* paOut)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_EPT);
    if (!va) return NULL;
    RtlZeroMemory(va, PAGE_SIZE);
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(va);
    if (!EptRegister(ept, pa.QuadPart, va)) {
        ExFreePoolWithTag(va, HV_TAG_EPT);
        return NULL;
    }
    *paOut = (UINT64)pa.QuadPart;
    return va;
}

// ---------------------------------------------------------------------------
// Atributo de memória: WB dentro das faixas RAM, UC fora (MMIO/holes)
// ---------------------------------------------------------------------------
static BOOLEAN EptLargePageIsEntirelyRam(PHYSICAL_MEMORY_RANGE* ranges,
                                         ULONG count, UINT64 gpa)
{
    for (ULONG i = 0; i < count; i++) {
        UINT64 base = (UINT64)ranges[i].BaseAddress.QuadPart;
        UINT64 end  = base + (UINT64)ranges[i].NumberOfBytes.QuadPart;
        // Nunca marque WB uma large page que cruza RAM/MMIO. A borda pode
        // ficar UC (mais lenta), mas não cria alias de cache perigoso.
        if (gpa >= base && gpa + GPA_2MB <= end)
            return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// EptBuildIdentity — mapa 1:1 até o topo da RAM física instalada
// ---------------------------------------------------------------------------
PEPT_STATE EptBuildIdentity(VOID)
{
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return NULL;

    ULONG rangeCount = 0;
    UINT64 maxGpa = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) {
        UINT64 end = (UINT64)ranges[rangeCount].BaseAddress.QuadPart +
                     (UINT64)ranges[rangeCount].NumberOfBytes.QuadPart;
        if (end > maxGpa) maxGpa = end;
        rangeCount++;
    }
    // Arredonda para 1GB e cobre ao menos 4GB (holes de MMIO abaixo de 4G
    // precisam existir no mapa como UC: APIC/HPET/legacy).
    maxGpa = (maxGpa + GPA_1GB - 1) & ~(GPA_1GB - 1);
    if (maxGpa < 4 * GPA_1GB) maxGpa = 4 * GPA_1GB;

    // MMIO acima do topo da RAM (BARs grandes, remap de firmware): estender
    // o mapa até a largura física da CPU (cap 1TB — tabelas ficam ~4MB).
    // GPA fora do mapa = EPT violation = bugcheck nosso; evitar por construção.
    {
        int cpuInfo[4] = {0};
        __cpuid(cpuInfo, 0x80000008);
        UINT32 physBits = (UINT32)cpuInfo[0] & 0xFF;
        UINT64 physTop  = 0;
        if (physBits >= 32 && physBits < 64) {
            UINT64 cap = (physBits >= 40) ? (1024ULL * GPA_1GB)   // 1 TB
                                          : (512ULL * GPA_1GB);   // 512 GB
            physTop = (1ULL << physBits);
            if (physTop > cap) physTop = cap;
            if (physTop > maxGpa) maxGpa = physTop;
        }
    }

    ULONG nPdpt = (ULONG)((maxGpa + (GPA_1GB * EPT_ENTRIES) - 1) / (GPA_1GB * EPT_ENTRIES));
    ULONG nPd   = (ULONG)(maxGpa / GPA_1GB);
    // Capacidade: PML4 + PDPTs + PDs + margem p/ PTs de split (Stage C).
    ULONG regCap = 1 + nPdpt + nPd + 64;

    PEPT_STATE ept = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ept), HV_TAG_EPT);
    if (!ept) { ExFreePool(ranges); return NULL; }
    RtlZeroMemory(ept, sizeof(*ept));
    ept->MaxGpa = maxGpa;

    ept->Registry = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                    regCap * sizeof(EPT_PAGE_REC), HV_TAG_EPT);
    if (!ept->Registry) {
        ExFreePoolWithTag(ept, HV_TAG_EPT);
        ExFreePool(ranges);
        return NULL;
    }
    ept->RegistryCap = regCap;

    UINT64 pml4Pa;
    ept->Pml4 = EptAllocTable(ept, &pml4Pa);
    if (!ept->Pml4) goto fail;
    ept->Pml4Pa = pml4Pa;
    UINT64* pml4 = (UINT64*)ept->Pml4;

    for (ULONG i4 = 0; i4 < nPdpt; i4++) {
        UINT64 pdptPa;
        UINT64* pdpt = EptAllocTable(ept, &pdptPa);
        if (!pdpt) goto fail;
        pml4[i4] = pdptPa | EPT_PRESENT;

        for (ULONG i3 = 0; i3 < EPT_ENTRIES; i3++) {
            UINT64 gbBase = ((UINT64)i4 * EPT_ENTRIES + i3) * GPA_1GB;
            if (gbBase >= maxGpa) break;

            // 1GB large NÃO é usado: identity via PD 2MB uniforme
            // (simplifica split e evita o caso PDPTE bit 7).
            UINT64 pdPa;
            UINT64* pd = EptAllocTable(ept, &pdPa);
            if (!pd) goto fail;
            pdpt[i3] = pdPa | EPT_PRESENT;

            for (ULONG i2 = 0; i2 < EPT_ENTRIES; i2++) {
                UINT64 gpa = gbBase + (UINT64)i2 * GPA_2MB;
                UINT64 mt = EptLargePageIsEntirelyRam(ranges, rangeCount, gpa)
                                ? EPT_MT_WB : EPT_MT_UC;
                pd[i2] = gpa | EPT_PRESENT | EPT_LARGE_PAGE | mt;
            }
        }
    }
    ExFreePool(ranges);
    return ept;

fail:
    EptDestroy(ept);
    ExFreePool(ranges);
    return NULL;
}

VOID EptDestroy(PEPT_STATE ept)
{
    if (!ept) return;
    if (ept->Registry) {
        // Tabela PML4 já está no registry; libera tudo que foi registrado.
        for (ULONG i = 0; i < ept->RegistryCount; i++)
            if (ept->Registry[i].Va)
                ExFreePoolWithTag(ept->Registry[i].Va, HV_TAG_EPT);
        ExFreePoolWithTag(ept->Registry, HV_TAG_EPT);
    }
    ExFreePoolWithTag(ept, HV_TAG_EPT);
}

// ---------------------------------------------------------------------------
// Split 2MB -> 4KB (idempotente). Preenche a PT INTEIRA antes de publicar.
// Só roda em PASSIVE (init/enable de região) — NUNCA em root mode.
// ---------------------------------------------------------------------------
BOOLEAN EptSplit2Mb(PEPT_STATE ept, UINT64 gpa)
{
    UINT64* pml4 = (UINT64*)ept->Pml4;
    if (PML4_IDX(gpa) >= EPT_ENTRIES || !(pml4[PML4_IDX(gpa)] & EPT_READ))
        return FALSE;
    UINT64* pdpt = EptPaToVa(ept, pml4[PML4_IDX(gpa)] & ~0xFFFULL);
    if (!pdpt || !(pdpt[PDPT_IDX(gpa)] & EPT_READ))
        return FALSE;
    if (pdpt[PDPT_IDX(gpa)] & EPT_LARGE_PAGE)
        return FALSE;                       // 1GB large: não geramos, aborta
    UINT64* pd = EptPaToVa(ept, pdpt[PDPT_IDX(gpa)] & ~0xFFFULL);
    if (!pd) return FALSE;

    UINT64* pde = &pd[PD_IDX(gpa)];
    if (!(*pde & EPT_LARGE_PAGE))
        return TRUE;                        // já splittado — idempotente

    UINT64 ptPa;
    UINT64* pt = EptAllocTable(ept, &ptPa);
    if (!pt) return FALSE;

    // Replica perms/memtype do large em 512 PTEs de 4KB.
    UINT64 pageBase = gpa & ~(GPA_2MB - 1);
    UINT64 perms    = *pde & EPT_PRESENT;
    UINT64 mt       = *pde & (7ULL << 3);
    for (ULONG i = 0; i < EPT_ENTRIES; i++)
        pt[i] = (pageBase + (UINT64)i * GPA_4KB) | perms | mt;

    // Publica PDE só depois da PT completa; INVEPT é dever do CALLER

    *pde = ptPa | perms;
    return TRUE;
}

// PTE 4KB de um GPA splittado; NULL se não split (ou fora do mapa).
UINT64* EptGetPte(PEPT_STATE ept, UINT64 gpa)
{
    UINT64* pml4 = (UINT64*)ept->Pml4;
    if (!(pml4[PML4_IDX(gpa)] & EPT_READ)) return NULL;
    UINT64* pdpt = EptPaToVa(ept, pml4[PML4_IDX(gpa)] & ~0xFFFULL);
    if (!pdpt || !(pdpt[PDPT_IDX(gpa)] & EPT_READ)) return NULL;
    UINT64* pd = EptPaToVa(ept, pdpt[PDPT_IDX(gpa)] & ~0xFFFULL);
    if (!pd) return NULL;
    UINT64 pde = pd[PD_IDX(gpa)];
    if (pde & EPT_LARGE_PAGE) return NULL;  // não splittado
    UINT64* pt = EptPaToVa(ept, pde & ~0xFFFULL);
    if (!pt) return NULL;
    return &pt[PT_IDX(gpa)];
}

// ---------------------------------------------------------------------------
// INVEPT — single-context obrigatório (gate em VmxIsSupported).
// ---------------------------------------------------------------------------
VOID EptInvalidate(UINT64 eptp)
{
    INVEPT_DESCRIPTOR desc = { eptp, 0 };
    BOOLEAN ok = HvAsmInvept(INVEPT_SINGLE_CONTEXT, &desc);
    if (!ok)
        KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0x45505449 /* EPTI */,
                     eptp, 0, 0);
}
