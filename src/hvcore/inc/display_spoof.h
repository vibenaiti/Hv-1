// ============================================================================

// I2C/SMBus interception + EDID injection coherent with Hardware Profile
// ============================================================================
#pragma once
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// I2C/SMBus Interception
// -----------------------------------------------------------------------------
typedef enum _DISPLAY_BUS_TYPE {
    DISPLAY_BUS_I2C     = 0,  // Standard I2C (DDC/CI)
    DISPLAY_BUS_SMBUS   = 1,  // SMBus (EDID read via DDC)
    DISPLAY_BUS_DP_AUX  = 2,  // DisplayPort AUX channel
    DISPLAY_BUS_HDMI    = 3,  // HDMI DDC
} DISPLAY_BUS_TYPE;

typedef struct _DISPLAY_EDID_INTERCEPT {
    // Target identification
    UINT16  PciVendorId;          // GPU vendor
    UINT16  PciDeviceId;          // GPU device
    UINT8   BusNumber;            // I2C/SMBus bus number
    UINT8   SlaveAddress;         // 7-bit address (typically 0x50 for EDID)
    DISPLAY_BUS_TYPE BusType;

    // Interception state
    BOOLEAN InterceptActive;
    BOOLEAN EdidInjected;
    UINT8   InjectedEdid[HIC_EDID_SIZE];
    UINT32  InjectedEdidSize;

    // Original EDID (for passthrough/logging)
    UINT8   OriginalEdid[HIC_EDID_SIZE];
    UINT32  OriginalEdidSize;

    // Timing
    UINT64  LastInterceptTimestamp;
    UINT64  InterceptCount;

    // Callbacks
    PVOID   ReadCallback;
    PVOID   WriteCallback;
} DISPLAY_EDID_INTERCEPT, *PDISPLAY_EDID_INTERCEPT;

// -----------------------------------------------------------------------------
// EDID Generator/Validator
// -----------------------------------------------------------------------------
typedef struct _EDID_GENERATOR_CONFIG {
    // Display parameters (from HIC_MONITOR_PROFILE)
    UINT32  HorizontalSizeMm;
    UINT32  VerticalSizeMm;
    UINT32  HActive;
    UINT32  VActive;
    UINT32  RefreshRateHz;
    UINT32  PixelClockKhz;
    UINT32  HBlanking;
    UINT32  VBlanking;
    UINT32  HSyncOffset;
    UINT32  HSyncPulseWidth;
    UINT32  VSyncOffset;
    UINT32  VSyncPulseWidth;
    UINT32  Flags;                // Sync polarity, interlace, stereo
    UINT32  ColorDepth;           // 8, 10, 12, 16 bpc
    BOOLEAN SupportsHdr;
    BOOLEAN SupportsDsc;
    BOOLEAN IsDigital;

    // Manufacturer info
    CHAR    ManufacturerId[4];    // 3-char + null
    CHAR    ProductCode[16];
    CHAR    SerialNumber[16];
    UINT32  ManufactureWeek;
    UINT32  ManufactureYear;      // 1990 + year

    // Extension blocks
    BOOLEAN IncludeCea861;        // CEA-861 extension (HDMI)
    BOOLEAN IncludeDisplayId;     // DisplayID extension (DP)
} EDID_GENERATOR_CONFIG, *PEDID_GENERATOR_CONFIG;

// -----------------------------------------------------------------------------
// GPU Display Path Interception (DXGKRNL / VidPn)
// -----------------------------------------------------------------------------
typedef struct _GPU_DISPLAY_INTERCEPT {
    // Target GPU (from profile)
    UINT16  PciVendorId;
    UINT16  PciDeviceId;
    UINT8   PciRevisionId;

    // Interception points
    BOOLEAN InterceptQueryTargetModes;    // DxgkDdiQueryTargetModes
    BOOLEAN InterceptGetEdid;             // DxgkDdiGetEdid / I2C read
    BOOLEAN InterceptSetVidPnSourceAddress;
    BOOLEAN InterceptGetChildStatus;      // DxgkDdiGetChildStatus
    BOOLEAN InterceptControlInterrupt;    // DxgkDdiControlInterrupt

    // State
    BOOLEAN Active;
    UINT64  InterceptCount;

    // Coherence: ensure injected modes match HIC profile
    PHIC_MONITOR_PROFILE CoherentProfile;
} GPU_DISPLAY_INTERCEPT, *PGPU_DISPLAY_INTERCEPT;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

// EDID Generation
NTSTATUS DisplayEdidGenerate(PEDID_GENERATOR_CONFIG config, PUINT8 outEdid, PUINT32 outSize);
NTSTATUS DisplayEdidValidate(PUINT8 edidData, UINT32 size, PBOOLEAN outValid, PCHAR outError, UINT32 errorSize);
NTSTATUS DisplayEdidParse(PUINT8 edidData, UINT32 size, PHIC_MONITOR_PROFILE outMonitor);

// I2C/SMBus Interception
NTSTATUS DisplayEdidInterceptInit(PDISPLAY_EDID_INTERCEPT intercept, PHIC_MONITOR_PROFILE profile);
VOID     DisplayEdidInterceptCleanup(PDISPLAY_EDID_INTERCEPT intercept);
NTSTATUS DisplayEdidInterceptEnable(PDISPLAY_EDID_INTERCEPT intercept);
VOID     DisplayEdidInterceptDisable(PDISPLAY_EDID_INTERCEPT intercept);
NTSTATUS DisplayEdidInterceptRead(PDISPLAY_EDID_INTERCEPT intercept, UINT8 offset, PUINT8 buffer, UINT32 size);
NTSTATUS DisplayEdidInterceptWrite(PDISPLAY_EDID_INTERCEPT intercept, UINT8 offset, PUINT8 buffer, UINT32 size);

// GPU Display Path (DXGKRNL)
NTSTATUS DisplayGpuInterceptInit(PGPU_DISPLAY_INTERCEPT intercept, PHIC_GPU_PROFILE gpuProfile, PHIC_MONITOR_PROFILE monitorProfile);
VOID     DisplayGpuInterceptCleanup(PGPU_DISPLAY_INTERCEPT intercept);
NTSTATUS DisplayGpuInterceptEnable(PGPU_DISPLAY_INTERCEPT intercept);
VOID     DisplayGpuInterceptDisable(PGPU_DISPLAY_INTERCEPT intercept);

// Coherence Check
NTSTATUS DisplayCheckCoherence(PHIC_GPU_PROFILE gpu, PHIC_MONITOR_PROFILE monitor, PBOOLEAN outCoherent, PCHAR outDetails, UINT32 detailsSize);

// Statistics
VOID DisplayGetStatistics(PUINT64 edidIntercepts, PUINT64 gpuIntercepts, PUINT64 coherenceFailures);
VOID DisplayResetStatistics(VOID);

#if defined(__cplusplus)
}
#endif