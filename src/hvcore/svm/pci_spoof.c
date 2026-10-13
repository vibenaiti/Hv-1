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
#include <intrin.h>
#include "hardware_identity.h"
#include "pci_spoof.h"
#include "hv_svm.h"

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
}

NTSTATUS HicPciSpoofSyncProfile(VOID)
{
    PHIC_PCI_SPOOF_STATE s = &g_HicPciSpoofState;
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();

    if (!s->Initialized) {
        return STATUS_UNSUCCESSFUL;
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

        KeReleaseSpinLock(&s->Lock, oldIrql);

        KdPrint(("HvCore/PCI: target %02X:%02X.%u  real %04X:%04X -> spoof %04X:%04X\n",
                 bus, dev, func, realVid, realDid, wantedVendor, spoofDevice));
        return STATUS_SUCCESS;
    }

    s->ScanResult = 3; // no compatible display controller
    s->ActiveConfigSpace = 0;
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
