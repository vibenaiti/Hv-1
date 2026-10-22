// ============================================================================
// hardware_identity.c — Hardware Identity Engine (clean rewrite)
//
// Focus: profile management + SMBIOS spoofing integration.
// EDID, PCI, network, CPUID/MSR are stubs for future phases.
// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include "hardware_identity.h"
#include "smbios.h"

#if defined(PCI_SPOOF_ENABLE)
#include "pci_spoof.h"
#endif

// Forward declarations for phase 3B/3C intercept lifecycle helpers.
static NTSTATUS PciInstallIntercept(VOID);
static VOID     PciRemoveIntercept(VOID);
static NTSTATUS PciOnProfileLoad(PHIC_HARDWARE_PROFILE profile);

// Cross-driver configuration surface consumed by the MacSpoof NDIS LWF.
#define HIC_MAC_REGISTRY_PATH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCore_v2\\Parameters\\NetworkSpoof"

typedef struct _HIC_OUI_ENTRY {
    const UINT8 Oui[3];
    const CHAR* VendorName;
} HIC_OUI_ENTRY, *PHIC_OUI_ENTRY;

static const HIC_OUI_ENTRY g_HicOuiTable[HIC_MAX_PROFILES] = {
    { { 0x00, 0xE0, 0x4C }, "Realtek Semiconductor Corp." }, // LEGACY_2010
    { { 0x00, 0x1B, 0x21 }, "Intel Corporate" },             // MIDRANGE_2015
    { { 0x00, 0x1B, 0x21 }, "Intel Corporate" },             // HIGH_END_2018
    { { 0x00, 0x1B, 0x21 }, "Intel Corporate" },             // MODERN_HIGH_END_2022
    { { 0x00, 0x1B, 0x21 }, "Intel Corporate" },             // WORKSTATION_2020
    { { 0x00, 0x1B, 0x21 }, "Intel Corporate" },             // LAPTOP_2021
};

// Cross-driver configuration surface consumed by the DiskSpoof storage filter.
#define HIC_DISK_REGISTRY_PATH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCore_v2\\Parameters\\DiskSpoof"

// Deterministic disk serial strings per era (ATA / SCSI inquiry compatible).
static const CHAR* g_HicDiskSerialTable[HIC_MAX_PROFILES] = {
    "WD-WCAV51692625",     // LEGACY_2010: Western Digital mechanical
    "S1D6NS0F202988Z",     // MIDRANGE_2015: Samsung SSD 850 EVO
    "S3ESNX0K403035N",     // HIGH_END_2018: Samsung SSD 970 EVO
    "S61PNF0T504148R",     // MODERN_HIGH_END_2022: Samsung 980 Pro
    "S5G2NJ0W700204M",     // WORKSTATION_2020: Samsung 980 Pro workstation lot
    "S5J2NX0T110374B",     // LAPTOP_2021: WD SN850 OEM
};

HIC_GLOBAL_STATE g_HicState = { 0 };

// -----------------------------------------------------------------------------
// Built-in profile population helpers
// -----------------------------------------------------------------------------
static VOID HicPopulateCpuLegacy(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "Intel(R) Core(TM) i5-650 CPU @ 3.20GHz");
    RtlStringCchCopyA(cpu->VendorString, 12, "GenuineIntel");
    cpu->Family = 6; cpu->Model = 37; cpu->Stepping = 5;
    cpu->LogicalProcessors = 4;
    cpu->TscFrequencyHz = 3200000000ULL;
    cpu->BaseFrequencyMHz = 3200;
}

static VOID HicPopulateCpuMidrange(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "Intel(R) Core(TM) i5-6600K CPU @ 3.50GHz");
    RtlStringCchCopyA(cpu->VendorString, 12, "GenuineIntel");
    cpu->Family = 6; cpu->Model = 94; cpu->Stepping = 3;
    cpu->LogicalProcessors = 4;
    cpu->TscFrequencyHz = 3500000000ULL;
    cpu->BaseFrequencyMHz = 3500;
}

static VOID HicPopulateCpuHighEnd(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "Intel(R) Core(TM) i7-8700K CPU @ 3.70GHz");
    RtlStringCchCopyA(cpu->VendorString, 12, "GenuineIntel");
    cpu->Family = 6; cpu->Model = 158; cpu->Stepping = 10;
    cpu->LogicalProcessors = 12;
    cpu->TscFrequencyHz = 3700000000ULL;
    cpu->BaseFrequencyMHz = 3700;
}

static VOID HicPopulateCpuModern(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "Intel(R) Core(TM) i9-12900K CPU @ 3.20GHz");
    RtlStringCchCopyA(cpu->VendorString, 12, "GenuineIntel");
    cpu->Family = 6; cpu->Model = 151; cpu->Stepping = 1;
    cpu->LogicalProcessors = 24;
    cpu->TscFrequencyHz = 3200000000ULL;
    cpu->BaseFrequencyMHz = 3200;
}

static VOID HicPopulateCpuWorkstation(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "AMD Ryzen Threadripper 3970X 32-Core Processor");
    RtlStringCchCopyA(cpu->VendorString, 12, "AuthenticAMD");
    cpu->Family = 23; cpu->Model = 49; cpu->Stepping = 0;
    cpu->LogicalProcessors = 64;
    cpu->TscFrequencyHz = 3700000000ULL;
    cpu->BaseFrequencyMHz = 3700;
}

static VOID HicPopulateCpuLaptop(PHIC_CPU_PROFILE cpu)
{
    RtlStringCchCopyA(cpu->BrandString, 48, "AMD Ryzen 7 5800H with Radeon Graphics");
    RtlStringCchCopyA(cpu->VendorString, 12, "AuthenticAMD");
    cpu->Family = 23; cpu->Model = 96; cpu->Stepping = 0;
    cpu->LogicalProcessors = 16;
    cpu->TscFrequencyHz = 3200000000ULL;
    cpu->BaseFrequencyMHz = 3200;
}

static VOID HicPopulateByEra(HIC_HARDWARE_ERA era, PHIC_HARDWARE_PROFILE p)
{
    RtlZeroMemory(p, sizeof(HIC_HARDWARE_PROFILE));
    p->Era = era;
    p->ProfileVersion = 1;
    p->IsCoherent = TRUE;

    switch (era) {
    case HIC_ERA_LEGACY_2010:
        RtlStringCchCopyA(p->ProfileName, 64, "Legacy 2010");
        RtlStringCchCopyA(p->Description, 256, "Core i5-650 / GTX 460 / 1080p60");
        HicPopulateCpuLegacy(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce GTX 460");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x0E22;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "GNC");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "G2460");
        p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
        break;
    case HIC_ERA_MIDRANGE_2015:
        RtlStringCchCopyA(p->ProfileName, 64, "Midrange 2015");
        RtlStringCchCopyA(p->Description, 256, "Core i5-6600K / GTX 970 / 1080p144");
        HicPopulateCpuMidrange(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce GTX 970");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x13C2;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "ACR");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "XB271HU");
        p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
        break;
    case HIC_ERA_HIGH_END_2018:
        RtlStringCchCopyA(p->ProfileName, 64, "High-End 2018");
        RtlStringCchCopyA(p->Description, 256, "Core i7-8700K / RTX 2080 / 1440p144");
        HicPopulateCpuHighEnd(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 2080");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x1E82;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "DEL");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "S2721DGF");
        p->Monitor.HActive = 2560; p->Monitor.VActive = 1440;
        break;
    case HIC_ERA_MODERN_HIGH_END_2022:
        RtlStringCchCopyA(p->ProfileName, 64, "Modern High-End 2022");
        RtlStringCchCopyA(p->Description, 256, "Core i9-12900K / RTX 3080 / 4K144");
        HicPopulateCpuModern(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 3080");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x2206;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "SAM");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "G70NC");
        p->Monitor.HActive = 3840; p->Monitor.VActive = 2160;
        break;
    case HIC_ERA_WORKSTATION_2020:
        RtlStringCchCopyA(p->ProfileName, 64, "Workstation 2020");
        RtlStringCchCopyA(p->Description, 256, "Threadripper 3970X / RTX A6000 / 4K60");
        HicPopulateCpuWorkstation(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA RTX A6000");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x2230;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "EIZ");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "CG319X");
        p->Monitor.HActive = 3840; p->Monitor.VActive = 2160;
        break;
    case HIC_ERA_LAPTOP_2021:
        RtlStringCchCopyA(p->ProfileName, 64, "Laptop 2021");
        RtlStringCchCopyA(p->Description, 256, "Ryzen 7 5800H / RTX 3070M / 1080p165");
        HicPopulateCpuLaptop(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 3070 Laptop GPU");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x249D;
        RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "BOE");
        RtlStringCchCopyA(p->Monitor.ProductCode, 16, "NV156QUM-N44");
        p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
        break;
    default:
        RtlStringCchCopyA(p->ProfileName, 64, "Custom");
        RtlStringCchCopyA(p->Description, 256, "User-defined profile");
        HicPopulateCpuModern(&p->Cpu);
        RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 3080");
        p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x2206;
        break;
    }

    // SMBIOS fields tied to era/profile
    switch (era) {
    case HIC_ERA_LEGACY_2010:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "Gigabyte Technology Co., Ltd.");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "GA-EP45-UD3R");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "Gigabyte Technology Co., Ltd.");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "GA-EP45-UD3R");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "Chassis Manufacturer");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "3");
        break;
    case HIC_ERA_MIDRANGE_2015:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "ASUSTeK COMPUTER INC.");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "Z97-A");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.XX");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "ASUSTeK COMPUTER INC.");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "Z97-A");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "Default Chassis");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "3");
        break;
    case HIC_ERA_HIGH_END_2018:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "Micro-Star International Co., Ltd.");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "MS-7B17");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "Micro-Star International Co., Ltd.");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "MPG Z390 GAMING PRO CARBON (MS-7B17)");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "MSI Chassis");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "3");
        break;
    case HIC_ERA_MODERN_HIGH_END_2022:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "ASUSTeK COMPUTER INC.");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "ROG STRIX Z690-E GAMING WIFI");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "ASUSTeK COMPUTER INC.");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "ROG STRIX Z690-E GAMING WIFI");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "ASUS Chassis");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "3");
        break;
    case HIC_ERA_WORKSTATION_2020:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "Dell Inc.");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "Precision 5820 Tower");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "Dell Inc.");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "0K3YCH");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "Dell Inc.");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "17");
        break;
    case HIC_ERA_LAPTOP_2021:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "LENOVO");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "20X1S0SK0F");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "ThinkPad P1 Gen 4");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "LENOVO");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "20X1S0SK0F");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "LENOVO");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "10");
        break;
    default:
        RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "System Manufacturer");
        RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "System Product Name");
        RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
        RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "Board Manufacturer");
        RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "Board Product");
        RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "Chassis Manufacturer");
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "3");
        break;
    }

    // Deterministic placeholder UUID (16 bytes) derived from era
    for (UINT32 i = 0; i < 16; i++) {
        p->SmbiosUuid[i] = (UINT8)(era + i * 7);
    }

    // Deterministic network MAC/OUI tied to the era so that the HIC profile
    // is the single source of truth for the MAC spoof.  The unicast bit is
    // preserved because every OUI in the table starts with a zero least-
    // significant bit in the first octet.
    {
        UINT32 idx = (era < HIC_MAX_PROFILES) ? era : 0;
        const HIC_OUI_ENTRY* oui = &g_HicOuiTable[idx];
        p->Network.MacAddress[0] = oui->Oui[0];
        p->Network.MacAddress[1] = oui->Oui[1];
        p->Network.MacAddress[2] = oui->Oui[2];
        p->Network.MacAddress[3] = (UINT8)(0x3C + (era * 0x11));
        p->Network.MacAddress[4] = (UINT8)(0x4D + (era * 0x07));
        p->Network.MacAddress[5] = (UINT8)(0x5E + (era * 0x03));
        RtlStringCchPrintfA(p->Network.OuiString, 8, "%02X:%02X:%02X",
                            oui->Oui[0], oui->Oui[1], oui->Oui[2]);
        RtlStringCchCopyA(p->Network.VendorName, 64, oui->VendorName);
    }
    p->Network.Mtu = 1500;
    p->Network.TcpMss = 1460;
    p->Network.TcpWindowSize = 65535;
}

// -----------------------------------------------------------------------------
// Lifecycle
// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------
// MSR identity rules derived from the active HIC era.
// Only full-replace rules are emitted; partial rules are skipped because the
// SVM VMEXIT hot path currently does not read native MSRs (avoids #GP).
// -----------------------------------------------------------------------------
VOID HicGetMsrRulesForEra(
    _In_ HIC_HARDWARE_ERA era,
    _Out_writes_(HVLAB_IDENTITY_MAX_MSR_RULES) HVLAB_IDENTITY_MSR_RULE* rules,
    _Out_ PULONG ruleCount)
{
    HVLAB_IDENTITY_MSR_RULE rule;

    RtlZeroMemory(rules,
                  HVLAB_IDENTITY_MAX_MSR_RULES * sizeof(rules[0]));
    *ruleCount = 0;

    // IA32_TSC_AUX (0xC0000103) — per-core/auxiliary value.  Spoof to a
    // deterministic constant derived from the era so all CPUs tell the same
    // story without touching the physical MSR.
    RtlZeroMemory(&rule, sizeof(rule));
    rule.Msr = 0xC0000103U;
    rule.Flags = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                 HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
    rule.ReadMask = ~0ULL;
    rule.ReadReplace = 0xA5A50000ULL | (UINT64)(era + 1);
    rule.WriteMask = ~0ULL;
    rule.WriteReplace = rule.ReadReplace;
    rules[0] = rule;
    *ruleCount = 1;

#if defined(MO_MSR_STEALTH_ENABLE)
    // Regras full-replace para MSRs rastreados por anti-cheats (Tencent ACE,
    // Vanguard). Ativas apenas quando MO_MSR_STEALTH_ENABLE for definido, pois
    // spoofar MSRs de energia/performance pode afetar gerenciamento termico do
    // host e nao foi testado na bancada ainda.
    {
        HVLAB_IDENTITY_MSR_RULE stealth;

        // MSR_SMI_COUNT (0x34) — contador de SMI. Retornar zero mascara a
        // existencia de atividade SMI na maquina.
        RtlZeroMemory(&stealth, sizeof(stealth));
        stealth.Msr = 0x34U;
        stealth.Flags = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                        HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
        stealth.ReadMask = ~0ULL;
        stealth.ReadReplace = 0ULL;
        stealth.WriteMask = ~0ULL;
        stealth.WriteReplace = 0ULL;
        rules[*ruleCount] = stealth;
        (*ruleCount)++;

        // IA32_APERF (0xE8) — contador de performance. Valor fixo derivado do
        // TSC para evitar deteccao por consistencia.
        RtlZeroMemory(&stealth, sizeof(stealth));
        stealth.Msr = 0xE8U;
        stealth.Flags = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                        HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
        stealth.ReadMask = ~0ULL;
        stealth.ReadReplace = 0x100000000ULL;
        stealth.WriteMask = ~0ULL;
        stealth.WriteReplace = 0x100000000ULL;
        rules[*ruleCount] = stealth;
        (*ruleCount)++;

        // IA32_MISC_ENABLE (0x1A0) — bits de feature expostos. Valor generico
        // que nao revela diferencas entre hosts.
        RtlZeroMemory(&stealth, sizeof(stealth));
        stealth.Msr = 0x1A0U;
        stealth.Flags = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                        HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
        stealth.ReadMask = ~0ULL;
        stealth.ReadReplace = 0x0000000000000001ULL;
        stealth.WriteMask = ~0ULL;
        stealth.WriteReplace = 0x0000000000000001ULL;
        rules[*ruleCount] = stealth;
        (*ruleCount)++;

        // MSR 0x1FC (vendor-specific, usado por alguns scanners). Mascara com
        // valor zero.
        RtlZeroMemory(&stealth, sizeof(stealth));
        stealth.Msr = 0x1FCU;
        stealth.Flags = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                        HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
        stealth.ReadMask = ~0ULL;
        stealth.ReadReplace = 0ULL;
        stealth.WriteMask = ~0ULL;
        stealth.WriteReplace = 0ULL;
        rules[*ruleCount] = stealth;
        (*ruleCount)++;
    }
#endif // MO_MSR_STEALTH_ENABLE
}

NTSTATUS HicInit(VOID)
{
    if (g_HicState.Initialized)
        return STATUS_ALREADY_INITIALIZED;

    RtlZeroMemory(&g_HicState, sizeof(g_HicState));
    KeInitializeSpinLock(&g_HicState.GlobalLock);

    g_HicState.ProfileCount = 0;
    g_HicState.ActiveProfileIndex = 0xFFFFFFFF;
    g_HicState.ProfileActive = FALSE;

    g_HicState.Initialized = TRUE;

#if defined(PCI_SPOOF_ENABLE)
    HicPciSpoofGlobalInit();
#endif

    KdPrint(("HvCore/HIC: initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicCleanup(VOID)
{
    if (!g_HicState.Initialized)
        return;

    HicUnloadProfile();

#if defined(PCI_SPOOF_ENABLE)
    HicPciSpoofGlobalCleanup();
#endif

    RtlZeroMemory(&g_HicState, sizeof(g_HicState));
}

// -----------------------------------------------------------------------------
// Profile management
// -----------------------------------------------------------------------------
NTSTATUS HicCreateProfile(HIC_HARDWARE_ERA era, PHIC_HARDWARE_PROFILE* outProfile)
{
    if (!g_HicState.Initialized)
        return STATUS_UNSUCCESSFUL;
    if (!outProfile || era >= HIC_MAX_PROFILES)
        return STATUS_INVALID_PARAMETER;
    if (g_HicState.ProfileCount >= HIC_MAX_PROFILES)
        return STATUS_INSUFFICIENT_RESOURCES;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    UINT32 index = g_HicState.ProfileCount;
    PHIC_HARDWARE_PROFILE p = &g_HicState.Profiles[index];
    HicPopulateByEra(era, p);
    g_HicState.ProfileCount++;
    *outProfile = p;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicLoadProfile(HIC_HARDWARE_ERA era)
{
    if (!g_HicState.Initialized)
        return STATUS_UNSUCCESSFUL;
    if (era >= HIC_MAX_PROFILES && era != HIC_ERA_CUSTOM)
        return STATUS_INVALID_PARAMETER;
    if (era == HIC_ERA_CUSTOM)
        return STATUS_NOT_IMPLEMENTED;

    PHIC_HARDWARE_PROFILE target = NULL;

    for (UINT32 i = 0; i < g_HicState.ProfileCount; i++) {
        if (g_HicState.Profiles[i].Era == era) {
            target = &g_HicState.Profiles[i];
            g_HicState.ActiveProfileIndex = i;
            break;
        }
    }

    if (!target) {
        NTSTATUS status = HicCreateProfile(era, &target);
        if (!NT_SUCCESS(status))
            return status;
        g_HicState.ActiveProfileIndex = g_HicState.ProfileCount - 1;
    }

    g_HicState.ProfileActive = TRUE;

    KdPrint(("HvCore/HIC: loaded profile '%s'\n", target->ProfileName));

    NTSTATUS status = HicUpdateSmbiosFromProfile(target);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: SMBIOS intercept install failed 0x%08X\n", status));
    }

    status = PciOnProfileLoad(target);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: PCI profile sync failed 0x%08X\n", status));
    }

    status = HicInstallNetworkIntercepts();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: network intercept install failed 0x%08X\n", status));
    }

    status = HicInstallDiskIntercepts();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: disk intercept install failed 0x%08X\n", status));
    }

    return STATUS_SUCCESS;
}

NTSTATUS HicUnloadProfile(VOID)
{
    if (!g_HicState.Initialized)
        return STATUS_UNSUCCESSFUL;

    PciRemoveIntercept();
    HicRemoveEdidIntercept();
    HicRemoveNetworkIntercepts();
    HicRemoveDiskIntercepts();
    HicSmbiosRemoveIntercept();

    g_HicState.ProfileActive = FALSE;
    g_HicState.ActiveProfileIndex = 0xFFFFFFFF;
    return STATUS_SUCCESS;
}

NTSTATUS HicSetActiveProfile(UINT32 index)
{
    if (!g_HicState.Initialized || index >= g_HicState.ProfileCount)
        return STATUS_INVALID_PARAMETER;
    return HicLoadProfile((HIC_HARDWARE_ERA)g_HicState.Profiles[index].Era);
}

PHIC_HARDWARE_PROFILE HicGetActiveProfile(VOID)
{
    if (!g_HicState.Initialized || !g_HicState.ProfileActive)
        return NULL;
    if (g_HicState.ActiveProfileIndex >= g_HicState.ProfileCount)
        return NULL;
    return &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
}

HIC_HARDWARE_ERA HicGetActiveEra(VOID)
{
    if (!g_HicState.Initialized || !g_HicState.ProfileActive)
        return HIC_ERA_UNKNOWN;
    if (g_HicState.ActiveProfileIndex >= g_HicState.ProfileCount)
        return HIC_ERA_UNKNOWN;
    return g_HicState.Profiles[g_HicState.ActiveProfileIndex].Era;
}

PHIC_CPU_PROFILE HicGetCpuProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Cpu : NULL;
}

PHIC_GPU_PROFILE HicGetGpuProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Gpu : NULL;
}

PHIC_MONITOR_PROFILE HicGetMonitorProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Monitor : NULL;
}

PHIC_NETWORK_PROFILE HicGetNetworkProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Network : NULL;
}

// -----------------------------------------------------------------------------
// SMBIOS integration
// -----------------------------------------------------------------------------
NTSTATUS HicUpdateSmbiosFromProfile(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile)
        return STATUS_INVALID_PARAMETER;
    return SmbiosInstallInterceptFromProfile(profile);
}

NTSTATUS HicInterceptSmbiosRead(UINT32 tableType, PVOID* buffer, PUINT32 size)
{
    UNREFERENCED_PARAMETER(tableType);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(size);
    return STATUS_NOT_IMPLEMENTED;
}

// -----------------------------------------------------------------------------
// EDID engine (stub)
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateEdid(PHIC_MONITOR_PROFILE monitor, PUINT8 outEdid, PUINT32 outSize)
{
    UNREFERENCED_PARAMETER(monitor);
    if (!outEdid || !outSize)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(outEdid, HIC_EDID_SIZE);
    *outSize = HIC_EDID_SIZE;
    return STATUS_SUCCESS;
}

NTSTATUS HicParseEdid(PUINT8 edidData, UINT32 size, PHIC_MONITOR_PROFILE outMonitor)
{
    UNREFERENCED_PARAMETER(edidData);
    UNREFERENCED_PARAMETER(size);
    if (!outMonitor)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(outMonitor, sizeof(HIC_MONITOR_PROFILE));
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptEdidRead(PUINT8* buffer, PUINT32 bufferSize)
{
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(bufferSize);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicInstallEdidIntercept(VOID)
{
    g_HicState.EdidInterceptActive = TRUE;
    return STATUS_SUCCESS;
}

VOID HicRemoveEdidIntercept(VOID)
{
    g_HicState.EdidInterceptActive = FALSE;
}

// -----------------------------------------------------------------------------
// Network engine (stub)
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateMacAddress(PHIC_NETWORK_PROFILE network, PUINT8 outMac)
{
    if (!network || !outMac)
        return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(outMac, network->MacAddress, 6);
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptMacRead(PUINT8* buffer, PUINT32 bufferSize)
{
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(bufferSize);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicInterceptTcpParameters(PVOID tcpParams)
{
    UNREFERENCED_PARAMETER(tcpParams);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicInterceptDhcpPacket(PVOID packet, PUINT32 packetSize)
{
    UNREFERENCED_PARAMETER(packet);
    UNREFERENCED_PARAMETER(packetSize);
    return STATUS_NOT_IMPLEMENTED;
}

// -----------------------------------------------------------------------------
// Cross-driver MAC publication
//
// HvCore does not intercept NDIS OIDs itself.  It publishes the MAC address
// chosen by the active HIC profile into a well-known registry location so that
// the MacSpoof NDIS LWF can read it on startup and apply the spoof without
// requiring a user-mode orchestrator.
// -----------------------------------------------------------------------------
static NTSTATUS HicPublishMacToRegistry(PHIC_NETWORK_PROFILE network)
{
    UNICODE_STRING keyPath;
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE parametersKey = NULL;
    HANDLE key = NULL;
    NTSTATUS status;
    UINT32 era;

    if (!network)
        return STATUS_INVALID_PARAMETER;

    // Ensure the Parameters subkey exists under the service key.
    RtlInitUnicodeString(&keyPath,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCore_v2");
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);
    status = ZwOpenKey(&parametersKey, KEY_CREATE_SUB_KEY, &oa);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwOpenKey service root failed 0x%08X\n", status));
        return status;
    }

    RtlInitUnicodeString(&keyPath, L"Parameters");
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               parametersKey, NULL);
    status = ZwCreateKey(&parametersKey, KEY_CREATE_SUB_KEY, &oa,
                         0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    ZwClose(parametersKey);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwCreateKey Parameters failed 0x%08X\n", status));
        return status;
    }

    RtlInitUnicodeString(&keyPath, HIC_MAC_REGISTRY_PATH);
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);

    status = ZwCreateKey(&key, KEY_SET_VALUE | KEY_QUERY_VALUE, &oa,
                         0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwCreateKey failed 0x%08X\n", status));
        return status;
    }

    RtlInitUnicodeString(&valueName, L"MacAddress");
    status = ZwSetValueKey(key, &valueName, 0, REG_BINARY,
                           network->MacAddress, 6);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwSetValueKey MacAddress failed 0x%08X\n", status));
        ZwClose(key);
        return status;
    }

    era = (UINT32)HicGetActiveEra();
    RtlInitUnicodeString(&valueName, L"Era");
    (VOID)ZwSetValueKey(key, &valueName, 0, REG_DWORD, &era, sizeof(era));

    ZwClose(key);
    KdPrint(("HvCore/HIC: published MAC %02X-%02X-%02X-%02X-%02X-%02X era=%u\n",
             network->MacAddress[0], network->MacAddress[1],
             network->MacAddress[2], network->MacAddress[3],
             network->MacAddress[4], network->MacAddress[5], era));
    return STATUS_SUCCESS;
}

static VOID HicClearMacRegistry(VOID)
{
    UNICODE_STRING keyPath;
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&keyPath, HIC_MAC_REGISTRY_PATH);
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);

    status = ZwOpenKey(&key, KEY_SET_VALUE, &oa);
    if (!NT_SUCCESS(status))
        return;

    RtlInitUnicodeString(&valueName, L"MacAddress");
    ZwDeleteValueKey(key, &valueName);
    RtlInitUnicodeString(&valueName, L"Era");
    ZwDeleteValueKey(key, &valueName);
    ZwClose(key);
}

NTSTATUS HicInstallNetworkIntercepts(VOID)
{
    PHIC_NETWORK_PROFILE network = HicGetNetworkProfile();
    if (!network)
        return STATUS_SUCCESS;

    return HicPublishMacToRegistry(network);
}

VOID HicRemoveNetworkIntercepts(VOID)
{
    HicClearMacRegistry();
}

// -----------------------------------------------------------------------------
// Cross-driver disk serial publication
//
// HvCore does not attach as a storage filter itself.  It publishes the disk
// serial chosen by the active HIC profile into a well-known registry location
// so that the DiskSpoof upper filter can read it on startup and apply the
// spoof only to the target USBSTOR instance.
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateDiskSerial(HIC_HARDWARE_ERA era, PCHAR outSerial, SIZE_T outLen)
{
    if (!outSerial || outLen == 0)
        return STATUS_INVALID_PARAMETER;

    if (era >= HIC_MAX_PROFILES) {
        if (era == HIC_ERA_CUSTOM || era == HIC_ERA_UNKNOWN) {
            RtlStringCchCopyA(outSerial, outLen, "S3ESNX0K403035N");
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    }

    RtlStringCchCopyA(outSerial, outLen, g_HicDiskSerialTable[era]);
    return STATUS_SUCCESS;
}

static NTSTATUS HicPublishDiskToRegistry(HIC_HARDWARE_ERA era)
{
    UNICODE_STRING keyPath;
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE parametersKey = NULL;
    HANDLE key = NULL;
    NTSTATUS status;
    CHAR serial[32] = { 0 };
    UINT32 era32;
    WCHAR serialW[32] = { 0 };
    SIZE_T serialLen;

    status = HicGenerateDiskSerial(era, serial, sizeof(serial));
    if (!NT_SUCCESS(status))
        return status;

    // Ensure the Parameters subkey exists under the service key.
    RtlInitUnicodeString(&keyPath,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCore_v2");
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);
    status = ZwOpenKey(&parametersKey, KEY_CREATE_SUB_KEY, &oa);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwOpenKey service root (disk) failed 0x%08X\n", status));
        return status;
    }

    RtlInitUnicodeString(&keyPath, L"Parameters");
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               parametersKey, NULL);
    status = ZwCreateKey(&parametersKey, KEY_CREATE_SUB_KEY, &oa,
                         0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    ZwClose(parametersKey);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwCreateKey Parameters (disk) failed 0x%08X\n", status));
        return status;
    }

    RtlInitUnicodeString(&keyPath, HIC_DISK_REGISTRY_PATH);
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);

    status = ZwCreateKey(&key, KEY_SET_VALUE | KEY_QUERY_VALUE, &oa,
                         0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwCreateKey DiskSpoof failed 0x%08X\n", status));
        return status;
    }

    serialLen = 0;
    while (serial[serialLen] != '\0' && serialLen < RTL_NUMBER_OF(serialW) - 1)
        serialLen++;

    for (SIZE_T i = 0; i < serialLen; i++)
        serialW[i] = (WCHAR)serial[i];

    RtlInitUnicodeString(&valueName, L"DiskSerial");
    status = ZwSetValueKey(key, &valueName, 0, REG_SZ,
                           serialW, (ULONG)((serialLen + 1) * sizeof(WCHAR)));
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/HIC: ZwSetValueKey DiskSerial failed 0x%08X\n", status));
        ZwClose(key);
        return status;
    }

    era32 = (UINT32)era;
    RtlInitUnicodeString(&valueName, L"Era");
    (VOID)ZwSetValueKey(key, &valueName, 0, REG_DWORD, &era32, sizeof(era32));

    ZwClose(key);
    KdPrint(("HvCore/HIC: published disk serial '%s' era=%u\n", serial, era32));
    return STATUS_SUCCESS;
}

static VOID HicClearDiskRegistry(VOID)
{
    UNICODE_STRING keyPath;
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&keyPath, HIC_DISK_REGISTRY_PATH);
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);

    status = ZwOpenKey(&key, KEY_SET_VALUE, &oa);
    if (!NT_SUCCESS(status))
        return;

    RtlInitUnicodeString(&valueName, L"DiskSerial");
    ZwDeleteValueKey(key, &valueName);
    RtlInitUnicodeString(&valueName, L"Era");
    ZwDeleteValueKey(key, &valueName);
    ZwClose(key);
}

NTSTATUS HicInstallDiskIntercepts(VOID)
{
    return HicPublishDiskToRegistry(HicGetActiveEra());
}

VOID HicRemoveDiskIntercepts(VOID)
{
    HicClearDiskRegistry();
}

// -----------------------------------------------------------------------------
// Coherence validation (simplified)
// -----------------------------------------------------------------------------
NTSTATUS HicValidateCoherence(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile)
        return STATUS_INVALID_PARAMETER;
    profile->IsCoherent = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS HicRunFullValidation(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    if (!p)
        return STATUS_UNSUCCESSFUL;
    return HicValidateCoherence(p);
}

BOOLEAN HicIsProfileCoherent(PHIC_HARDWARE_PROFILE profile)
{
    return profile ? profile->IsCoherent : FALSE;
}

VOID HicGetValidationResults(PHIC_COHERENCE_RESULT outResults, PUINT32 count)
{
    if (outResults)
        RtlZeroMemory(outResults, sizeof(HIC_COHERENCE_RESULT) * HIC_CHECK_MAX);
    if (count)
        *count = 0;
}

// -----------------------------------------------------------------------------
// Statistics
// -----------------------------------------------------------------------------
VOID HicGetStatistics(PUINT64 macIntercepts, PUINT64 edidIntercepts,
                       PUINT64 smbiosIntercepts, PUINT64 tcpIntercepts, PUINT64 failures)
{
    if (macIntercepts)  *macIntercepts  = g_HicState.MacIntercepts;
    if (edidIntercepts) *edidIntercepts = g_HicState.EdidIntercepts;
    if (smbiosIntercepts)*smbiosIntercepts = g_HicState.SmbiosIntercepts;
    if (tcpIntercepts)  *tcpIntercepts  = g_HicState.TcpParamIntercepts;
    if (failures)       *failures       = g_HicState.CoherenceFailures;
}

VOID HicResetStatistics(VOID)
{
    g_HicState.MacIntercepts = 0;
    g_HicState.EdidIntercepts = 0;
    g_HicState.SmbiosIntercepts = 0;
    g_HicState.TcpParamIntercepts = 0;
    g_HicState.CoherenceFailures = 0;
}

// -----------------------------------------------------------------------------
// Integration callbacks (stubs)
// -----------------------------------------------------------------------------
VOID HicOnTimingCompensation(PVCPU vcpu, UINT64 expected, UINT64 actual)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(expected);
    UNREFERENCED_PARAMETER(actual);
}

VOID HicOnSecurityEmulationGap(PCHAR description, double severity)
{
    UNREFERENCED_PARAMETER(description);
    UNREFERENCED_PARAMETER(severity);
}

VOID HicOnResilienceThrottle(UINT32 level)
{
    UNREFERENCED_PARAMETER(level);
}

// -----------------------------------------------------------------------------
// Cross-module integration stubs
// -----------------------------------------------------------------------------
NTSTATUS HicPeripheralSpoofGlobalInit(VOID)   { return STATUS_SUCCESS; }
VOID     HicPeripheralSpoofGlobalCleanup(VOID){ }
NTSTATUS HicPeripheralSpoofSyncProfile(VOID)  { return STATUS_SUCCESS; }
BOOLEAN  HicPeripheralSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason, UINT64 gpa, UINT16 port)
{
    UNREFERENCED_PARAMETER(vcpu); UNREFERENCED_PARAMETER(regs);
    UNREFERENCED_PARAMETER(exitReason); UNREFERENCED_PARAMETER(gpa); UNREFERENCED_PARAMETER(port);
    return FALSE;
}

NTSTATUS HicNetworkSpoofGlobalInit(VOID)   { return STATUS_SUCCESS; }
VOID     HicNetworkSpoofGlobalCleanup(VOID){ }
NTSTATUS HicNetworkSpoofSyncProfile(VOID)  { return STATUS_SUCCESS; }
BOOLEAN  HicNetworkSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context)
{
    UNREFERENCED_PARAMETER(vcpu); UNREFERENCED_PARAMETER(regs);
    UNREFERENCED_PARAMETER(interceptType); UNREFERENCED_PARAMETER(context);
    return FALSE;
}

NTSTATUS HicHypercallGlobalInit(VOID) { return STATUS_SUCCESS; }
VOID     HicHypercallGlobalCleanup(VOID){ }
ULONG    HicHypercallDispatch(PVCPU vcpu, PGUEST_REGS regs)
{
    UNREFERENCED_PARAMETER(vcpu); UNREFERENCED_PARAMETER(regs);
    return 0;
}

// -----------------------------------------------------------------------------
// Phase 3B/3C stubs (CPUID/MSR/ACPI/TPM/PCI)
// -----------------------------------------------------------------------------
NTSTATUS CpuidInstallIntercept(VOID) { return STATUS_SUCCESS; }
VOID     CpuidRemoveIntercept(VOID)  { }
NTSTATUS CpuidOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    UNREFERENCED_PARAMETER(profile);
    return STATUS_SUCCESS;
}

NTSTATUS MsrInstallIntercept(VOID) { return STATUS_SUCCESS; }
VOID     MsrRemoveIntercept(VOID)  { }
NTSTATUS MsrOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    UNREFERENCED_PARAMETER(profile);
    return STATUS_SUCCESS;
}

NTSTATUS AcpiInstallIntercept(VOID) { return STATUS_SUCCESS; }
VOID     AcpiRemoveIntercept(VOID)  { }
NTSTATUS AcpiOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    UNREFERENCED_PARAMETER(profile);
    return STATUS_SUCCESS;
}

NTSTATUS TpmInstallIntercept(VOID) { return STATUS_SUCCESS; }
VOID     TpmRemoveIntercept(VOID)  { }
NTSTATUS TpmOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    UNREFERENCED_PARAMETER(profile);
    return STATUS_SUCCESS;
}

static NTSTATUS PciInstallIntercept(VOID)
{
#if defined(PCI_SPOOF_ENABLE)
    return HicPciSpoofGlobalInit();
#else
    return STATUS_SUCCESS;
#endif
}

static VOID PciRemoveIntercept(VOID)
{
#if defined(PCI_SPOOF_ENABLE)
    HicPciSpoofGlobalCleanup();
#endif
}

static NTSTATUS PciOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    UNREFERENCED_PARAMETER(profile);
#if defined(PCI_SPOOF_ENABLE)
    return HicPciSpoofSyncProfile();
#else
    return STATUS_SUCCESS;
#endif
}
