// ============================================================================
// network_coherence.h — Network Identity Coherence Engine

// ============================================================================
#pragma once
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Network Stack Fingerprint (p0f / nmap style)
// -----------------------------------------------------------------------------
typedef struct _NETWORK_TCP_FINGERPRINT {
    // IP Layer
    UINT8   IpTtlDefault;           // Initial TTL (64=Linux, 128=Windows, 255=Solaris)
    UINT8   IpTosDefault;           // Type of Service
    UINT16  IpIdBehavior;           // 0=incremental, 1=random, 2=zero
    BOOLEAN IpDfBit;                // Don't Fragment bit

    // TCP Layer
    UINT16  TcpWindowSize;          // Initial window (65535, 64240, 29200, etc.)
    UINT8   TcpWindowScale;         // Window scale option (0-14)
    UINT16  TcpMss;                 // Maximum Segment Size
    BOOLEAN TcpSackPermitted;       // SACK OK option
    BOOLEAN TcpTimestamps;          // Timestamps option
    UINT32  TcpTimestampFreq;       // Timestamp frequency (1000=1ms, 100=10ms)
    UINT8   TcpOptionsOrder[16];    // Option ordering fingerprint
    UINT8   TcpOptionsCount;

    // Advanced TCP
    BOOLEAN TcpEcnhide;             // ECN negotiation
    BOOLEAN TcpWScaleAlt;           // Alternative wscale
    UINT32  TcpQuirks;              // p0f quirks bitmask

    // OS Class
    UINT32  OsClass;                // 0=Windows 10/11, 1=Linux, 2=macOS, 3=BSD, 4=Other
    CHAR    OsVersionString[64];    // "Windows 11 Pro 22H2 (Build 22621)"
} NETWORK_TCP_FINGERPRINT, *PNETWORK_TCP_FINGERPRINT;

// -----------------------------------------------------------------------------
// DHCP Fingerprint
// -----------------------------------------------------------------------------
#define NETWORK_DHCP_MAX_PARAMS   16
#define NETWORK_DHCP_CLIENT_ID_MAX 64

typedef struct _NETWORK_DHCP_FINGERPRINT {
    UINT8   ClientId[NETWORK_DHCP_CLIENT_ID_MAX];
    UINT32  ClientIdLen;
    UINT32  ParameterRequestList[NETWORK_DHCP_MAX_PARAMS];
    UINT32  ParamCount;
    UINT32  MessageType;            // DISCOVER=1, REQUEST=3
    UINT32  ClientArchitecture;     // 0=Intel x86, 6=EFI x64, 7=EFI ARM64
    UINT32  ClientNdi;              // Network Device Identifier
    BOOLEAN RapidCommit;
    BOOLEAN BroadcastFlag;
} NETWORK_DHCP_FINGERPRINT, *PNETWORK_DHCP_FINGERPRINT;

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
typedef struct _NETWORK_INTERFACE_SPOOF {
    // Target adapter (from profile)
    CHAR    AdapterName[64];
    CHAR    AdapterDescription[128];
    UINT16  PciVendorId;
    UINT16  PciDeviceId;
    UINT8   PciRevisionId;
    UINT8   PciClassCode[3];
    UINT16  PciSubsystemVendorId;
    UINT16  PciSubsystemId;

    // MAC Address (OUI + NIC-specific)
    UINT8   SpoofedMac[6];
    UINT8   OriginalMac[6];
    CHAR    OuiString[8];           // "00:1A:2B"
    CHAR    VendorName[64];         // "Intel Corporation"

    // NDIS OIDs to intercept
    BOOLEAN InterceptOidQuery;
    BOOLEAN InterceptOidSet;
    UINT32  TargetOids[16];
    UINT32  TargetOidCount;

    // State
    BOOLEAN Active;
    UINT64  OidInterceptCount;
    UINT64  MacReadInterceptCount;
    UINT64  RegistryInterceptCount;

    // Coherence link
    PHIC_NETWORK_PROFILE CoherentProfile;
} NETWORK_INTERFACE_SPOOF, *PNETWORK_INTERFACE_SPOOF;

// -----------------------------------------------------------------------------
// TCP/IP Stack Parameter Interception (TDIs / WFP / NDIS)
// -----------------------------------------------------------------------------
typedef struct _NETWORK_STACK_PARAMETERS {
    // Global TCP parameters (affects all connections)
    UINT32  TcpInitialRto;          // Initial RTO (ms)
    UINT32  TcpMinRto;              // Min RTO
    UINT32  TcpMaxRto;              // Max RTO
    UINT32  TcpDelAckTicks;         // Delayed ACK timer
    UINT32  TcpMaxSynRetransmissions;
    UINT32  TcpMaxDataRetransmissions;

    // Window management
    UINT32  TcpWindowSizeDefault;   // Default receive window
    UINT32  TcpGlobalMaxWindow;     // Global max window
    BOOLEAN TcpWindowScalingEnabled;
    BOOLEAN TcpSackEnabled;
    BOOLEAN TcpTimestampsEnabled;
    BOOLEAN TcpEcnEnabled;

    // MTU / MSS
    UINT16  InterfaceMtu;           // Interface MTU (1500, 9000)
    UINT16  TcpMssOverride;         // Override MSS (0 = auto)

    // Congestion control
    UINT32  CongestionAlgorithm;    // 0=CUBIC, 1=NewReno, 2=BBR, 3=Windows default
    UINT32  CongestionParams[8];    // Algorithm-specific

    // Fast Open / TFO
    BOOLEAN TcpFastOpenEnabled;
    UINT32  TcpFastOpenKey[4];

    // State
    BOOLEAN ParametersActive;
    UINT64  ParamInterceptCount;
} NETWORK_STACK_PARAMETERS, *PNETWORK_STACK_PARAMETERS;

// -----------------------------------------------------------------------------
// Network Coherence Validator
// -----------------------------------------------------------------------------
typedef enum _NETWORK_COHERENCE_CHECK {
    NET_COHERENCE_MAC_OUI_VALID      = 0,  // MAC OUI matches vendor in profile
    NET_COHERENCE_TCP_WINDOW_VALID   = 1,  // Window size matches OS class
    NET_COHERENCE_TTL_VALID          = 2,  // TTL matches OS class
    NET_COHERENCE_MSS_MTU_VALID      = 3,  // MSS <= MTU - 40
    NET_COHERENCE_DHCP_VALID         = 4,  // DHCP params match OS
    NET_COHERENCE_ADAPTER_VALID      = 5,  // Adapter matches PCI IDs in profile
    NET_COHERENCE_ERA_CONSISTENT     = 6,  // Network era matches CPU/GPU era
    NET_COHERENCE_MAX                = 7
} NETWORK_COHERENCE_CHECK;

typedef struct _NETWORK_COHERENCE_RESULT {
    NETWORK_COHERENCE_CHECK CheckId;
    BOOLEAN Passed;
    double  Score;                // 0.0-1.0
    CHAR    Details[256];
} NETWORK_COHERENCE_RESULT, *PNETWORK_COHERENCE_RESULT;

// -----------------------------------------------------------------------------
// Global Network Coherence State
// -----------------------------------------------------------------------------
#define NETWORK_MAX_INTERFACES    8
#define NETWORK_MAX_OID_INTERCEPTS 32

typedef struct _NETWORK_COHERENCE_STATE {
    // Profile
    PHIC_NETWORK_PROFILE ActiveProfile;


    NETWORK_INTERFACE_SPOOF Interfaces[NETWORK_MAX_INTERFACES];
    UINT32 InterfaceCount;
    UINT32 ActiveInterfaceIndex;

    // Stack parameters
    NETWORK_STACK_PARAMETERS StackParams;

    // Fingerprints
    NETWORK_TCP_FINGERPRINT TcpFingerprint;
    NETWORK_DHCP_FINGERPRINT DhcpFingerprint;

    // Interception state
    BOOLEAN OidInterceptsActive;
    BOOLEAN StackParamsActive;
    BOOLEAN DhcpInterceptActive;
    BOOLEAN RegistryInterceptActive;

    // Validation
    NETWORK_COHERENCE_RESULT LastValidation[NETWORK_COHERENCE_MAX];
    BOOLEAN ValidationRunning;
    UINT64 LastValidationTimestamp;

    // Statistics
    UINT64 TotalOidIntercepts;
    UINT64 TotalMacReads;
    UINT64 TotalRegistryIntercepts;
    UINT64 TotalDhcpIntercepts;
    UINT64 TotalParamIntercepts;
    UINT64 CoherenceFailures;

    // Integration
    BOOLEAN HicIntegrated;
    BOOLEAN ResilienceIntegrated;

    KSPIN_LOCK StateLock;
    BOOLEAN Initialized;
} NETWORK_COHERENCE_STATE, *PNETWORK_COHERENCE_STATE;

extern NETWORK_COHERENCE_STATE g_NetworkCoherenceState;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

// Initialization
NTSTATUS NetworkCoherenceInit(VOID);
VOID     NetworkCoherenceCleanup(VOID);

// Profile Application
NTSTATUS NetworkCoherenceApplyProfile(PHIC_NETWORK_PROFILE profile);
NTSTATUS NetworkCoherenceGenerateMacAddress(PHIC_NETWORK_PROFILE network, PUINT8 outMac);
NTSTATUS NetworkCoherenceGenerateTcpFingerprint(PHIC_NETWORK_PROFILE network, PNETWORK_TCP_FINGERPRINT outFingerprint);
NTSTATUS NetworkCoherenceGenerateDhcpFingerprint(PHIC_NETWORK_PROFILE network, PNETWORK_DHCP_FINGERPRINT outFingerprint);


NTSTATUS NetworkInterfaceSpoofInit(PNETWORK_INTERFACE_SPOOF spoof, PHIC_NETWORK_PROFILE profile);
VOID     NetworkInterfaceSpoofCleanup(PNETWORK_INTERFACE_SPOOF spoof);
NTSTATUS NetworkInterfaceSpoofEnable(PNETWORK_INTERFACE_SPOOF spoof);
VOID     NetworkInterfaceSpoofDisable(PNETWORK_INTERFACE_SPOOF spoof);
NTSTATUS NetworkInterfaceSpoofOidQuery(PNETWORK_INTERFACE_SPOOF spoof, UINT32 oid, PVOID buffer, UINT32 bufferSize, PUINT32 bytesWritten);
NTSTATUS NetworkInterfaceSpoofOidSet(PNETWORK_INTERFACE_SPOOF spoof, UINT32 oid, PVOID buffer, UINT32 bufferSize);

// Stack Parameter Interception
NTSTATUS NetworkStackParamsInit(PNETWORK_STACK_PARAMETERS params, PHIC_NETWORK_PROFILE profile);
VOID     NetworkStackParamsCleanup(PNETWORK_STACK_PARAMETERS params);
NTSTATUS NetworkStackParamsEnable(PNETWORK_STACK_PARAMETERS params);
VOID     NetworkStackParamsDisable(PNETWORK_STACK_PARAMETERS params);
NTSTATUS NetworkStackParamsInterceptGet(PVOID tcpParams, PVOID ipParams);
NTSTATUS NetworkStackParamsInterceptSet(PVOID tcpParams, PVOID ipParams);

// DHCP Interception
NTSTATUS NetworkDhcpInterceptInit(PNETWORK_DHCP_FINGERPRINT fingerprint);
VOID     NetworkDhcpInterceptCleanup(VOID);
NTSTATUS NetworkDhcpInterceptEnable(VOID);
VOID     NetworkDhcpInterceptDisable(VOID);
NTSTATUS NetworkDhcpInterceptPacket(PVOID packet, PUINT32 packetSize, BOOLEAN isOutbound);

// Registry Interception (NetworkAddress)
NTSTATUS NetworkRegistryInterceptInit(VOID);
VOID     NetworkRegistryInterceptCleanup(VOID);
NTSTATUS NetworkRegistryInterceptEnable(VOID);
VOID     NetworkRegistryInterceptDisable(VOID);
NTSTATUS NetworkRegistryInterceptQueryValue(PVOID keyValueInfo, UINT32 length, PULONG resultLength);

// Coherence Validation
NTSTATUS NetworkCoherenceValidate(PHIC_NETWORK_PROFILE profile, PHIC_HARDWARE_PROFILE fullProfile);
NTSTATUS NetworkCoherenceRunFullValidation(PNETWORK_COHERENCE_RESULT outResults, PUINT32 count);
BOOLEAN  NetworkCoherenceIsCoherent(VOID);

// Statistics
VOID NetworkCoherenceGetStatistics(PUINT64 oidIntercepts, PUINT64 macReads, PUINT64 registryIntercepts,
                                    PUINT64 dhcpIntercepts, PUINT64 paramIntercepts, PUINT64 failures);
VOID NetworkCoherenceResetStatistics(VOID);

// Integration callbacks
VOID NetworkCoherenceOnProfileChange(PHIC_HARDWARE_PROFILE newProfile);
VOID NetworkCoherenceOnResilienceThrottle(UINT32 level);

#if defined(__cplusplus)
}
#endif