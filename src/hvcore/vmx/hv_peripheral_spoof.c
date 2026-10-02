// ============================================================================

// PCI/GPU Configuration Space & MMIO Interception, Monitor/EDID Injection
// Hardware Profile Integration with Coherence Validation
// ============================================================================
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"
#include "hv_interceptor.h"
#include "vmm_transparency.h"
#include "hw_self_diagnostic.h"

// ============================================================================
// PCI Configuration Space Constants
// ============================================================================
#define PCI_CONFIG_ADDRESS_PORT     0xCF8
#define PCI_CONFIG_DATA_PORT        0xCFC

#define PCI_CONFIG_VENDOR_ID        0x00
#define PCI_CONFIG_DEVICE_ID        0x02
#define PCI_CONFIG_COMMAND          0x04
#define PCI_CONFIG_STATUS           0x06
#define PCI_CONFIG_REVISION_ID      0x08
#define PCI_CONFIG_CLASS_CODE       0x09
#define PCI_CONFIG_CACHE_LINE       0x0C
#define PCI_CONFIG_LATENCY_TIMER    0x0D
#define PCI_CONFIG_HEADER_TYPE      0x0E
#define PCI_CONFIG_BIST             0x0F
#define PCI_CONFIG_BAR0             0x10
#define PCI_CONFIG_BAR1             0x14
#define PCI_CONFIG_BAR2             0x18
#define PCI_CONFIG_BAR3             0x1C
#define PCI_CONFIG_BAR4             0x20
#define PCI_CONFIG_BAR5             0x24
#define PCI_CONFIG_SUBSYSTEM_VENDOR 0x2C
#define PCI_CONFIG_SUBSYSTEM_ID     0x2E
#define PCI_CONFIG_EXPANSION_ROM    0x30
#define PCI_CONFIG_CAPABILITIES_PTR 0x34
#define PCI_CONFIG_INTERRUPT_LINE   0x3C
#define PCI_CONFIG_INTERRUPT_PIN    0x3D
#define PCI_CONFIG_MIN_GRANT        0x3E
#define PCI_CONFIG_MAX_LATENCY      0x3F

// PCI Class Codes
#define PCI_CLASS_DISPLAY_VGA       0x030000
#define PCI_CLASS_DISPLAY_OTHER     0x038000

// PCI Command Register Bits
#define PCI_CMD_IO_SPACE            0x01
#define PCI_CMD_MEM_SPACE           0x02
#define PCI_CMD_BUS_MASTER          0x04
#define PCI_CMD_SPECIAL_CYCLES      0x08
#define PCI_CMD_MEM_WRITE_INVALIDATE 0x10
#define PCI_CMD_VGA_PALETTE_SNOOP   0x20
#define PCI_CMD_PARITY_ERROR        0x40
#define PCI_CMD_SERR_ENABLE         0x80
#define PCI_CMD_FAST_BACK_TO_BACK   0x100
#define PCI_CMD_INTERRUPT_DISABLE   0x400

// ============================================================================
// I2C/SMBus Constants (for EDID)
// ============================================================================
#define I2C_SMBUS_BASE_PORT         0x0000  // Dynamic per platform
#define EDID_I2C_ADDRESS            0x50    // 7-bit address (0xA0/0xA1 for R/W)
#define EDID_SIZE                   256
#define EDID_EXTENSION_SIZE         256

// ============================================================================
// MMIO Region Tracking
// ============================================================================
#define MAX_MMIO_REGIONS            16
#define MAX_CACHED_CONFIG_ENTRIES   256

// ============================================================================
// Cached PCI Config Entry
// ============================================================================
typedef struct _HIC_CACHED_PCI_CONFIG {
    UINT32  Bus;
    UINT32  Device;
    UINT32  Function;
    UINT32  Offset;
    UINT32  Width;          // 1, 2, or 4 bytes
    UINT64  EmulatedValue;  // Value to return to guest
    BOOLEAN IsWriteMask;    // TRUE if this intercepts writes too
    UINT64  WriteMask;      // Bits allowed to be written by guest
    BOOLEAN Active;
} HIC_CACHED_PCI_CONFIG, *PHIC_CACHED_PCI_CONFIG;

// ============================================================================
// Shadow GPU State (per-vCPU or global)
// ============================================================================
typedef struct _HIC_SHADOW_GPU_STATE {
    // Shadow PCI Config Space (256 bytes for header)
    UINT8   ShadowConfigSpace[256];
    BOOLEAN ConfigSpaceInitialized;
    
    // Shadow BARs
    UINT64  ShadowBar[6];
    UINT64  ShadowBarSize[6];
    BOOLEAN BarEnabled[6];
    
    // MMIO Emulation
    UINT64  MmioBaseAddress;
    UINT64  MmioSize;
    BOOLEAN MmioActive;
    
    // Cached emulated values for fast path
    HIC_CACHED_PCI_CONFIG CachedConfigs[MAX_CACHED_CONFIG_ENTRIES];
    UINT32  CachedConfigCount;
    
    // Profile reference
    HIC_HARDWARE_ERA CurrentEra;
    BOOLEAN ProfileSynced;
    
} HIC_SHADOW_GPU_STATE, *PHIC_SHADOW_GPU_STATE;

// ============================================================================
// Shadow Monitor/EDID State
// ============================================================================
typedef struct _HIC_SHADOW_MONITOR_STATE {
    // EDID Data
    UINT8   ShadowEdid[EDID_SIZE];
    UINT32  ShadowEdidSize;
    BOOLEAN EdidInitialized;
    
    // I2C Emulation State
    UINT8   I2cCurrentOffset;
    BOOLEAN I2cReadPhase;
    BOOLEAN I2cAddressed;
    
    // Display Timing Coherence
    UINT32  EmulatedHActive;
    UINT32  EmulatedVActive;
    UINT32  EmulatedRefreshRateHz;
    UINT32  EmulatedPixelClockKhz;
    
    // Profile reference
    HIC_HARDWARE_ERA CurrentEra;
    BOOLEAN ProfileSynced;
    
} HIC_SHADOW_MONITOR_STATE, *PHIC_SHADOW_MONITOR_STATE;

// ============================================================================

// ============================================================================
typedef struct _HIC_PERIPHERAL_SPOOF_STATE {
    KSPIN_LOCK GlobalLock;
    BOOLEAN Initialized;
    
    // GPU State (global - shared across vCPUs)
    HIC_SHADOW_GPU_STATE GpuState;
    
    // Monitor State (global)
    HIC_SHADOW_MONITOR_STATE MonitorState;
    
    // Intercept Configuration
    BOOLEAN InterceptPciConfig;
    BOOLEAN InterceptMmio;
    BOOLEAN InterceptEdid;
    
    // Target GPU PCI Address (Bus:Device:Function)
    UINT32 TargetGpuBus;
    UINT32 TargetGpuDevice;
    UINT32 TargetGpuFunction;
    
    // Statistics
    UINT64 PciConfigReadIntercepts;
    UINT64 PciConfigWriteIntercepts;
    UINT64 MmioReadIntercepts;
    UINT64 MmioWriteIntercepts;
    UINT64 EdidReadIntercepts;
    UINT64 EdidWriteIntercepts;
    UINT64 CoherenceViolations;
    
} HIC_PERIPHERAL_SPOOF_STATE, *PHIC_PERIPHERAL_SPOOF_STATE;

static HIC_PERIPHERAL_SPOOF_STATE g_PeripheralSpoofState = {0};

// ============================================================================
// Forward Declarations
// ============================================================================
static NTSTATUS HicInitializeGpuShadowFromProfile(PHIC_SHADOW_GPU_STATE state, PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicInitializeMonitorShadowFromProfile(PHIC_SHADOW_MONITOR_STATE state, PHIC_HARDWARE_PROFILE profile);
static BOOLEAN HicHandlePciConfigAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
static BOOLEAN HicHandleMmioAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
static BOOLEAN HicHandleEdidI2cAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
static UINT64 HicGetEmulatedPciConfigValue(PHIC_HARDWARE_PROFILE profile, UINT32 offset, UINT32 width);
static VOID HicPopulateCachedConfigs(PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicValidatePeripheralCoherence(PVCPU vcpu, PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicValidateGpuMonitorCoherence(PHIC_HARDWARE_PROFILE profile);
static VOID HicTriggerPeripheralFailClosed(PVCPU vcpu, UINT32 failureCode);

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicPeripheralSpoofGlobalInit(VOID)
{
    if (g_PeripheralSpoofState.Initialized) {
        return STATUS_SUCCESS;
    }

    KdPrint(("HIC Peripheral Spoof: Global initialization...\n"));

    KeInitializeSpinLock(&g_PeripheralSpoofState.GlobalLock);
    
    RtlZeroMemory(&g_PeripheralSpoofState, sizeof(HIC_PERIPHERAL_SPOOF_STATE));
    KeInitializeSpinLock(&g_PeripheralSpoofState.GlobalLock);
    
    // Default intercept configuration
    g_PeripheralSpoofState.InterceptPciConfig = TRUE;
    g_PeripheralSpoofState.InterceptMmio = TRUE;
    g_PeripheralSpoofState.InterceptEdid = TRUE;
    
    // Default GPU target (will be updated on profile sync)
    g_PeripheralSpoofState.TargetGpuBus = 1;
    g_PeripheralSpoofState.TargetGpuDevice = 0;
    g_PeripheralSpoofState.TargetGpuFunction = 0;

    g_PeripheralSpoofState.Initialized = TRUE;
    
    KdPrint(("HIC Peripheral Spoof: Global init complete\n"));
    return STATUS_SUCCESS;
}

VOID HicPeripheralSpoofGlobalCleanup(VOID)
{
    if (!g_PeripheralSpoofState.Initialized) return;

    KdPrint(("HIC Peripheral Spoof: Global cleanup...\n"));
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    // Clear shadow states
    RtlZeroMemory(&g_PeripheralSpoofState.GpuState, sizeof(HIC_SHADOW_GPU_STATE));
    RtlZeroMemory(&g_PeripheralSpoofState.MonitorState, sizeof(HIC_SHADOW_MONITOR_STATE));
    
    g_PeripheralSpoofState.Initialized = FALSE;
    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
}

// ============================================================================
// Profile Synchronization - GPU
// ============================================================================
static NTSTATUS HicInitializeGpuShadowFromProfile(PHIC_SHADOW_GPU_STATE state, PHIC_HARDWARE_PROFILE profile)
{
    if (!state || !profile) return STATUS_INVALID_PARAMETER;

    KdPrint(("HIC Peripheral Spoof: Initializing GPU shadow from profile '%s' (Era=%d)\n",
             profile->ProfileName, profile->Era));

    // Zero shadow config space
    RtlZeroMemory(state->ShadowConfigSpace, 256);

    // ===== PCI Config Space Header =====
    // Vendor ID (offset 0x00, 2 bytes)
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_VENDOR_ID) = profile->Gpu.PciVendorId;
    
    // Device ID (offset 0x02, 2 bytes)
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_DEVICE_ID) = profile->Gpu.PciDeviceId;
    
    // Command Register (offset 0x04) - Enable Memory/IO/BusMaster
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_COMMAND) = 
        PCI_CMD_MEM_SPACE | PCI_CMD_IO_SPACE | PCI_CMD_BUS_MASTER | PCI_CMD_SERR_ENABLE;
    
    // Status Register (offset 0x06)
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_STATUS) = 0x0010; // Capabilities list
    
    // Revision ID (offset 0x08)
    state->ShadowConfigSpace[PCI_CONFIG_REVISION_ID] = profile->Gpu.PciRevisionId;
    
    // Class Code (offset 0x09, 3 bytes) - Display Controller
    state->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 0] = profile->Gpu.PciClassCode[0]; // Base class
    state->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 1] = profile->Gpu.PciClassCode[1]; // Sub class
    state->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 2] = profile->Gpu.PciClassCode[2]; // Prog IF
    
    // Cache Line Size (offset 0x0C)
    state->ShadowConfigSpace[PCI_CONFIG_CACHE_LINE] = 16; // 16 * 4 = 64 bytes
    
    // Latency Timer (offset 0x0D)
    state->ShadowConfigSpace[PCI_CONFIG_LATENCY_TIMER] = 0;
    
    // Header Type (offset 0x0E) - 0x00 = Type 0 (endpoint)
    state->ShadowConfigSpace[PCI_CONFIG_HEADER_TYPE] = 0x00;
    
    // BIST (offset 0x0F)
    state->ShadowConfigSpace[PCI_CONFIG_BIST] = 0x00;

    // ===== BARs (Base Address Registers) =====
    // We'll set up BAR0 as 32-bit memory (framebuffer), BAR1 as 64-bit (control)
    // Based on profile GPU capabilities
    if (profile->Gpu.VideoMemoryMb > 0) {
        UINT64 fbSize = (UINT64)profile->Gpu.VideoMemoryMb * 1024 * 1024;
        // Round up to power of 2
        UINT64 barSize = 1;
        while (barSize < fbSize) barSize <<= 1;
        
        state->ShadowBar[0] = 0; // Will be assigned by guest
        state->ShadowBarSize[0] = barSize;
        state->BarEnabled[0] = TRUE;
        
        // Encode in config space (BAR0 at 0x10)
        *(UINT32*)(state->ShadowConfigSpace + PCI_CONFIG_BAR0) = 0x00000004; // 64-bit, prefetchable
        *(UINT32*)(state->ShadowConfigSpace + PCI_CONFIG_BAR0 + 4) = 0x00000000;
    }
    
    // BAR1 - Control registers (typically 64KB)
    state->ShadowBar[1] = 0;
    state->ShadowBarSize[1] = 64 * 1024;
    state->BarEnabled[1] = TRUE;
    *(UINT32*)(state->ShadowConfigSpace + PCI_CONFIG_BAR1) = 0x00000004;
    *(UINT32*)(state->ShadowConfigSpace + PCI_CONFIG_BAR1 + 4) = 0x00000000;

    // Subsystem Vendor/Device ID (offset 0x2C)
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_SUBSYSTEM_VENDOR) = profile->Gpu.PciSubsystemVendorId;
    *(UINT16*)(state->ShadowConfigSpace + PCI_CONFIG_SUBSYSTEM_ID) = profile->Gpu.PciSubsystemId;

    // Capabilities Pointer (offset 0x34) - point to first capability
    state->ShadowConfigSpace[PCI_CONFIG_CAPABILITIES_PTR] = 0x40;

    // Interrupt Line/Pin (offset 0x3C/0x3D)
    state->ShadowConfigSpace[PCI_CONFIG_INTERRUPT_LINE] = 0xFF; // Unknown
    state->ShadowConfigSpace[PCI_CONFIG_INTERRUPT_PIN] = 0x01;  // INTA#

    // Min/Max Latency
    state->ShadowConfigSpace[PCI_CONFIG_MIN_GRANT] = 0x08;
    state->ShadowConfigSpace[PCI_CONFIG_MAX_LATENCY] = 0x18;

    // Initialize cached configs for fast path
    HicPopulateCachedConfigs(profile);

    state->ConfigSpaceInitialized = TRUE;
    state->CurrentEra = profile->Era;
    state->ProfileSynced = TRUE;

    KdPrint(("HIC Peripheral Spoof: GPU shadow initialized (VID=0x%04X, DID=0x%04X, Rev=0x%02X)\n",
             profile->Gpu.PciVendorId, profile->Gpu.PciDeviceId, profile->Gpu.PciRevisionId));

    return STATUS_SUCCESS;
}

// ============================================================================
// Populate Fast-Path Cache for Common PCI Config Accesses
// ============================================================================
static VOID HicPopulateCachedConfigs(PHIC_HARDWARE_PROFILE profile)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);

    PHIC_SHADOW_GPU_STATE state = &g_PeripheralSpoofState.GpuState;
    state->CachedConfigCount = 0;

    // Cache the most commonly accessed config registers
    #define CACHE_ENTRY(bus, dev, func, off, w, val, wm, mask) \
        do { \
            if (state->CachedConfigCount < MAX_CACHED_CONFIG_ENTRIES) { \
                state->CachedConfigs[state->CachedConfigCount++] = (HIC_CACHED_PCI_CONFIG){ \
                    .Bus = bus, .Device = dev, .Function = func, .Offset = off, .Width = w, \
                    .EmulatedValue = val, .IsWriteMask = wm, .WriteMask = mask, .Active = TRUE }; \
            } \
        } while(0)

    // Vendor ID
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_VENDOR_ID, 2, profile->Gpu.PciVendorId, FALSE, 0);
    // Device ID
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_DEVICE_ID, 2, profile->Gpu.PciDeviceId, FALSE, 0);
    // Command
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_COMMAND, 2, 0x0007, TRUE, 0xFFFF);
    // Status
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_STATUS, 2, 0x0010, FALSE, 0);
    // Revision ID
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_REVISION_ID, 1, profile->Gpu.PciRevisionId, FALSE, 0);
    // Class Code (3 bytes)
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_CLASS_CODE, 1, profile->Gpu.PciClassCode[0], FALSE, 0);
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_CLASS_CODE+1, 1, profile->Gpu.PciClassCode[1], FALSE, 0);
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_CLASS_CODE+2, 1, profile->Gpu.PciClassCode[2], FALSE, 0);
    // Cache Line Size
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_CACHE_LINE, 1, 16, TRUE, 0xFF);
    // Header Type
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_HEADER_TYPE, 1, 0x00, FALSE, 0);
    // BAR0 (64-bit)
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_BAR0, 4, 0x00000004, TRUE, 0xFFFFFFF0);
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_BAR0+4, 4, 0x00000000, TRUE, 0xFFFFFFFF);
    // BAR1 (64-bit)
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_BAR1, 4, 0x00000004, TRUE, 0xFFFFFFF0);
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_BAR1+4, 4, 0x00000000, TRUE, 0xFFFFFFFF);
    // Subsystem Vendor/Device
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_SUBSYSTEM_VENDOR, 2, profile->Gpu.PciSubsystemVendorId, FALSE, 0);
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_SUBSYSTEM_ID, 2, profile->Gpu.PciSubsystemId, FALSE, 0);
    // Capabilities Pointer
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_CAPABILITIES_PTR, 1, 0x40, FALSE, 0);
    // Interrupt Line
    CACHE_ENTRY(0, 0, 0, PCI_CONFIG_INTERRUPT_LINE, 1, 0xFF, TRUE, 0xFF);

    #undef CACHE_ENTRY

    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
}

// ============================================================================
// Profile Synchronization - Monitor/EDID
// ============================================================================
static NTSTATUS HicInitializeMonitorShadowFromProfile(PHIC_SHADOW_MONITOR_STATE state, PHIC_HARDWARE_PROFILE profile)
{
    if (!state || !profile) return STATUS_INVALID_PARAMETER;

    KdPrint(("HIC Peripheral Spoof: Initializing Monitor shadow from profile '%s'\n",
             profile->ProfileName));

    // Generate EDID from monitor profile
    RtlZeroMemory(state->ShadowEdid, EDID_SIZE);
    
    // Use pre-generated EDID from profile if available
    if (profile->Monitor.RawEdidSize > 0 && profile->Monitor.RawEdidSize <= EDID_SIZE) {
        RtlCopyMemory(state->ShadowEdid, profile->Monitor.RawEdid, profile->Monitor.RawEdidSize);
        state->ShadowEdidSize = profile->Monitor.RawEdidSize;
    } else {
        // Generate basic EDID from profile parameters
        // Header
        state->ShadowEdid[0] = 0x00;
        state->ShadowEdid[1] = 0xFF; state->ShadowEdid[2] = 0xFF; state->ShadowEdid[3] = 0xFF;
        state->ShadowEdid[4] = 0xFF; state->ShadowEdid[5] = 0xFF; state->ShadowEdid[6] = 0xFF;
        state->ShadowEdid[7] = 0x00;
        
        // Manufacturer ID (2 bytes, compressed ASCII)
        CHAR mfg[4];
        RtlStringCchCopyA(mfg, 4, profile->Monitor.ManufacturerId);
        state->ShadowEdid[8] = (mfg[0] - '@') << 2 | (mfg[1] - '@') >> 3;
        state->ShadowEdid[9] = ((mfg[1] - '@') & 0x07) << 5 | (mfg[2] - '@');
        
        // Product Code (2 bytes, little endian)
        UINT16 prodCode = (UINT16)strtoul(profile->Monitor.ProductCode, NULL, 16);
        state->ShadowEdid[10] = (UINT8)prodCode;
        state->ShadowEdid[11] = (UINT8)(prodCode >> 8);
        
        // Serial Number (4 bytes, zero for privacy)
        state->ShadowEdid[12] = 0x00; state->ShadowEdid[13] = 0x00;
        state->ShadowEdid[14] = 0x00; state->ShadowEdid[15] = 0x00;
        
        // Manufacture Week/Year
        state->ShadowEdid[16] = (UINT8)profile->Monitor.ManufactureWeek;
        state->ShadowEdid[17] = (UINT8)(profile->Monitor.ManufactureYear - 1990);
        
        // EDID Version
        state->ShadowEdid[18] = 0x01; // Version 1
        state->ShadowEdid[19] = 0x04; // Revision 4
        
        // Basic Display Parameters
        state->ShadowEdid[20] = 0xA5; // Digital, 10:00:00 aspect, sRGB
        state->ShadowEdid[21] = (UINT8)(profile->Monitor.HorizontalSizeMm / 10);
        state->ShadowEdid[22] = (UINT8)(profile->Monitor.VerticalSizeMm / 10);
        state->ShadowEdid[23] = (UINT8)(profile->Monitor.Gamma * 100) - 100;
        state->ShadowEdid[24] = 0x02; // DPMS: standby, suspend, active-off
        
        // Chromaticity & Established Timings (simplified)
        for (int i = 25; i < 35; i++) state->ShadowEdid[i] = 0x00;
        
        // Standard Timings (8 entries, 2 bytes each) - fill with 0x0101 (unused)
        for (int i = 36; i < 52; i += 2) {
            state->ShadowEdid[i] = 0x01;
            state->ShadowEdid[i+1] = 0x01;
        }
        
        // Detailed Timing Descriptor (18 bytes, offset 54)
        UINT32 pixClk = profile->Monitor.PixelClockKhz;
        state->ShadowEdid[54] = (UINT8)(pixClk & 0xFF);
        state->ShadowEdid[55] = (UINT8)((pixClk >> 8) & 0xFF);
        state->ShadowEdid[56] = (UINT8)(profile->Monitor.HActive & 0xFF);
        state->ShadowEdid[57] = (UINT8)(((profile->Monitor.HBlanking & 0xF0) << 4) | ((profile->Monitor.HActive >> 8) & 0x0F));
        state->ShadowEdid[58] = (UINT8)(profile->Monitor.HBlanking & 0xFF);
        state->ShadowEdid[59] = (UINT8)(profile->Monitor.VActive & 0xFF);
        state->ShadowEdid[60] = (UINT8)(((profile->Monitor.VBlanking & 0xF0) << 4) | ((profile->Monitor.VActive >> 8) & 0x0F));
        state->ShadowEdid[61] = (UINT8)(profile->Monitor.VBlanking & 0xFF);
        state->ShadowEdid[62] = (UINT8)(profile->Monitor.HSyncOffset & 0xFF);
        state->ShadowEdid[63] = (UINT8)(((profile->Monitor.HSyncPulseWidth & 0x30) << 2) | ((profile->Monitor.HSyncOffset >> 8) & 0x03));
        state->ShadowEdid[64] = (UINT8)((profile->Monitor.VSyncOffset & 0x0F) << 4 | (profile->Monitor.VSyncPulseWidth & 0x0F));
        state->ShadowEdid[65] = (UINT8)(((profile->Monitor.VSyncOffset >> 4) & 0x0F) << 4 | ((profile->Monitor.VSyncPulseWidth >> 4) & 0x0F));
        state->ShadowEdid[66] = (UINT8)(profile->Monitor.HImageSizeMm & 0xFF);
        state->ShadowEdid[67] = (UINT8)(profile->Monitor.VImageSizeMm & 0xFF);
        state->ShadowEdid[68] = 0x00; // H Border
        state->ShadowEdid[69] = 0x00; // V Border
        state->ShadowEdid[70] = 0x18; // Non-interlaced, normal, no stereo, separate sync
        state->ShadowEdid[71] = 0x00; // Padding
        
        // Remaining descriptors: monitor name, serial, etc. (simplified)
        // Fill with basic monitor name descriptor
        state->ShadowEdid[72] = 0x00; state->ShadowEdid[73] = 0x00; state->ShadowEdid[74] = 0x00;
        state->ShadowEdid[75] = 0xFC; // Monitor name descriptor
        state->ShadowEdid[76] = 0x00;
        CHAR* name = profile->Monitor.ProductCode;
        for (int i = 0; i < 13 && name[i]; i++) {
            state->ShadowEdid[77 + i] = name[i];
        }
        
        // Extension block count
        state->ShadowEdid[126] = profile->Monitor.ExtensionBlockCount;
        
        // Checksum
        UINT8 checksum = 0;
        for (int i = 0; i < 127; i++) checksum += state->ShadowEdid[i];
        state->ShadowEdid[127] = (UINT8)(0x100 - checksum);
        
        state->ShadowEdidSize = EDID_SIZE;
    }

    // Store derived timing for coherence
    state->EmulatedHActive = profile->Monitor.HActive;
    state->EmulatedVActive = profile->Monitor.VActive;
    state->EmulatedRefreshRateHz = profile->Monitor.PreferredRefreshRateHz;
    state->EmulatedPixelClockKhz = profile->Monitor.PixelClockKhz;

    state->EdidInitialized = TRUE;
    state->CurrentEra = profile->Era;
    state->ProfileSynced = TRUE;
    state->I2cCurrentOffset = 0;
    state->I2cReadPhase = FALSE;
    state->I2cAddressed = FALSE;

    KdPrint(("HIC Peripheral Spoof: Monitor shadow initialized (%ux%u@%uHz, EDID=%u bytes)\n",
             profile->Monitor.HActive, profile->Monitor.VActive,
             profile->Monitor.PreferredRefreshRateHz, state->ShadowEdidSize));

    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: Sync Peripheral Shadows to Active Profile
// ============================================================================
NTSTATUS HicPeripheralSpoofSyncProfile(VOID)
{
    PHIC_HARDWARE_PROFILE profile = NULL;
    
    if (!g_HicState.Initialized || !g_HicState.ProfileActive) {
        return STATUS_NOT_FOUND;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);
    
    if (g_HicState.ActiveProfileIndex < g_HicState.ProfileCount) {
        profile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    }
    
    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);
    
    if (!profile) return STATUS_NOT_FOUND;

    KdPrint(("HIC Peripheral Spoof: Syncing peripheral shadows to profile '%s'\n", profile->ProfileName));

    KIRQL oldIrql2;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql2);

    // Sync GPU
    NTSTATUS status = HicInitializeGpuShadowFromProfile(&g_PeripheralSpoofState.GpuState, profile);
    if (!NT_SUCCESS(status)) {
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql2);
        return status;
    }

    // Sync Monitor
    status = HicInitializeMonitorShadowFromProfile(&g_PeripheralSpoofState.MonitorState, profile);
    if (!NT_SUCCESS(status)) {
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql2);
        return status;
    }

    // Run coherence validation
    status = HicValidatePeripheralCoherence(NULL, profile);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Peripheral Spoof: COHERENCE VIOLATION on profile sync!\n"));
        g_PeripheralSpoofState.CoherenceViolations++;
        // Don't fail-closed here - just log
    }

    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql2);

    return STATUS_SUCCESS;
}

// ============================================================================
// PCI Config Space Access Handler (I/O Port 0xCF8/0xCFC)
// ============================================================================
BOOLEAN HicPeripheralSpoofHandlePciConfig(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite)
{
    if (!g_PeripheralSpoofState.Initialized || 
        !g_PeripheralSpoofState.InterceptPciConfig ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    // Check if this is a PCI config access
    // Guest writes to 0xCF8 (CONFIG_ADDRESS) then reads/writes 0xCFC (CONFIG_DATA)
    // For simplicity, we intercept the data port access when address port is set to our GPU
    
    // In real implementation, this would hook the I/O port emulation
    // Here we provide the logic for the emulation layer to call
    
    PHIC_HARDWARE_PROFILE profile = NULL;
    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        return FALSE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_GPU_STATE gpuState = &g_PeripheralSpoofState.GpuState;
    
    if (!gpuState->ProfileSynced) {
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
        return FALSE;
    }

    // Simulate: we're being called with the config address already set
    // In real impl, vcpu->IoPortState would track the 0xCF8 value
    UINT32 configAddr = 0; // Would come from vcpu state
    UINT32 bus = (configAddr >> 16) & 0xFF;
    UINT32 device = (configAddr >> 11) & 0x1F;
    UINT32 function = (configAddr >> 8) & 0x07;
    UINT32 offset = configAddr & 0xFC;
    UINT32 width = 4; // Default

    // Check if this is our target GPU
    if (bus == g_PeripheralSpoofState.TargetGpuBus &&
        device == g_PeripheralSpoofState.TargetGpuDevice &&
        function == g_PeripheralSpoofState.TargetGpuFunction) {
        
        // Fast path: check cache
        for (UINT32 i = 0; i < gpuState->CachedConfigCount; i++) {
            if (gpuState->CachedConfigs[i].Active &&
                gpuState->CachedConfigs[i].Offset == offset) {
                
                if (isWrite) {
                    g_PeripheralSpoofState.PciConfigWriteIntercepts++;
                    // Apply write mask if needed
                    if (gpuState->CachedConfigs[i].IsWriteMask) {
                        UINT64 newVal = (UINT64)regs->Rax & gpuState->CachedConfigs[i].WriteMask;
                        // Update shadow config space
                        if (gpuState->CachedConfigs[i].Width == 1) {
                            state->ShadowConfigSpace[offset] = (UINT8)newVal;
                        } else if (gpuState->CachedConfigs[i].Width == 2) {
                            *(UINT16*)(state->ShadowConfigSpace + offset) = (UINT16)newVal;
                        } else {
                            *(UINT32*)(state->ShadowConfigSpace + offset) = (UINT32)newVal;
                        }
                    }
                } else {
                    g_PeripheralSpoofState.PciConfigReadIntercepts++;
                    UINT64 val = gpuState->CachedConfigs[i].EmulatedValue;
                    
                    // Return value in RAX (size depends on width)
                    if (gpuState->CachedConfigs[i].Width == 1) {
                        regs->Rax = (UINT8)val;
                    } else if (gpuState->CachedConfigs[i].Width == 2) {
                        regs->Rax = (UINT16)val;
                    } else {
                        regs->Rax = (UINT32)val;
                    }
                }
                
                KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
                return TRUE;
            }
        }

        // Slow path: read from shadow config space directly
        if (isWrite) {
            g_PeripheralSpoofState.PciConfigWriteIntercepts++;
            if (offset < 256) {
                if (width == 1) {
                    gpuState->ShadowConfigSpace[offset] = (UINT8)regs->Rax;
                } else if (width == 2) {
                    *(UINT16*)(gpuState->ShadowConfigSpace + offset) = (UINT16)regs->Rax;
                } else {
                    *(UINT32*)(gpuState->ShadowConfigSpace + offset) = (UINT32)regs->Rax;
                }
            }
        } else {
            g_PeripheralSpoofState.PciConfigReadIntercepts++;
            UINT64 val = 0;
            if (offset < 256) {
                if (width == 1) {
                    val = gpuState->ShadowConfigSpace[offset];
                } else if (width == 2) {
                    val = *(UINT16*)(gpuState->ShadowConfigSpace + offset);
                } else {
                    val = *(UINT32*)(gpuState->ShadowConfigSpace + offset);
                }
            }
            regs->Rax = (UINT32)val;
        }
        
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
        return TRUE;
    }

    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
    return FALSE;
}

// ============================================================================
// MMIO Access Handler (GPU Memory-Mapped I/O)
// ============================================================================
BOOLEAN HicPeripheralSpoofHandleMmio(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT64 gpa, UINT32 width)
{
    if (!g_PeripheralSpoofState.Initialized || 
        !g_PeripheralSpoofState.InterceptMmio ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    PHIC_HARDWARE_PROFILE profile = NULL;
    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        return FALSE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_GPU_STATE gpuState = &g_PeripheralSpoofState.GpuState;
    
    if (!gpuState->MmioActive || gpa < gpuState->MmioBaseAddress || 
        gpa >= gpuState->MmioBaseAddress + gpuState->MmioSize) {
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
        return FALSE;
    }

    // Calculate offset within MMIO region
    UINT64 offset = gpa - gpuState->MmioBaseAddress;

    if (isWrite) {
        g_PeripheralSpoofState.MmioWriteIntercepts++;
        // In real impl, handle GPU register writes
        // For now, just log
    } else {
        g_PeripheralSpoofState.MmioReadIntercepts++;
        
        // Emulate common GPU MMIO reads
        // Offset 0x0000 - Device ID / Vendor ID mirror
        if (offset == 0x0000) {
            regs->Rax = (profile->Gpu.PciDeviceId << 16) | profile->Gpu.PciVendorId;
        }
        // Offset 0x0008 - Revision / Class Code
        else if (offset == 0x0008) {
            regs->Rax = (profile->Gpu.PciClassCode[2] << 24) | 
                        (profile->Gpu.PciClassCode[1] << 16) | 
                        (profile->Gpu.PciClassCode[0] << 8) | 
                        profile->Gpu.PciRevisionId;
        }
        // Offset 0x4000+ - Clock/status registers (era-specific)
        else if (offset >= 0x4000 && offset < 0x4100) {
            // Return clock values based on profile
            UINT32 regIdx = (UINT32)((offset - 0x4000) / 4);
            switch (regIdx) {
                case 0: // Core clock
                    regs->Rax = profile->Gpu.CoreClockMhz;
                    break;
                case 1: // Memory clock
                    regs->Rax = profile->Gpu.MemoryClockMhz;
                    break;
                case 2: // Power state
                    regs->Rax = 0x00000000; // P0 state
                    break;
                default:
                    regs->Rax = 0;
            }
        } else {
            regs->Rax = 0;
        }
    }

    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
    return TRUE;
}

// ============================================================================
// EDID/I2C Access Handler (Monitor Communication)
// ============================================================================
BOOLEAN HicPeripheralSpoofHandleEdid(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT16 port)
{
    if (!g_PeripheralSpoofState.Initialized || 
        !g_PeripheralSpoofState.InterceptEdid ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    PHIC_HARDWARE_PROFILE profile = NULL;
    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        return FALSE;
    }

    // I2C/SMBus access for EDID typically goes through:
    // - I/O ports for SMBus controller (platform specific)
    // - Or GPU I2C registers via MMIO
    // This handler assumes a simple I/O port emulation

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_MONITOR_STATE monState = &g_PeripheralSpoofState.MonitorState;
    
    if (!monState->EdidInitialized) {
        KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
        return FALSE;
    }

    // Simplified I2C protocol emulation
    // Write to address port (set offset)
    // Read from data port (get byte at offset)

    if (isWrite) {
        g_PeripheralSpoofState.EdidWriteIntercepts++;
        
        // Guest writing I2C address + offset
        // Typically: write 0xA0 (write addr) then offset, then 0xA1 (read addr)
        UINT8 data = (UINT8)regs->Rax;
        
        if (!monState->I2cAddressed) {
            // First byte: I2C address
            if (data == (EDID_I2C_ADDRESS << 1)) { // Write address
                monState->I2cAddressed = TRUE;
                monState->I2cReadPhase = FALSE;
            } else if (data == ((EDID_I2C_ADDRESS << 1) | 1)) { // Read address
                monState->I2cAddressed = TRUE;
                monState->I2cReadPhase = TRUE;
            }
        } else if (!monState->I2cReadPhase) {
            // Second byte: register offset
            monState->I2cCurrentOffset = data;
            // After this, guest will send read address (0xA1)
        }
    } else {
        g_PeripheralSpoofState.EdidReadIntercepts++;
        
        if (monState->I2cAddressed && monState->I2cReadPhase) {
            // Return EDID byte at current offset
            if (monState->I2cCurrentOffset < monState->ShadowEdidSize) {
                regs->Rax = monState->ShadowEdid[monState->I2cCurrentOffset];
                monState->I2cCurrentOffset++;
            } else {
                regs->Rax = 0x00;
            }
        } else {
            regs->Rax = 0xFF; // NACK
        }
    }

    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
    return TRUE;
}

// ============================================================================
// Main Dispatch Entry (call from VM-exit / I/O / MMIO handlers)
// ============================================================================
BOOLEAN HicPeripheralSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason, UINT64 gpa, UINT16 port)
{
    if (!vcpu || !regs || !g_PeripheralSpoofState.Initialized) {
        return FALSE;
    }

    BOOLEAN handled = FALSE;

    switch (exitReason) {
        case VMX_EXIT_IO_INSTRUCTION: {
            UINT16 ioPort = port; // Would come from VMCS exit qualification
            UINT32 width = (regs->Rcx >> 16) & 0x3; // Access size
            BOOLEAN isWrite = (regs->Rcx & 1) != 0; // Direction
            
            if (ioPort == PCI_CONFIG_DATA_PORT) {
                handled = HicPeripheralSpoofHandlePciConfig(vcpu, regs, isWrite);
            } else if (ioPort >= 0x1000 && ioPort < 0x1100) { // SMBus/I2C range
                handled = HicPeripheralSpoofHandleEdid(vcpu, regs, isWrite, ioPort);
            }
            break;
        }
        
        case VMX_EXIT_EPT_VIOLATION:
        case VMX_EXIT_EPT_MISCONFIG: {
            // MMIO access - check if in GPU BAR range
            BOOLEAN isWrite = FALSE; // Determine from exit qualification
            handled = HicPeripheralSpoofHandleMmio(vcpu, regs, isWrite, gpa, 4);
            break;
        }
    }

    return handled;
}

// ============================================================================
// Coherence Validation: Peripheral Consistency
// ============================================================================
static NTSTATUS HicValidatePeripheralCoherence(PVCPU vcpu, PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) return STATUS_SUCCESS;

    // 1. GPU-Monitor Compatibility
    NTSTATUS status = HicValidateGpuMonitorCoherence(profile);
    if (!NT_SUCCESS(status)) return status;

    // 2. CPU-GPU Era Consistency
    // Check if GPU generation matches CPU generation
    BOOLEAN compatible = TRUE;
    
    // Legacy 2010: GTX 400/500 series (Fermi)
    if (profile->Era == HIC_ERA_LEGACY_2010) {
        if (profile->Gpu.PciDeviceId >= 0x1000) { // Kepler+
            KdPrint(("HIC Peripheral Validation: Legacy era with modern GPU (DID=0x%04X)\n", profile->Gpu.PciDeviceId));
            compatible = FALSE;
        }
        if (profile->Gpu.VideoMemoryMb > 2048) {
            compatible = FALSE;
        }
    }
    
    // Midrange 2015: GTX 900 series (Maxwell)
    if (profile->Era == HIC_ERA_MIDRANGE_2015) {
        if (profile->Gpu.PciDeviceId >= 0x1B00) { // Pascal+
            compatible = FALSE;
        }
        if (profile->Gpu.VideoMemoryMb > 8192) {
            compatible = FALSE;
        }
    }
    
    // High-End 2018: RTX 20 series (Turing)
    if (profile->Era == HIC_ERA_HIGH_END_2018) {
        if (profile->Gpu.PciDeviceId >= 0x2400) { // Ampere+
            compatible = FALSE;
        }
        if (profile->Gpu.VideoMemoryMb > 12288) {
            compatible = FALSE;
        }
    }
    
    // Modern 2022: RTX 30/40 series (Ampere/Ada)
    if (profile->Era >= HIC_ERA_MODERN_HIGH_END_2022) {
        if (profile->Gpu.PciDeviceId < 0x2200) { // Pre-Ampere
            KdPrint(("HIC Peripheral Validation: Modern era with legacy GPU (DID=0x%04X)\n", profile->Gpu.PciDeviceId));
            compatible = FALSE;
        }
        if (profile->Gpu.VideoMemoryMb < 8192) {
            compatible = FALSE;
        }
    }
    
    // Workstation 2020: Professional GPUs
    if (profile->Era == HIC_ERA_WORKSTATION_2020) {
        // Should be RTX A-series or Quadro
        if (profile->Gpu.PciSubsystemVendorId != 0x10DE && profile->Gpu.PciSubsystemVendorId != 0x1002) {
            compatible = FALSE;
        }
    }

    // 3. Monitor-GPU Compatibility (resolution/refresh)
    if (profile->Monitor.HActive > profile->Gpu.MaxResolutionWidth ||
        profile->Monitor.VActive > profile->Gpu.MaxResolutionHeight) {
        KdPrint(("HIC Peripheral Validation: Monitor resolution exceeds GPU max\n"));
        compatible = FALSE;
    }
    
    if (profile->Monitor.PreferredRefreshRateHz > profile->Gpu.MaxRefreshRateHz) {
        KdPrint(("HIC Peripheral Validation: Monitor refresh exceeds GPU max\n"));
        compatible = FALSE;
    }

    if (!compatible) {
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS HicValidateGpuMonitorCoherence(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) return STATUS_SUCCESS;

    // Cross-validate GPU and Monitor profiles match
    if (profile->Gpu.MaxResolutionWidth < profile->Monitor.HActive ||
        profile->Gpu.MaxResolutionHeight < profile->Monitor.VActive) {
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    // Check if GPU supports the required features for the monitor
    if (profile->Monitor.SupportsHdr && !profile->Gpu.SupportsHdr) {
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }
    
    if (profile->Monitor.SupportsDsc && !profile->Gpu.SupportsDsc) {
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// Fail-Closed Trigger
// ============================================================================
static VOID HicTriggerPeripheralFailClosed(PVCPU vcpu, UINT32 failureCode)
{
    g_PeripheralSpoofState.CoherenceViolations++;
    
    KdPrint(("HIC Peripheral Spoof: FAIL-CLOSED TRIGGERED (code=0x%X, vcpu=%u)\n",
             failureCode, vcpu ? vcpu->VcpuId : 0xFFFFFFFF));

    HwDiagEnterFailClosed("HIC Peripheral Spoof: Peripheral coherence violation");
}

// ============================================================================
// Public API: Configuration
// ============================================================================
NTSTATUS HicPeripheralSpoofSetTargetGpu(UINT32 bus, UINT32 device, UINT32 function)
{
    if (!g_PeripheralSpoofState.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    g_PeripheralSpoofState.TargetGpuBus = bus;
    g_PeripheralSpoofState.TargetGpuDevice = device;
    g_PeripheralSpoofState.TargetGpuFunction = function;
    
    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicPeripheralSpoofSetInterceptConfig(BOOLEAN pciConfig, BOOLEAN mmio, BOOLEAN edid)
{
    if (!g_PeripheralSpoofState.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    g_PeripheralSpoofState.InterceptPciConfig = pciConfig;
    g_PeripheralSpoofState.InterceptMmio = mmio;
    g_PeripheralSpoofState.InterceptEdid = edid;
    
    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: Statistics & Diagnostics
// ============================================================================
VOID HicPeripheralSpoofGetStatistics(
    OUT PUINT64 pciConfigReads,
    OUT PUINT64 pciConfigWrites,
    OUT PUINT64 mmioReads,
    OUT PUINT64 mmioWrites,
    OUT PUINT64 edidReads,
    OUT PUINT64 edidWrites,
    OUT PUINT64 coherenceViolations)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    if (pciConfigReads) *pciConfigReads = g_PeripheralSpoofState.PciConfigReadIntercepts;
    if (pciConfigWrites) *pciConfigWrites = g_PeripheralSpoofState.PciConfigWriteIntercepts;
    if (mmioReads) *mmioReads = g_PeripheralSpoofState.MmioReadIntercepts;
    if (mmioWrites) *mmioWrites = g_PeripheralSpoofState.MmioWriteIntercepts;
    if (edidReads) *edidReads = g_PeripheralSpoofState.EdidReadIntercepts;
    if (edidWrites) *edidWrites = g_PeripheralSpoofState.EdidWriteIntercepts;
    if (coherenceViolations) *coherenceViolations = g_PeripheralSpoofState.CoherenceViolations;
    
    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
}

VOID HicPeripheralSpoofDumpState(VOID)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PeripheralSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_GPU_STATE gpu = &g_PeripheralSpoofState.GpuState;
    PHIC_SHADOW_MONITOR_STATE mon = &g_PeripheralSpoofState.MonitorState;
    
    KdPrint(("=== HIC Peripheral Spoof State ===\n"));
    KdPrint(("  Initialized: %d, PCI Config: %d, MMIO: %d, EDID: %d\n",
             g_PeripheralSpoofState.Initialized,
             g_PeripheralSpoofState.InterceptPciConfig,
             g_PeripheralSpoofState.InterceptMmio,
             g_PeripheralSpoofState.InterceptEdid));
    KdPrint(("  Target GPU: %u:%u:%u\n",
             g_PeripheralSpoofState.TargetGpuBus,
             g_PeripheralSpoofState.TargetGpuDevice,
             g_PeripheralSpoofState.TargetGpuFunction));
    KdPrint(("  GPU Shadow: Synced=%d, Era=%d, ConfigInit=%d, CachedEntries=%u\n",
             gpu->ProfileSynced, gpu->CurrentEra, gpu->ConfigSpaceInitialized, gpu->CachedConfigCount));
    if (gpu->ConfigSpaceInitialized) {
        KdPrint(("    VID=0x%04X, DID=0x%04X, Rev=0x%02X, Class=%02X%02X%02X\n",
                 *(UINT16*)(gpu->ShadowConfigSpace + PCI_CONFIG_VENDOR_ID),
                 *(UINT16*)(gpu->ShadowConfigSpace + PCI_CONFIG_DEVICE_ID),
                 gpu->ShadowConfigSpace[PCI_CONFIG_REVISION_ID],
                 gpu->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 2],
                 gpu->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 1],
                 gpu->ShadowConfigSpace[PCI_CONFIG_CLASS_CODE + 0]));
    }
    KdPrint(("  Monitor Shadow: Synced=%d, Era=%d, EDIDInit=%d, Size=%u\n",
             mon->ProfileSynced, mon->CurrentEra, mon->EdidInitialized, mon->ShadowEdidSize));
    if (mon->EdidInitialized) {
        KdPrint(("    %ux%u@%uHz, PixClk=%uKHz\n",
                 mon->EmulatedHActive, mon->EmulatedVActive,
                 mon->EmulatedRefreshRateHz, mon->EmulatedPixelClockKhz));
    }
    KdPrint(("  Stats: PCI-R/W=%llu/%llu, MMIO-R/W=%llu/%llu, EDID-R/W=%llu/%llu, Violations=%llu\n",
             g_PeripheralSpoofState.PciConfigReadIntercepts,
             g_PeripheralSpoofState.PciConfigWriteIntercepts,
             g_PeripheralSpoofState.MmioReadIntercepts,
             g_PeripheralSpoofState.MmioWriteIntercepts,
             g_PeripheralSpoofState.EdidReadIntercepts,
             g_PeripheralSpoofState.EdidWriteIntercepts,
             g_PeripheralSpoofState.CoherenceViolations));
    
    KeReleaseSpinLock(&g_PeripheralSpoofState.GlobalLock, oldIrql);
}

// Implementation wrapper functions for hardware_identity.c integration
NTSTATUS HicPeripheralSpoofGlobalInit_Impl(VOID)
{
    return HicPeripheralSpoofGlobalInit();
}

VOID HicPeripheralSpoofGlobalCleanup_Impl(VOID)
{
    HicPeripheralSpoofGlobalCleanup();
}

NTSTATUS HicPeripheralSpoofSyncProfile_Impl(VOID)
{
    return HicPeripheralSpoofSyncProfile();
}

BOOLEAN HicPeripheralSpoofDispatch_Impl(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason, UINT64 gpa, UINT16 port)
{
    return HicPeripheralSpoofDispatch(vcpu, regs, exitReason, gpa, port);
}

#endif