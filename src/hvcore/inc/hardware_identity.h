// ============================================================================
// Core Memory Model: Hardware Identity Engine — Public API
// ============================================================================
#pragma once

#include <ntddk.h>
#include "core/hvcore_types.h"
#include "abi/hvlab_ioctl.h"

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------
#define HIC_MAX_PROFILES            16
#define HIC_EDID_SIZE               128
#define HIC_MAX_COORDINATES         16
#define HIC_MAX_PATH_DEPTH          8
#define HIC_MAX_COORDINATE_LEN      32
#define HIC_MAX_ERROR_LEN           64
#define HIC_MAX_CHECKS              32

#define HIC_CHECK_MAX               6

// -----------------------------------------------------------------------------
// Enums
// -----------------------------------------------------------------------------
typedef enum _HIC_HARDWARE_ERA {
    HIC_ERA_LEGACY_2010         = 0,
    HIC_ERA_MIDRANGE_2015       = 1,
    HIC_ERA_HIGH_END_2018       = 2,
    HIC_ERA_MODERN_HIGH_END_2022 = 3,
    HIC_ERA_WORKSTATION_2020    = 4,
    HIC_ERA_LAPTOP_2021         = 5,
    HIC_ERA_UNKNOWN             = 0xFE,
    HIC_ERA_CUSTOM              = 0xFF,
} HIC_HARDWARE_ERA;

typedef enum _HIC_COHERENCE_CHECK {
    HIC_CHECK_CPU_GPU_COMPATIBLE      = 0,
    HIC_CHECK_GPU_MONITOR_COMPATIBLE  = 1,
    HIC_CHECK_CPU_NETWORK_COMPATIBLE  = 2,
    HIC_CHECK_ERA_CONSISTENT          = 3,
    HIC_CHECK_TIMING_CONSISTENT       = 4,
    HIC_CHECK_POWER_CONSISTENT        = 5,
} HIC_COHERENCE_CHECK;

typedef enum _HVP_IDENTITY_STATUS {
    HVP_IDENTITY_OK       = 0,
    HVP_IDENTITY_NOT_FOUND = 1,
    HVP_IDENTITY_ERROR    = 2,
} HVP_IDENTITY_STATUS;

// -----------------------------------------------------------------------------
// Profile Structures
// -----------------------------------------------------------------------------
typedef struct _HIC_CPU_PROFILE {
    CHAR BrandString[48];
    CHAR VendorString[12];
    UINT8 Family;
    UINT8 Model;
    UINT8 Stepping;
    UINT32 LogicalProcessors;
    UINT32 ClflushLineSize;
    UINT32 FeatureFlagsEdx;
    UINT32 FeatureFlagsEcx;
    UINT32 FeatureFlagsEcx7_0;
    UINT64 TscFrequencyHz;
    UINT32 BaseFrequencyMHz;
    UINT32 MaxTurboFrequencyMHz;
    UINT32 TdpWatts;
    UINT32 L1DataCacheKb;
    UINT32 L1InstructionCacheKb;
    UINT32 L2CacheKb;
    UINT32 L3CacheKb;
} HIC_CPU_PROFILE, *PHIC_CPU_PROFILE;

typedef struct _HIC_GPU_PROFILE {
    CHAR VendorString[64];
    CHAR DeviceId[16];
    CHAR VendorId[8];
    UINT32 VideoMemoryMb;
    UINT32 CoreClockMhz;
    UINT32 MemoryClockMhz;
    UINT32 CudaCores;
    UINT32 TensorCores;
    UINT32 RtCores;
    UINT32 MaxResolutionWidth;
    UINT32 MaxResolutionHeight;
    UINT32 MaxRefreshRateHz;
    UINT32 PciVendorId;
    UINT32 PciDeviceId;
    BOOLEAN SupportsDp20;
    BOOLEAN SupportsHdmi21;
    BOOLEAN SupportsGsync;
    BOOLEAN SupportsDsc;
} HIC_GPU_PROFILE, *PHIC_GPU_PROFILE;

typedef struct _HIC_MONITOR_PROFILE {
    CHAR ManufacturerId[4];
    CHAR ProductCode[16];
    CHAR SerialNumber[16];
    UINT16 ManufactureWeek;
    UINT16 ManufactureYear;
    UINT8 EdidVersion;
    UINT8 EdidRevision;
    UINT32 HActive;
    UINT32 VActive;
    UINT32 HBlanking;
    UINT32 VBlanking;
    UINT32 HSyncOffset;
    UINT32 HSyncPulseWidth;
    UINT32 VSyncOffset;
    UINT32 VSyncPulseWidth;
    UINT32 HImageSizeMm;
    UINT32 VImageSizeMm;
    UINT32 HBorder;
    UINT32 VBorder;
    UINT8 Flags;
    UINT32 PixelClockKhz;
    UINT32 PreferredRefreshRateHz;
    UINT32 MaxSupportedRefreshHz;
    BOOLEAN IsDigital;
    BOOLEAN SupportsDsc;
    BOOLEAN SupportsHdr;
    UINT8 SupportedColorDepths;
    UINT8 ExtensionBlockCount;
    UINT8 RawEdid[HIC_EDID_SIZE];
    UINT32 RawEdidSize;
    BOOLEAN Valid;
} HIC_MONITOR_PROFILE, *PHIC_MONITOR_PROFILE;

typedef struct _HIC_NETWORK_PROFILE {
    UINT8 MacAddress[6];
    CHAR OuiString[8];
    CHAR VendorName[64];
    UINT8 TtlDefault;
    UINT16 TcpWindowSize;
    UINT16 TcpMss;
    UINT16 Mtu;
    UINT8 TcpWindowScale;
    BOOLEAN TcpSackPermitted;
    BOOLEAN TcpTimestamps;
    UINT8 OsFingerprintClass;
    CHAR OsVersionString[32];
    BOOLEAN IsWireless;
    UINT32 LinkSpeedMbps;
} HIC_NETWORK_PROFILE, *PHIC_NETWORK_PROFILE;

typedef struct _HIC_HARDWARE_PROFILE {
    CHAR ProfileName[64];
    CHAR Description[256];
    HIC_HARDWARE_ERA Era;
    UINT32 ProfileVersion;
    UINT64 CreatedTimestamp;

    HIC_CPU_PROFILE Cpu;
    HIC_GPU_PROFILE Gpu;
    HIC_MONITOR_PROFILE Monitor;
    HIC_NETWORK_PROFILE Network;

    // SMBIOS fields
    CHAR SmbiosSystemManufacturer[64];
    CHAR SmbiosSystemProductName[64];
    CHAR SmbiosSystemVersion[32];
    CHAR SmbiosBoardManufacturer[64];
    CHAR SmbiosBoardProduct[64];
    CHAR SmbiosChassisManufacturer[64];
    CHAR SmbiosChassisType[8];
    UINT8 SmbiosUuid[16];

    // Coherence
    BOOLEAN IsCoherent;
    CHAR CoherenceErrors[512];
} HIC_HARDWARE_PROFILE, *PHIC_HARDWARE_PROFILE;

// -----------------------------------------------------------------------------
// Network Intercept Configuration
// -----------------------------------------------------------------------------
typedef struct _HIC_NETWORK_INTERCEPT_CONFIG {
    BOOLEAN InterceptOidQuery;
    BOOLEAN InterceptOidSet;
    UINT32 OidMacAddress;
    UINT32 OidPermanentAddress;
    UINT32 OidLinkSpeed;
    UINT32 OidMediaConnectStatus;
    UINT32 OidVendorDescription;
    UINT32 OidDriverVersion;
    BOOLEAN InterceptTcpParameters;
    BOOLEAN InterceptIpParameters;
} HIC_NETWORK_INTERCEPT_CONFIG, *PHIC_NETWORK_INTERCEPT_CONFIG;

// -----------------------------------------------------------------------------
// Validation Results
// -----------------------------------------------------------------------------
typedef struct _HIC_COHERENCE_RESULT {
    HIC_COHERENCE_CHECK CheckId;
    BOOLEAN Passed;
    double Score;
    CHAR Details[256];
} HIC_COHERENCE_RESULT, *PHIC_COHERENCE_RESULT;

// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
typedef struct _HIC_GLOBAL_STATE {
    BOOLEAN Initialized;
    KSPIN_LOCK GlobalLock;

    HIC_HARDWARE_PROFILE Profiles[HIC_MAX_PROFILES];
    UINT32 ProfileCount;
    UINT32 ActiveProfileIndex;
    BOOLEAN ProfileActive;

    HIC_NETWORK_INTERCEPT_CONFIG NetworkIntercept;
    BOOLEAN EdidInterceptActive;
    BOOLEAN SmbiosInterceptActive;

    HIC_COHERENCE_RESULT LastValidation[HIC_CHECK_MAX];
    BOOLEAN ValidationRunning;
    UINT64 LastValidationTimestamp;

    // Statistics
    UINT64 MacIntercepts;
    UINT64 EdidIntercepts;
    UINT64 SmbiosIntercepts;
    UINT64 TcpParamIntercepts;
    UINT64 CoherenceFailures;

    // Integration flags
    BOOLEAN SecurityEmulationIntegrated;
    BOOLEAN TimingCompIntegrated;
    BOOLEAN ResilienceIntegrated;
} HIC_GLOBAL_STATE, *PHIC_GLOBAL_STATE;

extern HIC_GLOBAL_STATE g_HicState;

// -----------------------------------------------------------------------------
// Core Lifecycle
// -----------------------------------------------------------------------------
NTSTATUS HicInit(VOID);
VOID HicCleanup(VOID);

// -----------------------------------------------------------------------------
// Profile Management
// -----------------------------------------------------------------------------
NTSTATUS HicCreateProfile(HIC_HARDWARE_ERA era, PHIC_HARDWARE_PROFILE* outProfile);
NTSTATUS HicLoadProfile(HIC_HARDWARE_ERA era);
NTSTATUS HicUnloadProfile(VOID);
NTSTATUS HicSetActiveProfile(UINT32 index);
PHIC_HARDWARE_PROFILE HicGetActiveProfile(VOID);
HIC_HARDWARE_ERA HicGetActiveEra(VOID);

// Component accessors
PHIC_CPU_PROFILE HicGetCpuProfile(VOID);
PHIC_GPU_PROFILE HicGetGpuProfile(VOID);
PHIC_MONITOR_PROFILE HicGetMonitorProfile(VOID);
PHIC_NETWORK_PROFILE HicGetNetworkProfile(VOID);

// Disk identity helpers for cross-driver storage-filter spoofing.
NTSTATUS HicGenerateDiskSerial(HIC_HARDWARE_ERA era, PCHAR outSerial, SIZE_T outLen);
NTSTATUS HicInstallDiskIntercepts(VOID);
VOID HicRemoveDiskIntercepts(VOID);

VOID HicGetMsrRulesForEra(
    _In_ HIC_HARDWARE_ERA era,
    _Out_writes_(HVLAB_IDENTITY_MAX_MSR_RULES) HVLAB_IDENTITY_MSR_RULE* rules,
    _Out_ PULONG ruleCount);

// -----------------------------------------------------------------------------
// EDID Engine
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateEdid(PHIC_MONITOR_PROFILE monitor, PUINT8 outEdid, PUINT32 outSize);
NTSTATUS HicParseEdid(PUINT8 edidData, UINT32 size, PHIC_MONITOR_PROFILE outMonitor);
NTSTATUS HicInterceptEdidRead(PUINT8* buffer, PUINT32 bufferSize);
NTSTATUS HicInstallEdidIntercept(VOID);
VOID HicRemoveEdidIntercept(VOID);

// -----------------------------------------------------------------------------
// Network Engine
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateMacAddress(PHIC_NETWORK_PROFILE network, PUINT8 outMac);
NTSTATUS HicInterceptMacRead(PUINT8* buffer, PUINT32 bufferSize);
NTSTATUS HicInterceptTcpParameters(PVOID tcpParams);
NTSTATUS HicInterceptDhcpPacket(PVOID packet, PUINT32 packetSize);
NTSTATUS HicInstallNetworkIntercepts(VOID);
VOID HicRemoveNetworkIntercepts(VOID);

// -----------------------------------------------------------------------------
// SMBIOS Integration
// -----------------------------------------------------------------------------
NTSTATUS HicUpdateSmbiosFromProfile(PHIC_HARDWARE_PROFILE profile);
NTSTATUS HicInterceptSmbiosRead(UINT32 tableType, PVOID* buffer, PUINT32 size);

// -----------------------------------------------------------------------------
// Coherence Validation
// -----------------------------------------------------------------------------
NTSTATUS HicValidateCoherence(PHIC_HARDWARE_PROFILE profile);
NTSTATUS HicRunFullValidation(VOID);
BOOLEAN HicIsProfileCoherent(PHIC_HARDWARE_PROFILE profile);
VOID HicGetValidationResults(PHIC_COHERENCE_RESULT outResults, PUINT32 count);

// -----------------------------------------------------------------------------
// Statistics
// -----------------------------------------------------------------------------
VOID HicGetStatistics(PUINT64 macIntercepts, PUINT64 edidIntercepts,
                       PUINT64 smbiosIntercepts, PUINT64 tcpIntercepts, PUINT64 failures);
VOID HicResetStatistics(VOID);

// -----------------------------------------------------------------------------
// Integration Callbacks
// -----------------------------------------------------------------------------
VOID HicOnTimingCompensation(PVCPU vcpu, UINT64 expected, UINT64 actual);
VOID HicOnSecurityEmulationGap(PCHAR description, double severity);
VOID HicOnResilienceThrottle(UINT32 level);

// -----------------------------------------------------------------------------
// Cross-Module Integration (forward declarations for peripheral/network/hypercall)
// -----------------------------------------------------------------------------
NTSTATUS HicPeripheralSpoofGlobalInit(VOID);
VOID HicPeripheralSpoofGlobalCleanup(VOID);
NTSTATUS HicPeripheralSpoofSyncProfile(VOID);
BOOLEAN HicPeripheralSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason, UINT64 gpa, UINT16 port);

NTSTATUS HicNetworkSpoofGlobalInit(VOID);
VOID HicNetworkSpoofGlobalCleanup(VOID);
NTSTATUS HicNetworkSpoofSyncProfile(VOID);
BOOLEAN HicNetworkSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context);

NTSTATUS HicHypercallGlobalInit(VOID);
VOID HicHypercallGlobalCleanup(VOID);
ULONG HicHypercallDispatch(PVCPU vcpu, PGUEST_REGS regs);