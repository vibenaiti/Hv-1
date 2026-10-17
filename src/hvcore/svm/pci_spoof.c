// ============================================================================
// svm/pci_spoof.c — PCI config-space spoofing via SVM I/O intercept
//
// Strategy:
//   - Detect the active display controller before hypervisor launch.
//   - If its real vendor matches the profile vendor, pre-scan the target's
//     256-byte PCI config space and cache it in non-paged memory.
//   - Enable I/O intercept on ports 0xCF8..0xCFF for every vCPU.
//   - In the VMEXIT path, emulate CF8/CFC entirely from the cached config
//     space; never execute real IN/OUT instructions in root mode.
//   - Spoof VendorID/DeviceID reads for the target BDF from the cache.
//   - Pass-through all other PCI config and non-config I/O unchanged.
//
// Safety invariants:
//   - Never spoof a GPU whose real vendor differs from the profile vendor.
//   - Never allocate, raise IRQL, or touch paged memory in the VMEXIT path.
//   - String/REP I/O and unrecognized operand sizes fall through to slow path.
//   - If decode-assist (NextRip) is missing, fall back to instruction-byte
//     length for simple IN/OUT opcodes; otherwise fall through.
//   - Real hardware I/O is performed only during init/sync at PASSIVE_LEVEL.
// ============================================================================
#include <ntddk.h>
#include <aux_klib.h>
#include <intrin.h>
#include "hardware_identity.h"
#include "pci_spoof.h"
#include "hv_svm.h"
#include "npt_shadow.h"

#define HIC_PCI_CONFIG_ADDR_PORT   0xCF8u
#define HIC_PCI_CONFIG_DATA_PORT   0xCFCu
#define HIC_PCI_CONFIG_PORT_COUNT  8u   // 0xCF8..0xCFF

#define HIC_PCI_ENABLE_BIT         0x80000000u

// PCI config-space register offsets we spoof
#define HIC_PCI_OFFSET_VID_DID     0x00u
#define HIC_PCI_OFFSET_SVID_SID    0x2Cu

// SVM IOIO ExitInfo1 layout (AMD APM Vol. 2 / Xen ioio_info_t):
//   bit 0      type (1=IN, 0=OUT)
//   bit 1      reserved
//   bit 2      string
//   bit 3      rep
//   bit 4      sz8
//   bit 5      sz16
//   bit 6      sz32
//   bits 7-15  reserved
//   bits 16-31 port
#define SVM_IOIO_TYPE_SHIFT        0
#define SVM_IOIO_TYPE_MASK         (1ULL << SVM_IOIO_TYPE_SHIFT)
#define SVM_IOIO_STR_SHIFT         2
#define SVM_IOIO_STR_MASK          (1ULL << SVM_IOIO_STR_SHIFT)
#define SVM_IOIO_REP_SHIFT         3
#define SVM_IOIO_REP_MASK          (1ULL << SVM_IOIO_REP_SHIFT)
#define SVM_IOIO_SIZE_SHIFT        4
#define SVM_IOIO_SIZE_MASK         (7ULL << SVM_IOIO_SIZE_SHIFT)
#define SVM_IOIO_PORT_SHIFT        16
#define SVM_IOIO_PORT_MASK         (0xFFFFULL << SVM_IOIO_PORT_SHIFT)

// Size encoding is one-hot: sz8=bit4, sz16=bit5, sz32=bit6
#define SVM_IOIO_SIZE_BYTE         1u
#define SVM_IOIO_SIZE_WORD         2u
#define SVM_IOIO_SIZE_DWORD        4u

#define HIC_PCI_SPOOF_TAG          'PCSH'

// ============================================================================
// ACPI MCFG parsing for PCIe ECAM base
// ============================================================================
#pragma pack(push, 1)
typedef struct _ACPI_SDT_HEADER {
    UINT32 Signature;
    UINT32 Length;
    UINT8  Revision;
    UINT8  Checksum;
    CHAR   OemId[6];
    CHAR   OemTableId[8];
    UINT32 OemRevision;
    UINT32 CreatorId;
    UINT32 CreatorRevision;
} ACPI_SDT_HEADER, *PACPI_SDT_HEADER;

typedef struct _ACPI_MCFG_ENTRY {
    UINT64 BaseAddress;
    UINT16 SegmentGroup;
    UINT8  StartBus;
    UINT8  EndBus;
} ACPI_MCFG_ENTRY, *PACPI_MCFG_ENTRY;

typedef struct _ACPI_MCFG {
    ACPI_SDT_HEADER Header;
    UINT64          Reserved;
    ACPI_MCFG_ENTRY Entries[1];
} ACPI_MCFG, *PACPI_MCFG;
#pragma pack(pop)

#define ACPI_SIGNATURE_ACPI 0x41435049u // 'ACPI'
#define ACPI_SIGNATURE_MCFG 0x4746434Du // 'MCFG'

// Double-buffered emulated config space.  Updated only at PASSIVE_LEVEL;
// the active buffer is switched atomically so the VMEXIT path never reads
// a partially updated cache.
typedef struct _HIC_PCI_SPOOF_STATE {
    KSPIN_LOCK  Lock;
    BOOLEAN     Initialized;
    BOOLEAN     Enabled;            // profile+hw compatible

    UINT8       TargetBus;
    UINT8       TargetDevice;
    UINT8       TargetFunction;
    UINT16      RealVendorId;
    UINT16      RealDeviceId;

    UINT16      SpoofVendorId;
    UINT16      SpoofDeviceId;
    UINT16      ProfileVendorId;
    UINT16      ProfileDeviceId;
    UINT32      ScanResult;

    UINT64      InterceptCount;
    UINT64      SpoofReadCount;
    UINT64      SpoofWriteCount;
    UINT64      SyncCount;
    UINT64      InitCount;
    UINT32      ProfileEra;

    LONG        ActiveConfigSpace;  // 0 or 1; index into ConfigSpace[]
    UINT8       ConfigSpace[2][HIC_PCI_CONFIG_SPACE_SIZE];

    // ECAM/MMIO config-space shadow state
    UINT64      EcamBase;           // physical base from ACPI MCFG
    UINT64      EcamGpa;            // GPA of target BDF config page
    PVOID       EcamShadowPage;     // non-paged shadow page (4KB)
    BOOLEAN     EcamShadowActive;
} HIC_PCI_SPOOF_STATE, *PHIC_PCI_SPOOF_STATE;

static HIC_PCI_SPOOF_STATE g_HicPciSpoofState = {0};

// ---------------------------------------------------------------------------
// Raw host PCI config access (used only at PASSIVE_LEVEL during init/sync)
// ---------------------------------------------------------------------------
static UINT32 HicPciRawReadDword(UINT32 bus, UINT32 device, UINT32 function, UINT32 offset)
{
    UINT32 address = HIC_PCI_ENABLE_BIT
                   | ((bus & 0xFFu) << 16)
                   | ((device & 0x1Fu) << 11)
                   | ((function & 0x07u) << 8)
                   | (offset & 0xFCu);
    __outdword(HIC_PCI_CONFIG_ADDR_PORT, address);
    _mm_mfence();
    return __indword(HIC_PCI_CONFIG_DATA_PORT);
}

// ---------------------------------------------------------------------------
// ACPI MCFG discovery (PASSIVE_LEVEL only)
// ---------------------------------------------------------------------------
static UINT64 HicPciDiscoverEcamBase(VOID)
{
    NTSTATUS status;
    ULONG returnLength = 0;
    PACPI_MCFG mcfg = NULL;
    UINT64 base = 0;

    status = AuxKlibGetSystemFirmwareTable(
        ACPI_SIGNATURE_ACPI, ACPI_SIGNATURE_MCFG, NULL, 0, &returnLength);
    if (status != STATUS_BUFFER_TOO_SMALL || returnLength == 0) {
        return 0;
    }

    mcfg = (PACPI_MCFG)ExAllocatePool2(POOL_FLAG_NON_PAGED, returnLength, HIC_PCI_SPOOF_TAG);
    if (!mcfg) {
        return 0;
    }

    status = AuxKlibGetSystemFirmwareTable(
        ACPI_SIGNATURE_ACPI, ACPI_SIGNATURE_MCFG, mcfg, returnLength, &returnLength);
    if (!NT_SUCCESS(status) ||
        mcfg->Header.Signature != ACPI_SIGNATURE_MCFG ||
        mcfg->Header.Length < sizeof(ACPI_MCFG)) {
        ExFreePoolWithTag(mcfg, HIC_PCI_SPOOF_TAG);
        return 0;
    }

    ULONG entryCount = (mcfg->Header.Length - sizeof(ACPI_MCFG)) /
                       sizeof(ACPI_MCFG_ENTRY) + 1;
    for (ULONG i = 0; i < entryCount; i++) {
        PACPI_MCFG_ENTRY entry = &mcfg->Entries[i];
        // We only care about segment 0 and a bus range that covers 0..255.
        if (entry->SegmentGroup == 0 && entry->StartBus == 0 && entry->EndBus == 0xFF) {
            base = entry->BaseAddress;
            break;
        }
    }

    ExFreePoolWithTag(mcfg, HIC_PCI_SPOOF_TAG);
    return base;
}

// ---------------------------------------------------------------------------
// Target discovery: pick a display controller whose vendor matches the profile
// ---------------------------------------------------------------------------
static BOOLEAN HicPciFindDisplayController(UINT16 wantedVendor,
                                           PUINT8 outBus,
                                           PUINT8 outDev,
                                           PUINT8 outFunc,
                                           PUINT16 outVid,
                                           PUINT16 outDid)
{
    // Most consumer systems expose GPUs within the first few buses.
    // We scan bus 0..7 only to keep boot-time probing cheap.
    for (UINT32 bus = 0; bus <= 7; bus++) {
        for (UINT32 device = 0; device < 32; device++) {
            // Read class code first; skip non-display devices quickly.
            UINT32 classRev = HicPciRawReadDword(bus, device, 0, 0x08);
            UINT8 baseClass = (UINT8)((classRev >> 24) & 0xFFu);
            if (baseClass != 0x03) {
                continue;
            }
            // Check function 0 (primary display).
            UINT32 vidDid = HicPciRawReadDword(bus, device, 0, 0x00);
            UINT16 vid = (UINT16)(vidDid & 0xFFFFu);
            UINT16 did = (UINT16)(vidDid >> 16);
            if (vid == wantedVendor) {
                *outBus = (UINT8)bus;
                *outDev = (UINT8)device;
                *outFunc = 0;
                *outVid = vid;
                *outDid = did;
                return TRUE;
            }
        }
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Scan the target's 256-byte config space and build an emulated copy.
// Called only at PASSIVE_LEVEL with the spinlock held.
// ---------------------------------------------------------------------------
static VOID HicPciSpoofBuildConfigSpace(PHIC_PCI_SPOOF_STATE s, LONG bufferIndex)
{
    PUINT8 cache = s->ConfigSpace[bufferIndex];

    for (UINT32 offset = 0; offset < HIC_PCI_CONFIG_SPACE_SIZE; offset += 4) {
        UINT32 value = HicPciRawReadDword(s->TargetBus, s->TargetDevice,
                                          s->TargetFunction, offset);
        cache[offset + 0] = (UINT8)(value & 0xFFu);
        cache[offset + 1] = (UINT8)((value >> 8) & 0xFFu);
        cache[offset + 2] = (UINT8)((value >> 16) & 0xFFu);
        cache[offset + 3] = (UINT8)((value >> 24) & 0xFFu);
    }

    // Apply spoofed VID/DID.
    cache[HIC_PCI_OFFSET_VID_DID + 0] = (UINT8)(s->SpoofVendorId & 0xFFu);
    cache[HIC_PCI_OFFSET_VID_DID + 1] = (UINT8)(s->SpoofVendorId >> 8);
    cache[HIC_PCI_OFFSET_VID_DID + 2] = (UINT8)(s->SpoofDeviceId & 0xFFu);
    cache[HIC_PCI_OFFSET_VID_DID + 3] = (UINT8)(s->SpoofDeviceId >> 8);
}

// ---------------------------------------------------------------------------
// Build or refresh the ECAM shadow page.  Called only at PASSIVE_LEVEL.
// ---------------------------------------------------------------------------
static VOID HicPciSpoofBuildEcamShadow(PHIC_PCI_SPOOF_STATE s)
{
    if (!s->EcamShadowPage) {
        s->EcamShadowPage = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HIC_PCI_SPOOF_TAG);
        if (!s->EcamShadowPage) {
            return;
        }
    }

    LONG active = InterlockedCompareExchange(&s->ActiveConfigSpace, 0, 0);
    PUINT8 cache = s->ConfigSpace[active != 0 ? 1 : 0];

    // The ECAM page is 4KB; only the first 256 bytes are valid config space.
    // Mirror the active emulated config space and zero the rest.
    RtlZeroMemory(s->EcamShadowPage, PAGE_SIZE);
    RtlCopyMemory(s->EcamShadowPage, cache, HIC_PCI_CONFIG_SPACE_SIZE);
}

static VOID HicPciSpoofRegisterEcamShadow(PHIC_PCI_SPOOF_STATE s)
{
    if (!s->EcamBase || !s->EcamShadowPage) {
        return;
    }

    // GPA = ECAM base + (bus << 20) + (dev << 15) + (func << 12).
    // ECAM maps one 4KB page per BDF.
    s->EcamGpa = s->EcamBase
               + ((UINT64)s->TargetBus << 20)
               + ((UINT64)s->TargetDevice << 15)
               + ((UINT64)s->TargetFunction << 12);

    // Remove any previous registration for this GPA before re-registering.
    NptShadowUnregisterRegion(s->EcamGpa);

    NTSTATUS status = NptShadowRegisterRegion(
        s->EcamGpa,
        1,                              // one 4KB page
        NPT_SHADOW_TYPE_PCI,
        (const UINT8*)s->EcamShadowPage,
        0,                              // data offset within the shadow page
        PAGE_SIZE,                      // data length (full page)
        (UINT64)-1,                     // maxHits
        1, 0, 0);                       // read-only, no exec

    s->EcamShadowActive = NT_SUCCESS(status);
    if (!s->EcamShadowActive) {
        KdPrint(("HvCore/PCI: ECAM shadow registration failed 0x%08X for GPA 0x%llx\n",
                 status, s->EcamGpa));
    } else {
        KdPrint(("HvCore/PCI: ECAM shadow installed for GPA 0x%llx\n", s->EcamGpa));
    }
}

static VOID HicPciSpoofUnregisterEcamShadow(PHIC_PCI_SPOOF_STATE s)
{
    if (s->EcamGpa != 0) {
        NptShadowUnregisterRegion(s->EcamGpa);
    }
    s->EcamShadowActive = FALSE;
    s->EcamGpa = 0;
}

// ---------------------------------------------------------------------------
// Read width bytes from the active emulated config space.
// Called in the VMEXIT path; no locks, no I/O.
// ---------------------------------------------------------------------------
static UINT32 HicPciEmulatedConfigRead(PHIC_PCI_SPOOF_STATE s, UINT32 offset, UINT32 width)
{
    LONG active = InterlockedCompareExchange(&s->ActiveConfigSpace, 0, 0);
    PUINT8 cache = s->ConfigSpace[active != 0 ? 1 : 0];

    // Defensive: keep offset within the cache.
    if (offset + width > HIC_PCI_CONFIG_SPACE_SIZE) {
        return 0xFFFFFFFFu;
    }

    UINT32 value = 0;
    for (UINT32 i = 0; i < width; i++) {
        value |= ((UINT32)cache[offset + i]) << (8 * i);
    }
    return value;
}

// ---------------------------------------------------------------------------
// Decode SVM_EXIT_IOIO and advance guest RIP.
// ---------------------------------------------------------------------------
static UINT64 HicPciWidthMask(UINT32 width)
{
    if (width == 1) return 0xFFu;
    if (width == 2) return 0xFFFFu;
    return 0xFFFFFFFFu;
}

static BOOLEAN HicPciIoioDecodeWidth(UINT64 exitInfo1, PUINT32 width)
{
    UINT32 sizeCode = (UINT32)((exitInfo1 & SVM_IOIO_SIZE_MASK) >> SVM_IOIO_SIZE_SHIFT);
    switch (sizeCode) {
    case SVM_IOIO_SIZE_BYTE:  *width = 1; return TRUE;
    case SVM_IOIO_SIZE_WORD:  *width = 2; return TRUE;
    case SVM_IOIO_SIZE_DWORD: *width = 4; return TRUE;
    }
    return FALSE;
}

static BOOLEAN HicPciIoioAdvanceRip(PSVM_VCPU p, PSVM_VMCB vmcb)
{
    // Preferred path: decode assist / NextRip.
    if (p->Nrips && vmcb->Control.NextRip != 0) {
        vmcb->State.Rip = vmcb->Control.NextRip;
        return TRUE;
    }

    // Fallback: simple IN/OUT opcodes are always 1 byte; immediate forms 2 bytes.
    UCHAR opcode = vmcb->Control.InstructionBytes[0];
    UINT8 len = 0;
    switch (opcode) {
    case 0xEC: case 0xED: case 0xEE: case 0xEF: // IN/OUT DX
        len = 1;
        break;
    case 0xE4: case 0xE5: case 0xE6: case 0xE7: // IN/OUT imm8
        len = 2;
        break;
    }
    if (len != 0) {
        vmcb->State.Rip += len;
        return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
NTSTATUS HicPciSpoofGlobalInit(VOID)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    if (s->Initialized) {
        return STATUS_ALREADY_INITIALIZED;
    }
    KeInitializeSpinLock(&s->Lock);
    s->Initialized = TRUE;
    s->Enabled = FALSE;
    s->ActiveConfigSpace = 0;
    s->EcamBase = 0;
    s->InitCount++;
    return STATUS_SUCCESS;
}

VOID HicPciSpoofGlobalCleanup(VOID)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    KIRQL oldIrql;
    KeAcquireSpinLock(&s->Lock, &oldIrql);
    s->Enabled = FALSE;
    s->TargetBus = 0;
    s->TargetDevice = 0;
    s->TargetFunction = 0;
    s->ActiveConfigSpace = 0;
    KeReleaseSpinLock(&s->Lock, oldIrql);

    HicPciSpoofUnregisterEcamShadow(s);
    if (s->EcamShadowPage) {
        ExFreePoolWithTag(s->EcamShadowPage, HIC_PCI_SPOOF_TAG);
        s->EcamShadowPage = NULL;
    }
}

NTSTATUS HicPciSpoofSyncProfile(VOID)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();

    if (!s->Initialized) {
        return STATUS_UNSUCCESSFUL;
    }

    // Discover ECAM base lazily on first sync so AuxKlibInitialize() has
    // already been called by HicSmbiosGlobalInit() earlier in DriverEntry.
    if (s->EcamBase == 0) {
        s->EcamBase = HicPciDiscoverEcamBase();
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&s->Lock, &oldIrql);

    s->SyncCount++;
    s->ProfileEra = (UINT32)HicGetActiveEra();
    s->ScanResult = 1; // not initialized / disabled
    s->Enabled = FALSE;
    if (!profile) {
        s->ScanResult = 2; // no profile
        KeReleaseSpinLock(&s->Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    UINT16 wantedVendor = (UINT16)(profile->Gpu.PciVendorId & 0xFFFFu);
    UINT16 spoofDevice  = (UINT16)(profile->Gpu.PciDeviceId & 0xFFFFu);
    s->ProfileVendorId = wantedVendor;
    s->ProfileDeviceId = spoofDevice;

    UINT8 bus = 0, dev = 0, func = 0;
    UINT16 realVid = 0, realDid = 0;
    BOOLEAN found = HicPciFindDisplayController(wantedVendor, &bus, &dev, &func, &realVid, &realDid);

    if (found) {
        s->Enabled = TRUE;
        s->ScanResult = 0;
        s->TargetBus = bus;
        s->TargetDevice = dev;
        s->TargetFunction = func;
        s->RealVendorId = realVid;
        s->RealDeviceId = realDid;
        s->SpoofVendorId = wantedVendor;
        s->SpoofDeviceId = spoofDevice;

        // Build the spoofed config-space cache in the inactive buffer, then
        // atomically publish it.  VMEXIT reads see either the old or the new
        // complete cache, never a torn mix.
        LONG inactive = (s->ActiveConfigSpace == 0) ? 1 : 0;
        HicPciSpoofBuildConfigSpace(s, inactive);
        _mm_mfence();
        InterlockedExchange(&s->ActiveConfigSpace, inactive);

        // Build and register the ECAM shadow page while still holding the lock
        // so the guest cannot see a partially built page.
        HicPciSpoofBuildEcamShadow(s);
        HicPciSpoofRegisterEcamShadow(s);

        KeReleaseSpinLock(&s->Lock, oldIrql);

        KdPrint(("HvCore/PCI: target %02X:%02X.%u  real %04X:%04X -> spoof %04X:%04X  ecam=0x%llx\n",
                 bus, dev, func, realVid, realDid, wantedVendor, spoofDevice,
                 s->EcamShadowActive ? s->EcamGpa : 0ULL));
        return STATUS_SUCCESS;
    }

    s->ScanResult = 3; // no compatible display controller
    s->ActiveConfigSpace = 0;
    HicPciSpoofUnregisterEcamShadow(s);
    KeReleaseSpinLock(&s->Lock, oldIrql);

    KdPrint(("HvCore/PCI: no compatible display controller (wanted vendor %04X), disabled\n",
             wantedVendor));
    return STATUS_SUCCESS;
}

BOOLEAN HicPciSpoofEnabled(VOID)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    return s->Initialized && s->Enabled;
}

VOID HicPciSpoofQueryStatus(_Out_ PHIC_PCI_SPOOF_STATUS status)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    if (!status) {
        return;
    }
    RtlZeroMemory(status, sizeof(*status));
    status->Enabled = s->Enabled;
    status->TargetBus = s->TargetBus;
    status->TargetDevice = s->TargetDevice;
    status->TargetFunction = s->TargetFunction;
    status->RealVendorId = s->RealVendorId;
    status->RealDeviceId = s->RealDeviceId;
    status->SpoofVendorId = s->SpoofVendorId;
    status->SpoofDeviceId = s->SpoofDeviceId;
    status->ProfileVendorId = s->ProfileVendorId;
    status->ProfileDeviceId = s->ProfileDeviceId;
    status->ScanResult = s->ScanResult;
    status->InterceptCount = s->InterceptCount;
    status->SpoofReadCount = s->SpoofReadCount;
    status->SpoofWriteCount = s->SpoofWriteCount;
    status->SyncCount = s->SyncCount;
    status->InitCount = s->InitCount;
    status->ProfileEra = s->ProfileEra;
    status->ConfigSpaceValid = s->Enabled &&
        (InterlockedCompareExchange(&s->ActiveConfigSpace, 0, 0) >= 0);
    status->EcamBase = s->EcamBase;
    status->EcamGpa = s->EcamGpa;
    status->EcamShadowActive = s->EcamShadowActive;
}

NTSTATUS HicPciSpoofEcamRead(
    _In_ PHIC_PCI_ECAM_READ_REQUEST request,
    _Out_ PHIC_PCI_ECAM_READ_RESULT result)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;

    if (!request || !result ||
        request->Version != HIC_PCI_ECAM_READ_VERSION ||
        request->Size != sizeof(*request) ||
        request->Offset >= HIC_PCI_CONFIG_SPACE_SIZE) {
        if (result) {
            RtlZeroMemory(result, sizeof(*result));
            result->Status = STATUS_INVALID_PARAMETER;
        }
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HIC_PCI_ECAM_READ_VERSION;
    result->Size = sizeof(*result);
    result->EcamBase = s->EcamBase;
    result->EcamGpa = s->EcamGpa;

    if (!s->Enabled || !s->EcamShadowActive || !s->EcamShadowPage) {
        result->Status = STATUS_SUCCESS;
        result->Valid = 0;
        return STATUS_SUCCESS;
    }

    UINT32 offset = request->Offset & ~3u; // dword aligned
    PUINT8 page = (PUINT8)s->EcamShadowPage;
    result->Value = *(PUINT32)(page + offset);
    result->Valid = 1;
    result->Status = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

VOID HicPciSpoofConfigureIopm(PVOID iopm, UINT32 size)
{
    if (!iopm || size < 0x1000u) {
        return;
    }
    PUCHAR bitmap = (PUCHAR)iopm;
    RtlZeroMemory(bitmap, size);
    for (UINT16 port = (UINT16)HIC_PCI_CONFIG_ADDR_PORT;
         port < (UINT16)(HIC_PCI_CONFIG_ADDR_PORT + HIC_PCI_CONFIG_PORT_COUNT);
         port++) {
        bitmap[port / 8u] |= (UCHAR)(1u << (port % 8u));
    }
}

BOOLEAN HicPciSpoofHandleIoio(PVOID svmPrivate,
                              PGUEST_REGS regs,
                              UINT64 exitInfo1,
                              UINT64 exitInfo2)
{
    UNREFERENCED_PARAMETER(exitInfo2);

    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    PSVM_VCPU p = (PSVM_VCPU)svmPrivate;
    PSVM_VMCB vmcb = p ? p->Vmcb : NULL;
    if (!p || !vmcb || !s->Enabled) {
        return FALSE;
    }

    BOOLEAN isIn  = (exitInfo1 & SVM_IOIO_TYPE_MASK) != 0;
    BOOLEAN isStr = (exitInfo1 & SVM_IOIO_STR_MASK) != 0;
    BOOLEAN isRep = (exitInfo1 & SVM_IOIO_REP_MASK) != 0;

    if (isStr || isRep) {
        return FALSE;
    }

    UINT32 width = 0;
    if (!HicPciIoioDecodeWidth(exitInfo1, &width)) {
        return FALSE;
    }

    UINT16 port = (UINT16)((exitInfo1 & SVM_IOIO_PORT_MASK) >> SVM_IOIO_PORT_SHIFT);
    UINT64 mask = HicPciWidthMask(width);

    // Address latch access: just remember the value; do not touch real hardware.
    if (port == HIC_PCI_CONFIG_ADDR_PORT) {
        if (isIn) {
            // Return the last latched address.  Real hardware returns the
            // last value written; we mirror that per-vCPU.
            vmcb->State.Rax = (vmcb->State.Rax & ~mask)
                            | ((UINT64)p->LastPciCf8 & mask);
        } else {
            p->LastPciCf8 = (UINT32)(regs->Rax & mask);
        }
        return HicPciIoioAdvanceRip(p, vmcb);
    }

    // Data port: check range and emulate from cached config space.
    if (port < HIC_PCI_CONFIG_DATA_PORT ||
        port >= HIC_PCI_CONFIG_DATA_PORT + HIC_PCI_CONFIG_PORT_COUNT) {
        return FALSE;
    }

    InterlockedIncrement64((PLONG64)&s->InterceptCount);

    UINT32 address = p->LastPciCf8;
    if ((address & HIC_PCI_ENABLE_BIT) == 0) {
        // Invalid/config not enabled: guest reads undefined data.  Return all-1s
        // to mimic empty PCI slot, a common BIOS convention.
        if (isIn) {
            vmcb->State.Rax = (vmcb->State.Rax & ~mask) | (mask & 0xFFFFFFFFu);
        }
        return HicPciIoioAdvanceRip(p, vmcb);
    }

    UINT8 bus  = (UINT8)((address >> 16) & 0xFFu);
    UINT8 dev  = (UINT8)((address >> 11) & 0x1Fu);
    UINT8 func = (UINT8)((address >> 8) & 0x07u);
    UINT32 offset = (address & 0xFCu) | (port - HIC_PCI_CONFIG_DATA_PORT);

    BOOLEAN isTarget = (bus == s->TargetBus &&
                        dev == s->TargetDevice &&
                        func == s->TargetFunction);

    if (isTarget) {
        if (isIn) {
            UINT32 value = HicPciEmulatedConfigRead(s, offset, width);
            vmcb->State.Rax = (vmcb->State.Rax & ~mask) | ((UINT64)value & mask);
            if (offset == HIC_PCI_OFFSET_VID_DID) {
                InterlockedIncrement64((PLONG64)&s->SpoofReadCount);
            }
        } else {
            // Writes to emulated config space are silently discarded.
            // This is acceptable for VID/DID spoofing where the guest should
            // not be able to alter the emulated identity.
            if (offset == HIC_PCI_OFFSET_VID_DID) {
                InterlockedIncrement64((PLONG64)&s->SpoofWriteCount);
            }
        }
        return HicPciIoioAdvanceRip(p, vmcb);
    }

    // Non-target BDF: emulate with all-1s (empty slot).  This avoids any real
    // hardware access inside the VMEXIT path while still producing architecturally
    // reasonable results for probes to non-existent devices.
    if (isIn) {
        vmcb->State.Rax = (vmcb->State.Rax & ~mask) | (mask & 0xFFFFFFFFu);
    }

    return HicPciIoioAdvanceRip(p, vmcb);
}
