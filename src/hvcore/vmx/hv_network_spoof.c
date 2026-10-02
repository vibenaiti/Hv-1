// ============================================================================


// Hardware Profile Integration with Coherence Validation
// ============================================================================
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"
#include "hv_interceptor.h"
#include "hv_peripheral_spoof.h"
#include "vmm_transparency.h"
#include "hw_self_diagnostic.h"

// ============================================================================
// NDIS OID Definitions
// ============================================================================
#define OID_802_3_CURRENT_ADDRESS       0x01010102
#define OID_802_3_PERMANENT_ADDRESS     0x01010101
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_MAXIMUM_LIST_SIZE     0x01010104
#define OID_802_3_MAC_OPTIONS           0x01010105
#define OID_802_3_RCV_ERROR_ALIGNMENT   0x01020101
#define OID_802_3_XMIT_ONE_COLLISION    0x01020102
#define OID_802_3_XMIT_MORE_COLLISIONS  0x01020103
#define OID_802_3_XMIT_DEFERRED         0x01020104
#define OID_802_3_XMIT_MAX_COLLISIONS   0x01020105
#define OID_802_3_XMIT_UNDERFLOWS       0x01020106
#define OID_802_3_XMIT_LOST_CRS         0x01020107
#define OID_802_3_XMIT_LATE_COLLISIONS  0x01020108
#define OID_802_3_XMIT_EXCESSIVE_COL    0x01020109
#define OID_802_3_XMIT_SINGLE_COL       0x0102010A
#define OID_802_3_XMIT_MULTIPLE_COL     0x0102010B
#define OID_802_3_RCV_OVERFLOWS         0x0102010C
#define OID_802_3_RCV_CRC_ERRORS        0x0102010D
#define OID_802_3_RCV_ALIGNMENT_ERRORS  0x0102010E
#define OID_802_3_XMIT_HEARTBEAT_FAILURE 0x0102010F
#define OID_802_3_XMIT_TIMES_CRS_LOST   0x01020110
#define OID_802_3_XMIT_LATE_COLLISIONS  0x01020111

#define OID_GEN_MAC_OPTIONS             0x00010101
#define OID_GEN_MEDIA_CONNECT_STATUS    0x00010114
#define OID_GEN_MEDIA_IN_USE            0x00010103
#define OID_GEN_MAXIMUM_LOOKAHEAD       0x00010104
#define OID_GEN_MAXIMUM_FRAME_SIZE      0x00010105
#define OID_GEN_MAXIMUM_TOTAL_SIZE      0x00010106
#define OID_GEN_TRANSMIT_BUFFER_SPACE   0x00010107
#define OID_GEN_RECEIVE_BUFFER_SPACE    0x00010108
#define OID_GEN_TRANSMIT_BLOCK_SIZE     0x00010109
#define OID_GEN_RECEIVE_BLOCK_SIZE      0x0001010A
#define OID_GEN_VENDOR_ID               0x0001010A
#define OID_GEN_VENDOR_DESCRIPTION      0x0001010B
#define OID_GEN_DRIVER_VERSION          0x0001010C
#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010D
#define OID_GEN_CURRENT_LOOKAHEAD       0x0001010E
#define OID_GEN_LINK_SPEED              0x0001010F
#define OID_GEN_TRANSMIT_QUEUE_LENGTH   0x00010110
#define OID_GEN_MAXIMUM_SEND_PACKETS    0x00010111
#define OID_GEN_VENDOR_DRIVER_VERSION   0x00010112
#define OID_GEN_HARDWARE_STATUS         0x00010113
#define OID_GEN_MEDIA_SUPPORTED         0x00010114
#define OID_GEN_MEDIA_IN_USE            0x00010115
#define OID_GEN_MAXIMUM_TOTAL_SIZE      0x00010116
#define OID_GEN_MAC_ADDRESS             0x00010117
#define OID_GEN_MAX_LINK_SPEED          0x00010118
#define OID_GEN_XMIT_OK                 0x00020101
#define OID_GEN_RCV_OK                  0x00020102
#define OID_GEN_XMIT_ERROR              0x00020103
#define OID_GEN_RCV_ERROR               0x00020104
#define OID_GEN_RCV_NO_BUFFER           0x00020105
#define OID_GEN_DIRECTED_BYTES_XMIT     0x00020201
#define OID_GEN_DIRECTED_FRAMES_XMIT    0x00020202
#define OID_GEN_MULTICAST_BYTES_XMIT    0x00020203
#define OID_GEN_MULTICAST_FRAMES_XMIT   0x00020204
#define OID_GEN_BROADCAST_BYTES_XMIT    0x00020205
#define OID_GEN_BROADCAST_FRAMES_XMIT   0x00020206
#define OID_GEN_DIRECTED_BYTES_RCV      0x00020207
#define OID_GEN_DIRECTED_FRAMES_RCV     0x00020208
#define OID_GEN_MULTICAST_BYTES_RCV     0x00020209
#define OID_GEN_MULTICAST_FRAMES_RCV    0x0002020A
#define OID_GEN_BROADCAST_BYTES_RCV     0x0002020B
#define OID_GEN_BROADCAST_FRAMES_RCV    0x0002020C
#define OID_GEN_RCV_CRC_ERROR           0x0002020D
#define OID_GEN_TRANSMIT_QUEUE_LENGTH   0x0002020E
#define OID_GEN_GET_TIME_CAPS           0x0002020F
#define OID_GEN_GET_NETCARD_TIME        0x00020210
#define OID_GEN_NETCARD_LOAD            0x00020211
#define OID_GEN_DEVICE_PROFILE          0x00020212
#define OID_GEN_INIT_TIME_MS            0x00020213
#define OID_GEN_RESET_COUNTS            0x00020214
#define OID_GEN_MEDIA_SENSE_COUNTS      0x00020215
#define OID_GEN_FRIENDLY_NAME           0x00020216
#define OID_GEN_MINIPORT_INFO           0x00020217
#define OID_GEN_NDIS_RESERVED_1         0x00020218
#define OID_GEN_NDIS_RESERVED_2         0x00020219
#define OID_GEN_NDIS_RESERVED_3         0x0002021A
#define OID_GEN_NDIS_RESERVED_4         0x0002021B
#define OID_GEN_NDIS_RESERVED_5         0x0002021C
#define OID_GEN_NDIS_RESERVED_6         0x0002021D
#define OID_GEN_NDIS_RESERVED_7         0x0002021E
#define OID_GEN_NDIS_RESERVED_8         0x0002021F
#define OID_GEN_ENUMERATE_PORTS         0x00020220
#define OID_GEN_PORT_STATE              0x00020221
#define OID_GEN_PORT_AUTHENTICATION_PARAMETERS 0x00020222
#define OID_GEN_TIMEOUT_DPC_REQUEST_CAPABILITIES 0x00020223
#define OID_GEN_MACHINE_NAME            0x00020224
#define OID_GEN_RNDIS_CONFIG_PARAMETER  0x00020225
#define OID_GEN_VLAN_ID                 0x00020226
#define OID_GEN_RECEIVE_SCALE_CAPABILITIES 0x00020227
#define OID_GEN_RECEIVE_SCALE_PARAMETERS 0x00020228
#define OID_GEN_QOS_PARAMETERS          0x00020229
#define OID_GEN_QOS_CAPABILITIES        0x0002022A
#define OID_GEN_NDIS_RESERVED_9         0x0002022B
#define OID_GEN_NDIS_RESERVED_10        0x0002022C
#define OID_GEN_NDIS_RESERVED_11        0x0002022D
#define OID_GEN_NDIS_RESERVED_12        0x0002022E
#define OID_GEN_NDIS_RESERVED_13        0x0002022F
#define OID_GEN_NDIS_RESERVED_14        0x00020230
#define OID_GEN_NDIS_RESERVED_15        0x00020231
#define OID_GEN_NDIS_RESERVED_16        0x00020232
#define OID_GEN_NDIS_RESERVED_17        0x00020233
#define OID_GEN_NDIS_RESERVED_18        0x00020234
#define OID_GEN_NDIS_RESERVED_19        0x00020235
#define OID_GEN_NDIS_RESERVED_20        0x00020236
#define OID_GEN_NDIS_RESERVED_21        0x00020237
#define OID_GEN_NDIS_RESERVED_22        0x00020238
#define OID_GEN_NDIS_RESERVED_23        0x00020239
#define OID_GEN_NDIS_RESERVED_24        0x0002023A
#define OID_GEN_NDIS_RESERVED_25        0x0002023B
#define OID_GEN_NDIS_RESERVED_26        0x0002023C
#define OID_GEN_NDIS_RESERVED_27        0x0002023D
#define OID_GEN_NDIS_RESERVED_28        0x0002023E
#define OID_GEN_NDIS_RESERVED_29        0x0002023F
#define OID_GEN_NDIS_RESERVED_30        0x00020240

// ============================================================================
// TCP/IP Registry Paths (for parameter interception)
// ============================================================================
#define TCP_PARAM_REG_PATH          L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters"
#define TCPIP6_PARAM_REG_PATH       L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Tcpip6\\Parameters"

// ============================================================================
// Cached Network Parameter Entry
// ============================================================================
#define MAX_CACHED_NETWORK_PARAMS   64

typedef struct _HIC_CACHED_NETWORK_PARAM {
    UINT32  ParameterId;        // OID or registry parameter identifier
    UINT64  EmulatedValue;      // Value to return
    BOOLEAN IsString;           // TRUE if string value
    CHAR    StringValue[256];   // String buffer
    BOOLEAN Active;
} HIC_CACHED_NETWORK_PARAM, *PHIC_CACHED_NETWORK_PARAM;

// ============================================================================
// Shadow Network State
// ============================================================================
typedef struct _HIC_SHADOW_NETWORK_STATE {
    // MAC Addresses
    UINT8   CurrentMac[6];
    UINT8   PermanentMac[6];
    BOOLEAN MacInitialized;
    
    // TCP/IP Stack Parameters (Profile-driven)
    UINT8   TtlDefault;
    UINT16  TcpWindowSize;
    UINT16  TcpMss;
    UINT16  Mtu;
    UINT8   TcpWindowScale;
    BOOLEAN TcpSackPermitted;
    BOOLEAN TcpTimestamps;
    UINT32  TcpTimestampFreq;
    
    // Advanced Features
    BOOLEAN SupportsRss;
    BOOLEAN SupportsLso;
    BOOLEAN SupportsRsc;
    UINT32  RssIndirectionTableSize;
    
    // Link Properties
    UINT32  LinkSpeedMbps;
    BOOLEAN MediaConnected;
    BOOLEAN IsWireless;
    
    // Driver Info
    CHAR    VendorDescription[256];
    CHAR    DriverVersion[64];
    
    // Fast-path cache for OID/registry queries
    HIC_CACHED_NETWORK_PARAM CachedParams[MAX_CACHED_NETWORK_PARAMS];
    UINT32  CachedParamCount;
    
    // Profile reference
    HIC_HARDWARE_ERA CurrentEra;
    BOOLEAN ProfileSynced;
    
    // Statistics
    UINT64  MacReadIntercepts;
    UINT64  MacWriteIntercepts;
    UINT64  OidQueryIntercepts;
    UINT64  OidSetIntercepts;
    UINT64  TcpParamIntercepts;
    UINT64  RegistryIntercepts;
    UINT64  CoherenceViolations;
    
} HIC_SHADOW_NETWORK_STATE, *PHIC_SHADOW_NETWORK_STATE;

// ============================================================================

// ============================================================================
typedef struct _HIC_NETWORK_SPOOF_STATE {
    KSPIN_LOCK GlobalLock;
    BOOLEAN Initialized;
    
    HIC_SHADOW_NETWORK_STATE NetworkState;
    
    // Intercept Configuration
    BOOLEAN InterceptNdisOids;
    BOOLEAN InterceptTcpParameters;
    BOOLEAN InterceptIpParameters;
    BOOLEAN InterceptRegistry;
    BOOLEAN InterceptDhcp;
    
    // Target Adapter (for multi-adapter systems)
    CHAR    TargetAdapterName[64];
    BOOLEAN TargetAdapterSet;
    
} HIC_NETWORK_SPOOF_STATE, *PHIC_NETWORK_SPOOF_STATE;

static HIC_NETWORK_SPOOF_STATE g_NetworkSpoofState = {0};

// ============================================================================
// Era-Specific Network Fingerprint Profiles
// ============================================================================
typedef struct _HIC_ERA_NETWORK_FINGERPRINT {
    // Windows version class
    UINT32  OsFingerprintClass;
    
    // TCP/IP Stack Behavior
    UINT8   TtlDefault;                 // 64 (Linux/Unix), 128 (Windows), 255 (some embedded)
    UINT16  TcpWindowSize;              // Initial window
    UINT16  TcpMss;                     // MSS
    UINT16  Mtu;                        // MTU
    UINT8   TcpWindowScale;             // Window scaling shift count
    BOOLEAN TcpSackPermitted;           // SACK permitted
    BOOLEAN TcpTimestamps;              // Timestamps option
    UINT32  TcpTimestampFreq;           // Timestamp clock frequency (Hz)
    
    // TCP Options Order (for p0f-style fingerprinting)
    UINT8   TcpOptionsOrder[16];        // Order of options in SYN
    UINT32  TcpOptionsCount;
    
    // DHCP Behavior
    UINT8   DhcpClientId[64];
    UINT32  DhcpClientIdLen;
    UINT32  DhcpParameterRequestList[16];
    UINT32  DhcpParamCount;
    
    // Advanced
    BOOLEAN SupportsRss;
    BOOLEAN SupportsLso;
    BOOLEAN SupportsRsc;
    UINT32  RssIndirectionTableSize;
    
    // Link defaults
    UINT32  DefaultLinkSpeedMbps;
    BOOLEAN DefaultIsWireless;
    
} HIC_ERA_NETWORK_FINGERPRINT;

// Network fingerprints per era
static CONST HIC_ERA_NETWORK_FINGERPRINT g_EraNetworkFingerprints[] = {
    [HIC_ERA_LEGACY_2010] = {
        .OsFingerprintClass = 0x0A, // Windows 7
        .TtlDefault = 128,
        .TcpWindowSize = 8192,
        .TcpMss = 1460,
        .Mtu = 1500,
        .TcpWindowScale = 8,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 5,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3 }, // MSS, WScale, SACK, NOP, Timestamp
        .DhcpClientIdLen = 7,
        .DhcpClientId = "dhcpcd",
        .DhcpParamCount = 8,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 44, 46, 47 },
        .SupportsRss = FALSE,
        .SupportsLso = TRUE,
        .SupportsRsc = FALSE,
        .RssIndirectionTableSize = 0,
        .DefaultLinkSpeedMbps = 1000,
        .DefaultIsWireless = FALSE,
    },
    [HIC_ERA_MIDRANGE_2015] = {
        .OsFingerprintClass = 0x10, // Windows 10
        .TtlDefault = 128,
        .TcpWindowSize = 65535,
        .TcpMss = 1460,
        .Mtu = 1500,
        .TcpWindowScale = 8,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 6,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3, 5 }, // MSS, WScale, SACK, NOP, Timestamp, ECN
        .DhcpClientIdLen = 12,
        .DhcpClientId = "MSFT 5.0",
        .DhcpParamCount = 10,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 43, 44, 46, 47, 119 },
        .SupportsRss = TRUE,
        .SupportsLso = TRUE,
        .SupportsRsc = TRUE,
        .RssIndirectionTableSize = 128,
        .DefaultLinkSpeedMbps = 1000,
        .DefaultIsWireless = FALSE,
    },
    [HIC_ERA_HIGH_END_2018] = {
        .OsFingerprintClass = 0x11, // Windows 10 1809+
        .TtlDefault = 128,
        .TcpWindowSize = 65535,
        .TcpMss = 1460,
        .Mtu = 1500,
        .TcpWindowScale = 10,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 7,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3, 5, 14 }, // MSS, WScale, SACK, NOP, TS, ECN, TCP Fast Open
        .DhcpClientIdLen = 12,
        .DhcpClientId = "MSFT 5.0",
        .DhcpParamCount = 11,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 43, 44, 46, 47, 119, 121 },
        .SupportsRss = TRUE,
        .SupportsLso = TRUE,
        .SupportsRsc = TRUE,
        .RssIndirectionTableSize = 512,
        .DefaultLinkSpeedMbps = 10000,
        .DefaultIsWireless = FALSE,
    },
    [HIC_ERA_MODERN_HIGH_END_2022] = {
        .OsFingerprintClass = 0x12, // Windows 11
        .TtlDefault = 128,
        .TcpWindowSize = 65535,
        .TcpMss = 1460,
        .Mtu = 1500,
        .TcpWindowScale = 10,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 7,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3, 5, 14 },
        .DhcpClientIdLen = 12,
        .DhcpClientId = "MSFT 5.0",
        .DhcpParamCount = 12,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 43, 44, 46, 47, 119, 121, 249 },
        .SupportsRss = TRUE,
        .SupportsLso = TRUE,
        .SupportsRsc = TRUE,
        .RssIndirectionTableSize = 1024,
        .DefaultLinkSpeedMbps = 25000,
        .DefaultIsWireless = FALSE,
    },
    [HIC_ERA_WORKSTATION_2020] = {
        .OsFingerprintClass = 0x11, // Windows 10 Enterprise LTSC
        .TtlDefault = 128,
        .TcpWindowSize = 65535,
        .TcpMss = 1460,
        .Mtu = 9000, // Jumbo frames common in workstations
        .TcpWindowScale = 10,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 6,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3, 5 },
        .DhcpClientIdLen = 12,
        .DhcpClientId = "MSFT 5.0",
        .DhcpParamCount = 10,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 43, 44, 46, 47, 119 },
        .SupportsRss = TRUE,
        .SupportsLso = TRUE,
        .SupportsRsc = TRUE,
        .RssIndirectionTableSize = 1024,
        .DefaultLinkSpeedMbps = 10000,
        .DefaultIsWireless = FALSE,
    },
    [HIC_ERA_LAPTOP_2021] = {
        .OsFingerprintClass = 0x12, // Windows 11
        .TtlDefault = 128,
        .TcpWindowSize = 65535,
        .TcpMss = 1460,
        .Mtu = 1500,
        .TcpWindowScale = 10,
        .TcpSackPermitted = TRUE,
        .TcpTimestamps = TRUE,
        .TcpTimestampFreq = 1000,
        .TcpOptionsCount = 7,
        .TcpOptionsOrder = { 2, 4, 8, 1, 3, 5, 14 },
        .DhcpClientIdLen = 12,
        .DhcpClientId = "MSFT 5.0",
        .DhcpParamCount = 11,
        .DhcpParameterRequestList = { 1, 3, 6, 15, 33, 43, 44, 46, 47, 119, 121 },
        .SupportsRss = TRUE,
        .SupportsLso = TRUE,
        .SupportsRsc = TRUE,
        .RssIndirectionTableSize = 512,
        .DefaultLinkSpeedMbps = 1000,
        .DefaultIsWireless = TRUE,
    }
};

// ============================================================================
// Forward Declarations
// ============================================================================
static NTSTATUS HicInitializeNetworkShadowFromProfile(PHIC_SHADOW_NETWORK_STATE state, PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicPopulateNetworkCache(PHIC_HARDWARE_PROFILE profile);
static BOOLEAN HicHandleNdisOidQuery(PVCPU vcpu, PGUEST_REGS regs, UINT32 oid, PVOID buffer, UINT32 bufferSize, PUINT32 bytesNeeded);
static BOOLEAN HicHandleNdisOidSet(PVCPU vcpu, PGUEST_REGS regs, UINT32 oid, PVOID buffer, UINT32 bufferSize);
static BOOLEAN HicHandleTcpParameterQuery(PVCPU vcpu, PGUEST_REGS regs, UINT32 paramId, PVOID buffer, UINT32 bufferSize);
static BOOLEAN HicHandleRegistryQuery(PVCPU vcpu, PGUEST_REGS regs, PCWSTR keyPath, PCWSTR valueName, PVOID buffer, UINT32 bufferSize);
static NTSTATUS HicValidateNetworkCoherence(PVCPU vcpu, PHIC_HARDWARE_PROFILE profile);
static NTSTATUS HicValidateNetworkEraConsistency(PHIC_HARDWARE_PROFILE profile);
static VOID HicTriggerNetworkFailClosed(PVCPU vcpu, UINT32 failureCode);

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicNetworkSpoofGlobalInit(VOID)
{
    if (g_NetworkSpoofState.Initialized) {
        return STATUS_SUCCESS;
    }

    KdPrint(("HIC Network Spoof: Global initialization...\n"));

    KeInitializeSpinLock(&g_NetworkSpoofState.GlobalLock);
    
    RtlZeroMemory(&g_NetworkSpoofState, sizeof(HIC_NETWORK_SPOOF_STATE));
    KeInitializeSpinLock(&g_NetworkSpoofState.GlobalLock);
    
    // Default intercept configuration
    g_NetworkSpoofState.InterceptNdisOids = TRUE;
    g_NetworkSpoofState.InterceptTcpParameters = TRUE;
    g_NetworkSpoofState.InterceptIpParameters = TRUE;
    g_NetworkSpoofState.InterceptRegistry = TRUE;
    g_NetworkSpoofState.InterceptDhcp = TRUE;

    g_NetworkSpoofState.Initialized = TRUE;
    
    KdPrint(("HIC Network Spoof: Global init complete\n"));
    return STATUS_SUCCESS;
}

VOID HicNetworkSpoofGlobalCleanup(VOID)
{
    if (!g_NetworkSpoofState.Initialized) return;

    KdPrint(("HIC Network Spoof: Global cleanup...\n"));
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    RtlZeroMemory(&g_NetworkSpoofState.NetworkState, sizeof(HIC_SHADOW_NETWORK_STATE));
    
    g_NetworkSpoofState.Initialized = FALSE;
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
}

// ============================================================================
// Profile Synchronization - Network Shadow Initialization
// ============================================================================
static NTSTATUS HicInitializeNetworkShadowFromProfile(PHIC_SHADOW_NETWORK_STATE state, PHIC_HARDWARE_PROFILE profile)
{
    if (!state || !profile) return STATUS_INVALID_PARAMETER;

    KdPrint(("HIC Network Spoof: Initializing network shadow from profile '%s' (Era=%d)\n",
             profile->ProfileName, profile->Era));

    // ===== MAC Addresses =====
    // Use profile-defined MAC (OUI from profile + NIC-specific suffix)
    RtlCopyMemory(state->CurrentMac, profile->Network.MacAddress, 6);
    RtlCopyMemory(state->PermanentMac, profile->Network.MacAddress, 6);
    state->MacInitialized = TRUE;

    // ===== TCP/IP Stack Parameters =====
    // Use era-specific fingerprint as base, override with profile-specific values
    if (profile->Era < ARRAYSIZE(g_EraNetworkFingerprints)) {
        CONST HIC_ERA_NETWORK_FINGERPRINT* fp = &g_EraNetworkFingerprints[profile->Era];
        
        state->TtlDefault = fp->TtlDefault;
        state->TcpWindowSize = fp->TcpWindowSize;
        state->TcpMss = fp->TcpMss;
        state->Mtu = fp->Mtu;
        state->TcpWindowScale = fp->TcpWindowScale;
        state->TcpSackPermitted = fp->TcpSackPermitted;
        state->TcpTimestamps = fp->TcpTimestamps;
        state->TcpTimestampFreq = fp->TcpTimestampFreq;
        state->SupportsRss = fp->SupportsRss;
        state->SupportsLso = fp->SupportsLso;
        state->SupportsRsc = fp->SupportsRsc;
        state->RssIndirectionTableSize = fp->RssIndirectionTableSize;
        state->LinkSpeedMbps = fp->DefaultLinkSpeedMbps;
        state->IsWireless = fp->DefaultIsWireless;
        state->MediaConnected = TRUE;
    }

    // Override with profile-specific values if set
    if (profile->Network.TtlDefault != 0) state->TtlDefault = profile->Network.TtlDefault;
    if (profile->Network.TcpWindowSize != 0) state->TcpWindowSize = profile->Network.TcpWindowSize;
    if (profile->Network.TcpMss != 0) state->TcpMss = profile->Network.TcpMss;
    if (profile->Network.Mtu != 0) state->Mtu = profile->Network.Mtu;
    if (profile->Network.TcpWindowScale != 0) state->TcpWindowScale = profile->Network.TcpWindowScale;
    if (profile->Network.TcpSackPermitted) state->TcpSackPermitted = profile->Network.TcpSackPermitted;
    if (profile->Network.TcpTimestamps) state->TcpTimestamps = profile->Network.TcpTimestamps;
    if (profile->Network.TcpTimestampFreq != 0) state->TcpTimestampFreq = profile->Network.TcpTimestampFreq;
    if (profile->Network.LinkSpeedMbps != 0) state->LinkSpeedMbps = profile->Network.LinkSpeedMbps;
    state->IsWireless = profile->Network.IsWireless;

    // Driver Information
    RtlStringCchCopyA(state->VendorDescription, 256, profile->Network.VendorName);
    RtlStringCchCopyA(state->DriverVersion, 64, "1.0.0.0"); // Placeholder

    // Populate fast-path cache
    HicPopulateNetworkCache(profile);

    state->CurrentEra = profile->Era;
    state->ProfileSynced = TRUE;

    KdPrint(("HIC Network Spoof: Network shadow initialized (MAC=%02X:%02X:%02X:%02X:%02X:%02X, TTL=%u, Win=%u)\n",
             state->CurrentMac[0], state->CurrentMac[1], state->CurrentMac[2],
             state->CurrentMac[3], state->CurrentMac[4], state->CurrentMac[5],
             state->TtlDefault, state->TcpWindowSize));

    return STATUS_SUCCESS;
}

// ============================================================================
// Populate Fast-Path Cache for Network Parameters
// ============================================================================
static NTSTATUS HicPopulateNetworkCache(PHIC_HARDWARE_PROFILE profile)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);

    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    state->CachedParamCount = 0;

    #define CACHE_PARAM(id, val, str, strval) \
        do { \
            if (state->CachedParamCount < MAX_CACHED_NETWORK_PARAMS) { \
                state->CachedParams[state->CachedParamCount++] = (HIC_CACHED_NETWORK_PARAM){ \
                    .ParameterId = id, .EmulatedValue = val, .IsString = str, .Active = TRUE }; \
                if (str && strval) { \
                    RtlStringCchCopyA(state->CachedParams[state->CachedParamCount-1].StringValue, 256, strval); \
                } \
            } \
        } while(0)

    // NDIS OIDs
    CACHE_PARAM(OID_802_3_CURRENT_ADDRESS, 0, FALSE, NULL); // Handled specially (MAC array)
    CACHE_PARAM(OID_802_3_PERMANENT_ADDRESS, 0, FALSE, NULL);
    CACHE_PARAM(OID_GEN_MAC_ADDRESS, 0, FALSE, NULL);
    CACHE_PARAM(OID_GEN_LINK_SPEED, state->LinkSpeedMbps * 10000, FALSE, NULL); // 100bps units
    CACHE_PARAM(OID_GEN_MAX_LINK_SPEED, state->LinkSpeedMbps * 10000, FALSE, NULL);
    CACHE_PARAM(OID_GEN_MEDIA_CONNECT_STATUS, 0, FALSE, NULL); // Connected
    CACHE_PARAM(OID_GEN_VENDOR_DESCRIPTION, 0, TRUE, state->VendorDescription);
    CACHE_PARAM(OID_GEN_DRIVER_VERSION, 0, TRUE, state->DriverVersion);
    CACHE_PARAM(OID_GEN_VENDOR_DRIVER_VERSION, 0, TRUE, state->DriverVersion);
    CACHE_PARAM(OID_GEN_MAXIMUM_FRAME_SIZE, state->Mtu, FALSE, NULL);
    CACHE_PARAM(OID_GEN_MAXIMUM_TOTAL_SIZE, state->Mtu + 14, FALSE, NULL);
    CACHE_PARAM(OID_GEN_TRANSMIT_BUFFER_SPACE, state->Mtu * 16, FALSE, NULL);
    CACHE_PARAM(OID_GEN_RECEIVE_BUFFER_SPACE, state->Mtu * 16, FALSE, NULL);
    CACHE_PARAM(OID_GEN_CURRENT_PACKET_FILTER, 0x0000000F, FALSE, NULL); // Directed|Multicast|Broadcast|Promiscuous
    CACHE_PARAM(OID_GEN_HARDWARE_STATUS, 0, FALSE, NULL); // Ready
    CACHE_PARAM(OID_GEN_MEDIA_IN_USE, 0x0000000E, FALSE, NULL); // 802.3
    CACHE_PARAM(OID_GEN_MAXIMUM_LOOKAHEAD, state->Mtu, FALSE, NULL);

    // TCP/IP Parameters (Registry-style IDs)
    #define TCP_PARAM_TTL_DEFAULT          0x10001
    #define TCP_PARAM_TCP_WINDOW_SIZE      0x10002
    #define TCP_PARAM_TCP_MSS              0x10003
    #define TCP_PARAM_MTU                  0x10004
    #define TCP_PARAM_WINDOW_SCALE         0x10005
    #define TCP_PARAM_SACK_PERMITTED       0x10006
    #define TCP_PARAM_TIMESTAMPS           0x10007
    #define TCP_PARAM_TIMESTAMP_FREQ       0x10008
    #define TCP_PARAM_RSS_ENABLED          0x10009
    #define TCP_PARAM_LSO_ENABLED          0x1000A
    #define TCP_PARAM_RSC_ENABLED          0x1000B

    CACHE_PARAM(TCP_PARAM_TTL_DEFAULT, state->TtlDefault, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_TCP_WINDOW_SIZE, state->TcpWindowSize, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_TCP_MSS, state->TcpMss, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_MTU, state->Mtu, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_WINDOW_SCALE, state->TcpWindowScale, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_SACK_PERMITTED, state->TcpSackPermitted, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_TIMESTAMPS, state->TcpTimestamps, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_TIMESTAMP_FREQ, state->TcpTimestampFreq, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_RSS_ENABLED, state->SupportsRss, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_LSO_ENABLED, state->SupportsLso, FALSE, NULL);
    CACHE_PARAM(TCP_PARAM_RSC_ENABLED, state->SupportsRsc, FALSE, NULL);

    #undef CACHE_PARAM

    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: Sync Network Shadow to Active Profile
// ============================================================================
NTSTATUS HicNetworkSpoofSyncProfile(VOID)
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

    KdPrint(("HIC Network Spoof: Syncing network shadow to profile '%s'\n", profile->ProfileName));

    KIRQL oldIrql2;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql2);

    NTSTATUS status = HicInitializeNetworkShadowFromProfile(&g_NetworkSpoofState.NetworkState, profile);
    if (!NT_SUCCESS(status)) {
        KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql2);
        return status;
    }

    // Run coherence validation
    status = HicValidateNetworkCoherence(NULL, profile);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Network Spoof: COHERENCE VIOLATION on profile sync!\n"));
        g_NetworkSpoofState.NetworkState.CoherenceViolations++;
    }

    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql2);

    return STATUS_SUCCESS;
}

// ============================================================================
// NDIS OID Query Handler
// ============================================================================
BOOLEAN HicNetworkSpoofHandleNdisOidQuery(PVCPU vcpu, PGUEST_REGS regs, UINT32 oid, PVOID buffer, UINT32 bufferSize, PUINT32 bytesNeeded)
{
    if (!g_NetworkSpoofState.Initialized || 
        !g_NetworkSpoofState.InterceptNdisOids ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    PHIC_HARDWARE_PROFILE profile = NULL;
    if (!NT_SUCCESS(HicGetActiveProfileSafe(&profile)) || !profile) {
        return FALSE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    
    if (!state->ProfileSynced) {
        KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
        return FALSE;
    }

    state->OidQueryIntercepts++;

    // Fast path: check cache
    for (UINT32 i = 0; i < state->CachedParamCount; i++) {
        if (state->CachedParams[i].Active && state->CachedParams[i].ParameterId == oid) {
            if (state->CachedParams[i].IsString) {
                UINT32 len = (UINT32)strlen(state->CachedParams[i].StringValue) + 1;
                if (bytesNeeded) *bytesNeeded = len;
                if (buffer && bufferSize >= len) {
                    RtlCopyMemory(buffer, state->CachedParams[i].StringValue, len);
                }
            } else {
                if (bytesNeeded) *bytesNeeded = sizeof(UINT32);
                if (buffer && bufferSize >= sizeof(UINT32)) {
                    *(UINT32*)buffer = (UINT32)state->CachedParams[i].EmulatedValue;
                }
            }
            KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
            return TRUE;
        }
    }

    // Slow path: handle special OIDs
    BOOLEAN handled = FALSE;
    
    switch (oid) {
        case OID_802_3_CURRENT_ADDRESS:
        case OID_802_3_PERMANENT_ADDRESS:
        case OID_GEN_MAC_ADDRESS: {
            state->MacReadIntercepts++;
            if (bytesNeeded) *bytesNeeded = 6;
            if (buffer && bufferSize >= 6) {
                RtlCopyMemory(buffer, state->CurrentMac, 6);
            }
            handled = TRUE;
            break;
        }
        
        case OID_GEN_LINK_SPEED:
        case OID_GEN_MAX_LINK_SPEED: {
            if (bytesNeeded) *bytesNeeded = sizeof(ULONG);
            if (buffer && bufferSize >= sizeof(ULONG)) {
                *(ULONG*)buffer = state->LinkSpeedMbps * 10000; // 100bps units
            }
            handled = TRUE;
            break;
        }
        
        case OID_GEN_MEDIA_CONNECT_STATUS: {
            if (bytesNeeded) *bytesNeeded = sizeof(ULONG);
            if (buffer && bufferSize >= sizeof(ULONG)) {
                *(ULONG*)buffer = state->MediaConnected ? 0 : 1; // Connected=0, Disconnected=1
            }
            handled = TRUE;
            break;
        }
        
        case OID_GEN_VENDOR_DESCRIPTION: {
            if (bytesNeeded) *bytesNeeded = (UINT32)strlen(state->VendorDescription) + 1;
            if (buffer && bufferSize >= (UINT32)strlen(state->VendorDescription) + 1) {
                RtlCopyMemory(buffer, state->VendorDescription, strlen(state->VendorDescription) + 1);
            }
            handled = TRUE;
            break;
        }
        
        case OID_GEN_DRIVER_VERSION:
        case OID_GEN_VENDOR_DRIVER_VERSION: {
            if (bytesNeeded) *bytesNeeded = (UINT32)strlen(state->DriverVersion) + 1;
            if (buffer && bufferSize >= (UINT32)strlen(state->DriverVersion) + 1) {
                RtlCopyMemory(buffer, state->DriverVersion, strlen(state->DriverVersion) + 1);
            }
            handled = TRUE;
            break;
        }
        
        case OID_GEN_MAXIMUM_FRAME_SIZE: {
            if (bytesNeeded) *bytesNeeded = sizeof(ULONG);
            if (buffer && bufferSize >= sizeof(ULONG)) {
                *(ULONG*)buffer = state->Mtu;
            }
            handled = TRUE;
            break;
        }
    }

    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return handled;
}

// ============================================================================
// NDIS OID Set Handler
// ============================================================================
BOOLEAN HicNetworkSpoofHandleNdisOidSet(PVCPU vcpu, PGUEST_REGS regs, UINT32 oid, PVOID buffer, UINT32 bufferSize)
{
    if (!g_NetworkSpoofState.Initialized || 
        !g_NetworkSpoofState.InterceptNdisOids ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    state->OidSetIntercepts++;

    BOOLEAN handled = FALSE;
    
    switch (oid) {
        case OID_802_3_CURRENT_ADDRESS: {
            // Guest attempting to change MAC - validate against profile
            if (bufferSize == 6) {
                // Allow if it matches our OUI, otherwise reject
                UINT8* newMac = (UINT8*)buffer;
                if (newMac[0] == state->CurrentMac[0] && 
                    newMac[1] == state->CurrentMac[1] && 
                    newMac[2] == state->CurrentMac[2]) {
                    RtlCopyMemory(state->CurrentMac, newMac, 6);
                    handled = TRUE;
                } else {
                    // Reject MAC change that would break OUI coherence
                    KdPrint(("HIC Network Spoof: Rejected MAC change violating OUI\n"));
                    if (g_NetworkSpoofState.NetworkState.CoherenceViolations++ > 3) {
                        HicTriggerNetworkFailClosed(vcpu, HW_DIAG_FAIL_NETWORK_INCOHERENCE);
                    }
                }
            }
            break;
        }
        
        case OID_GEN_CURRENT_PACKET_FILTER: {
            // Allow packet filter changes (standard behavior)
            handled = TRUE;
            break;
        }
        
        case OID_GEN_MEDIA_CONNECT_STATUS: {
            if (bufferSize == sizeof(ULONG)) {
                state->MediaConnected = (*(ULONG*)buffer == 0);
                handled = TRUE;
            }
            break;
        }
    }

    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return handled;
}

// ============================================================================
// TCP/IP Parameter Query Handler (Registry/IOCTL interception)
// ============================================================================
BOOLEAN HicNetworkSpoofHandleTcpParameterQuery(PVCPU vcpu, PGUEST_REGS regs, UINT32 paramId, PVOID buffer, UINT32 bufferSize)
{
    if (!g_NetworkSpoofState.Initialized || 
        !g_NetworkSpoofState.InterceptTcpParameters ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    state->TcpParamIntercepts++;

    // Check cache
    for (UINT32 i = 0; i < state->CachedParamCount; i++) {
        if (state->CachedParams[i].Active && state->CachedParams[i].ParameterId == paramId) {
            if (buffer && bufferSize >= sizeof(UINT32)) {
                *(UINT32*)buffer = (UINT32)state->CachedParams[i].EmulatedValue;
            }
            KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
            return TRUE;
        }
    }

    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return FALSE;
}

// ============================================================================
// Registry Query Handler (for TCP/IP stack parameters)
// ============================================================================
BOOLEAN HicNetworkSpoofHandleRegistryQuery(PVCPU vcpu, PGUEST_REGS regs, PCWSTR keyPath, PCWSTR valueName, PVOID buffer, UINT32 bufferSize)
{
    if (!g_NetworkSpoofState.Initialized || 
        !g_NetworkSpoofState.InterceptRegistry ||
        !g_HicState.ProfileActive) {
        return FALSE;
    }

    // Check if this is a TCP/IP parameter registry path
    if (wcsstr(keyPath, L"Tcpip\\Parameters") || wcsstr(keyPath, L"Tcpip6\\Parameters")) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
        
        PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
        state->RegistryIntercepts++;

        // Map registry value names to our cached parameters
        UINT32 paramId = 0;
        BOOLEAN found = FALSE;
        
        if (wcscmp(valueName, L"DefaultTTL") == 0) {
            paramId = 0x10001;
            found = TRUE;
        } else if (wcscmp(valueName, L"TcpWindowSize") == 0) {
            paramId = 0x10002;
            found = TRUE;
        } else if (wcscmp(valueName, L"TcpMaxDataRetransmissions") == 0) {
            paramId = 0x1000C; // Extra parameter
            found = TRUE;
        } else if (wcscmp(valueName, L"EnablePMTUDiscovery") == 0) {
            paramId = 0x1000D;
            found = TRUE;
        } else if (wcscmp(valueName, L"EnablePMTUBHDetect") == 0) {
            paramId = 0x1000E;
            found = TRUE;
        } else if (wcscmp(valueName, L"Tcp1323Opts") == 0) {
            // Window scaling + timestamps
            paramId = 0x1000F;
            found = TRUE;
        } else if (wcscmp(valueName, L"SackOpts") == 0) {
            paramId = 0x10006;
            found = TRUE;
        } else if (wcscmp(valueName, L"TcpTimedWaitDelay") == 0) {
            paramId = 0x10010;
            found = TRUE;
        } else if (wcscmp(valueName, L"MaxUserPort") == 0) {
            paramId = 0x10011;
            found = TRUE;
        }

        if (found) {
            // Check cache for value
            for (UINT32 i = 0; i < state->CachedParamCount; i++) {
                if (state->CachedParams[i].Active && state->CachedParams[i].ParameterId == paramId) {
                    if (buffer && bufferSize >= sizeof(ULONG)) {
                        *(ULONG*)buffer = (ULONG)state->CachedParams[i].EmulatedValue;
                    }
                    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
                    return TRUE;
                }
            }
        }

        KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    }

    return FALSE;
}

// ============================================================================
// Main Dispatch Entry
// ============================================================================
BOOLEAN HicNetworkSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context)
{
    if (!vcpu || !regs || !g_NetworkSpoofState.Initialized) {
        return FALSE;
    }

    BOOLEAN handled = FALSE;

    switch (interceptType) {
        case 0: // NDIS OID Query
            handled = HicNetworkSpoofHandleNdisOidQuery(vcpu, regs, 
                (UINT32)context, NULL, 0, NULL);
            break;
            
        case 1: // NDIS OID Set
            handled = HicNetworkSpoofHandleNdisOidSet(vcpu, regs,
                (UINT32)context, NULL, 0);
            break;
            
        case 2: // TCP Parameter Query
            handled = HicNetworkSpoofHandleTcpParameterQuery(vcpu, regs,
                (UINT32)context, NULL, 0);
            break;
            
        case 3: // Registry Query
            // Context would be a structure with keyPath, valueName
            break;
            
        case 4: // DHCP Packet Intercept
            // For future DHCP fingerprinting
            break;
    }

    return handled;
}

// ============================================================================
// Coherence Validation: Network Consistency
// ============================================================================
static NTSTATUS HicValidateNetworkCoherence(PVCPU vcpu, PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) return STATUS_SUCCESS;

    NTSTATUS status = HicValidateNetworkEraConsistency(profile);
    return status;
}

static NTSTATUS HicValidateNetworkEraConsistency(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) return STATUS_SUCCESS;

    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    if (!state->ProfileSynced) return STATUS_SUCCESS;

    BOOLEAN consistent = TRUE;
    CHAR errorDetail[256] = {0};

    // 1. Validate TTL matches era
    if (profile->Era < ARRAYSIZE(g_EraNetworkFingerprints)) {
        CONST HIC_ERA_NETWORK_FINGERPRINT* fp = &g_EraNetworkFingerprints[profile->Era];
        
        if (state->TtlDefault != fp->TtlDefault) {
            RtlStringCchPrintfA(errorDetail, 256, "TTL mismatch: got %u, era expects %u", 
                                state->TtlDefault, fp->TtlDefault);
            consistent = FALSE;
        }
        
        // 2. Validate TCP Window Scale
        if (state->TcpWindowScale != fp->TcpWindowScale) {
            RtlStringCchPrintfA(errorDetail, 256, "Window Scale mismatch: got %u, era expects %u",
                                state->TcpWindowScale, fp->TcpWindowScale);
            consistent = FALSE;
        }
        
        // 3. Validate SACK/Timestamps
        if (state->TcpSackPermitted != fp->TcpSackPermitted ||
            state->TcpTimestamps != fp->TcpTimestamps) {
            RtlStringCchPrintfA(errorDetail, 256, "TCP Options mismatch: SACK=%d/%d, TS=%d/%d",
                                state->TcpSackPermitted, fp->TcpSackPermitted,
                                state->TcpTimestamps, fp->TcpTimestamps);
            consistent = FALSE;
        }
        
        // 4. Validate RSS/LSO/RSC support
        if (state->SupportsRss != fp->SupportsRss ||
            state->SupportsLso != fp->SupportsLso ||
            state->SupportsRsc != fp->SupportsRsc) {
            RtlStringCchPrintfA(errorDetail, 256, "Offload capabilities mismatch");
            consistent = FALSE;
        }
        
        // 5. Cross-check with OS Fingerprint Class
        if (profile->Network.OsFingerprintClass != fp->OsFingerprintClass) {
            RtlStringCchPrintfA(errorDetail, 256, "OS Fingerprint Class mismatch: profile=0x%X, era=0x%X",
                                profile->Network.OsFingerprintClass, fp->OsFingerprintClass);
            consistent = FALSE;
        }
        
        // 6. MAC OUI consistency
        if (profile->Network.OuiString[0] != 0) {
            // Parse OUI from profile
            UINT8 profileOui[3] = {0};
            if (sscanf(profile->Network.OuiString, "%02hhX:%02hhX:%02hhX", 
                       &profileOui[0], &profileOui[1], &profileOui[2]) == 3) {
                if (state->CurrentMac[0] != profileOui[0] ||
                    state->CurrentMac[1] != profileOui[1] ||
                    state->CurrentMac[2] != profileOui[2]) {
                    RtlStringCchPrintfA(errorDetail, 256, "MAC OUI mismatch with profile");
                    consistent = FALSE;
                }
            }
        }
    }

    if (!consistent) {
        KdPrint(("HIC Network Validation: %s\n", errorDetail));
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// Fail-Closed Trigger
// ============================================================================
static VOID HicTriggerNetworkFailClosed(PVCPU vcpu, UINT32 failureCode)
{
    g_NetworkSpoofState.NetworkState.CoherenceViolations++;
    
    KdPrint(("HIC Network Spoof: FAIL-CLOSED TRIGGERED (code=0x%X, vcpu=%u)\n",
             failureCode, vcpu ? vcpu->VcpuId : 0xFFFFFFFF));

    HwDiagEnterFailClosed("HIC Network Spoof: Network coherence violation");
}

// ============================================================================
// Public API: Configuration
// ============================================================================
NTSTATUS HicNetworkSpoofSetTargetAdapter(PCSTR adapterName)
{
    if (!g_NetworkSpoofState.Initialized || !adapterName) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    RtlStringCchCopyA(g_NetworkSpoofState.TargetAdapterName, 64, adapterName);
    g_NetworkSpoofState.TargetAdapterSet = TRUE;
    
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicNetworkSpoofSetInterceptConfig(BOOLEAN ndisOids, BOOLEAN tcpParams, BOOLEAN ipParams, BOOLEAN registry, BOOLEAN dhcp)
{
    if (!g_NetworkSpoofState.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    g_NetworkSpoofState.InterceptNdisOids = ndisOids;
    g_NetworkSpoofState.InterceptTcpParameters = tcpParams;
    g_NetworkSpoofState.InterceptIpParameters = ipParams;
    g_NetworkSpoofState.InterceptRegistry = registry;
    g_NetworkSpoofState.InterceptDhcp = dhcp;
    
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: MAC Address Override (for dynamic MAC rotation)
// ============================================================================
NTSTATUS HicNetworkSpoofSetMacAddress(PCUINT8 newMac)
{
    if (!g_NetworkSpoofState.Initialized || !newMac) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    RtlCopyMemory(state->CurrentMac, newMac, 6);
    
    // Update cache
    for (UINT32 i = 0; i < state->CachedParamCount; i++) {
        if (state->CachedParams[i].ParameterId == OID_802_3_CURRENT_ADDRESS ||
            state->CachedParams[i].ParameterId == OID_802_3_PERMANENT_ADDRESS ||
            state->CachedParams[i].ParameterId == OID_GEN_MAC_ADDRESS) {
            // MAC is handled specially, cache just marks it active
        }
    }
    
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API: Statistics & Diagnostics
// ============================================================================
VOID HicNetworkSpoofGetStatistics(
    OUT PUINT64 macReads,
    OUT PUINT64 macWrites,
    OUT PUINT64 oidQueries,
    OUT PUINT64 oidSets,
    OUT PUINT64 tcpParams,
    OUT PUINT64 registryQueries,
    OUT PUINT64 coherenceViolations)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    
    if (macReads) *macReads = state->MacReadIntercepts;
    if (macWrites) *macWrites = state->MacWriteIntercepts;
    if (oidQueries) *oidQueries = state->OidQueryIntercepts;
    if (oidSets) *oidSets = state->OidSetIntercepts;
    if (tcpParams) *tcpParams = state->TcpParamIntercepts;
    if (registryQueries) *registryQueries = state->RegistryIntercepts;
    if (coherenceViolations) *coherenceViolations = state->CoherenceViolations;
    
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
}

VOID HicNetworkSpoofDumpState(VOID)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetworkSpoofState.GlobalLock, &oldIrql);
    
    PHIC_SHADOW_NETWORK_STATE state = &g_NetworkSpoofState.NetworkState;
    
    KdPrint(("=== HIC Network Spoof State ===\n"));
    KdPrint(("  Initialized: %d, NDIS OIDs: %d, TCP Params: %d, Registry: %d, DHCP: %d\n",
             g_NetworkSpoofState.Initialized,
             g_NetworkSpoofState.InterceptNdisOids,
             g_NetworkSpoofState.InterceptTcpParameters,
             g_NetworkSpoofState.InterceptRegistry,
             g_NetworkSpoofState.InterceptDhcp));
    KdPrint(("  Target Adapter: %s (Set=%d)\n",
             g_NetworkSpoofState.TargetAdapterName,
             g_NetworkSpoofState.TargetAdapterSet));
    KdPrint(("  Network Shadow: Synced=%d, Era=%d, MACInit=%d, CachedParams=%u\n",
             state->ProfileSynced, state->CurrentEra, state->MacInitialized, state->CachedParamCount));
    if (state->MacInitialized) {
        KdPrint(("    MAC: %02X:%02X:%02X:%02X:%02X:%02X (Perm: %02X:%02X:%02X:%02X:%02X:%02X)\n",
                 state->CurrentMac[0], state->CurrentMac[1], state->CurrentMac[2],
                 state->CurrentMac[3], state->CurrentMac[4], state->CurrentMac[5],
                 state->PermanentMac[0], state->PermanentMac[1], state->PermanentMac[2],
                 state->PermanentMac[3], state->PermanentMac[4], state->PermanentMac[5]));
    }
    KdPrint(("    TCP/IP: TTL=%u, Win=%u, MSS=%u, MTU=%u, WScale=%u, SACK=%d, TS=%d, TSfreq=%u\n",
             state->TtlDefault, state->TcpWindowSize, state->TcpMss, state->Mtu,
             state->TcpWindowScale, state->TcpSackPermitted, state->TcpTimestamps, state->TcpTimestampFreq));
    KdPrint(("    Offloads: RSS=%d, LSO=%d, RSC=%d, RSS Table=%u\n",
             state->SupportsRss, state->SupportsLso, state->SupportsRsc, state->RssIndirectionTableSize));
    KdPrint(("    Link: %u Mbps, Wireless=%d, Connected=%d\n",
             state->LinkSpeedMbps, state->IsWireless, state->MediaConnected));
    KdPrint(("    Driver: %s, Ver=%s\n",
             state->VendorDescription, state->DriverVersion));
    KdPrint(("  Stats: MAC-R/W=%llu/%llu, OID-Q/S=%llu/%llu, TCP=%llu, Reg=%llu, Violations=%llu\n",
             state->MacReadIntercepts, state->MacWriteIntercepts,
             state->OidQueryIntercepts, state->OidSetIntercepts,
             state->TcpParamIntercepts, state->RegistryIntercepts,
             state->CoherenceViolations));
    
    KeReleaseSpinLock(&g_NetworkSpoofState.GlobalLock, oldIrql);
}

// ============================================================================
// Implementation wrapper functions for hardware_identity.c integration
// ============================================================================
NTSTATUS HicNetworkSpoofGlobalInit_Impl(VOID)
{
    return HicNetworkSpoofGlobalInit();
}

VOID HicNetworkSpoofGlobalCleanup_Impl(VOID)
{
    HicNetworkSpoofGlobalCleanup();
}

NTSTATUS HicNetworkSpoofSyncProfile_Impl(VOID)
{
    return HicNetworkSpoofSyncProfile();
}

BOOLEAN HicNetworkSpoofDispatch_Impl(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context)
{
    return HicNetworkSpoofDispatch(vcpu, regs, interceptType, context);
}

#endif