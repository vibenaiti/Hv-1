// ============================================================================

// VMCALL/VMMCALL-based communication between Guest and Hypervisor (Ring -1)
// ============================================================================
#pragma once

#include <ntddk.h>
#include "hvdef.h"
#include "core/hvcore_types.h"
#include "hardware_identity.h"
#include "hv_gatekeeper_types.h"

#if defined(__cplusplus)
extern "C" {
#endif

#pragma pack(push, 1)

// ============================================================================
// Hypercall Protocol Constants
// ============================================================================
#define HIC_HYPERCALL_MAGIC           0x4849435F48564D00ULL // "HIC_HVM"
#define HIC_HYPERCALL_VERSION         1
#define HIC_HYPERCALL_MAX_PAYLOAD     4096
#define HIC_HYPERCALL_SESSION_TOKEN_SIZE  32

// Hypercall Command IDs
typedef enum _HIC_HYPERCALL_COMMAND {
    HIC_HC_CMD_INVALID            = 0,
    
    // Gatekeeper Module (Task 7)
    HIC_HC_ARM_GATEKEEPER         = 1,    // Arm gatekeeper - enter listening mode
    HIC_HC_AUTH_PASSWORD          = 2,    // Submit password hash for authentication
    HIC_HC_GATEKEEPER_STATUS      = 3,    // Get gatekeeper state
    HIC_HC_GATEKEEPER_LOCKDOWN    = 4,    // Force lockdown
    HIC_HC_SET_PASSWORD_HASH      = 5,    // Configure password hash (setup only)
    HIC_HC_SET_TRIGGER_SEQUENCE   = 6,    // Configure trigger sequence (setup only)
    HIC_HC_CMD_CONFIG_GATEKEEPER  = 7,    // Configure gatekeeper settings
    
    // Profile Management
    HIC_HC_CMD_PROFILE_CHANGE     = 10,   // Change active hardware profile (era)
    HIC_HC_CMD_PROFILE_CREATE     = 11,   // Create new profile
    HIC_HC_CMD_PROFILE_DELETE     = 12,   // Delete profile
    HIC_HC_CMD_PROFILE_LIST       = 13,   // List all profiles
    HIC_HC_CMD_PROFILE_GET        = 14,   // Get active profile details
    HIC_HC_CMD_PROFILE_SAVE       = 15,   // Save profile to non-volatile storage
    HIC_HC_CMD_PROFILE_LOAD       = 16,   // Load profile from non-volatile storage
    
    // Status & Diagnostics
    HIC_HC_CMD_GET_STATUS         = 20,   // Get HIC global status
    HIC_HC_CMD_GET_DIAGNOSTICS    = 21,   // Get detailed diagnostics
    HIC_HC_CMD_GET_STATISTICS     = 22,   // Get interception statistics
    HIC_HC_CMD_DUMP_STATE         = 23,   // Dump full state to debug
    
    // Timing & Synchronization
    HIC_HC_CMD_SYNC_CLOCK         = 30,   // Synchronize guest clock with host
    HIC_HC_CMD_TSC_CALIBRATE      = 31,   // Request TSC calibration
    
    // Security
    HIC_HC_CMD_TRIGGER_FAILCLOSED = 40,   // Trigger fail-closed immediately
    HIC_HC_CMD_SESSION_INIT       = 41,   // Initialize secure session
    HIC_HC_CMD_SESSION_CLOSE      = 42,   // Close secure session
    
    // Peripheral Control
    HIC_HC_CMD_GPU_OVERRIDE       = 50,   // Override GPU parameters
    HIC_HC_CMD_MONITOR_OVERRIDE   = 51,   // Override Monitor/EDID
    HIC_HC_CMD_NETWORK_OVERRIDE   = 52,   // Override Network parameters
    HIC_HC_CMD_MAC_ROTATE         = 53,   // Rotate MAC address
    
    HIC_HC_CMD_MAX                = 54
} HIC_HYPERCALL_COMMAND;

// Hypercall Result Codes
typedef enum _HIC_HYPERCALL_RESULT {
    HIC_HC_RESULT_SUCCESS         = 0,
    HIC_HC_RESULT_INVALID_MAGIC   = 1,
    HIC_HC_RESULT_INVALID_VERSION = 2,
    HIC_HC_RESULT_INVALID_COMMAND = 3,
    HIC_HC_RESULT_INVALID_PAYLOAD = 4,
    HIC_HC_RESULT_INVALID_TOKEN   = 5,
    HIC_HC_RESULT_ACCESS_DENIED   = 6,
    HIC_HC_RESULT_NOT_INITIALIZED = 7,
    HIC_HC_RESULT_NOT_FOUND       = 8,
    HIC_HC_RESULT_INSUFFICIENT_BUFFER = 9,
    HIC_HC_RESULT_CHECKSUM_FAILED = 10,
    HIC_HC_RESULT_INTERNAL_ERROR  = 11,
    HIC_HC_RESULT_PROFILE_BUSY    = 12,
    HIC_HC_RESULT_SESSION_EXPIRED = 13
} HIC_HYPERCALL_RESULT;

// ============================================================================
// Hypercall Packet Structure
// ============================================================================
typedef struct _HIC_HYPERCALL_PACKET {
    // Header (validated first)
    UINT64  Magic;                    // Must be HIC_HYPERCALL_MAGIC
    UINT32  Version;                  // Protocol version
    UINT32  CommandId;                // HIC_HYPERCALL_COMMAND
    UINT32  PayloadSize;              // Size of payload in bytes (max HIC_HYPERCALL_MAX_PAYLOAD)
    UINT32  Flags;                    // Flags (see HIC_HC_FLAG_*)
    UINT64  SequenceNumber;           // Monotonic sequence for replay protection
    UINT64  Timestamp;                // Guest timestamp (TSC)
    
    // Security
    UINT8   SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE]; // Session authentication token
    UINT8   Mac[32];                  // HMAC-SHA256 of entire packet (excluding this field)
    
    // Payload (variable, up to HIC_HYPERCALL_MAX_PAYLOAD)
    UINT8   Payload[HIC_HYPERCALL_MAX_PAYLOAD];
} HIC_HYPERCALL_PACKET, *PHIC_HYPERCALL_PACKET;

// Packet Flags
#define HIC_HC_FLAG_RESPONSE          0x00000001  // This is a response packet
#define HIC_HC_FLAG_ASYNC             0x00000002  // Async processing requested
#define HIC_HC_FLAG_NO_MAC            0x00000004  // Skip MAC verification (init only)
#define HIC_HC_FLAG_PRIVILEGED        0x00000008  // Requires privileged session

// ============================================================================
// Command Payload Structures
// ============================================================================

// Profile Change Payload
typedef struct _HIC_HC_PAYLOAD_PROFILE_CHANGE {
    HIC_HARDWARE_ERA  TargetEra;          // Target hardware era
    BOOLEAN           ForceReload;        // Force reload even if same era
    UINT32            ProfileIndex;       // Specific profile index (if not by era)
} HIC_HC_PAYLOAD_PROFILE_CHANGE, *PHIC_HC_PAYLOAD_PROFILE_CHANGE;

// Profile Create Payload
typedef struct _HIC_HC_PAYLOAD_PROFILE_CREATE {
    HIC_HARDWARE_ERA  Era;                // Base era for profile
    CHAR              ProfileName[64];    // Custom profile name
    BOOLEAN           CopyFromActive;     // Copy current active profile as base
} HIC_HC_PAYLOAD_PROFILE_CREATE, *PHIC_HC_PAYLOAD_PROFILE_CREATE;

// Get Status Response Payload
typedef struct _HIC_HC_PAYLOAD_GET_STATUS {
    BOOLEAN           Initialized;
    BOOLEAN           ProfileActive;
    HIC_HARDWARE_ERA  ActiveEra;
    UINT32            ActiveProfileIndex;
    UINT32            ProfileCount;
    UINT64            UptimeMs;
    UINT32            IntegrationFlags;   // Bitmask of integrated modules
    UINT64            CoherenceFailures;
} HIC_HC_PAYLOAD_GET_STATUS, *PHIC_HC_PAYLOAD_GET_STATUS;

// Get Diagnostics Response Payload
typedef struct _HIC_HC_PAYLOAD_GET_DIAGNOSTICS {
    HIC_COHERENCE_RESULT CoherenceChecks[HIC_CHECK_MAX];
    CHAR    LastError[256];
    UINT32  LastErrorCode;
    UINT64  LastErrorTimestamp;
    BOOLEAN FailClosedArmed;
    BOOLEAN FailClosedTriggered;
    CHAR    FailClosedReason[256];
} HIC_HC_PAYLOAD_GET_DIAGNOSTICS, *PHIC_HC_PAYLOAD_GET_DIAGNOSTICS;

// Get Statistics Response Payload
typedef struct _HIC_HC_PAYLOAD_GET_STATISTICS {
    UINT64  MacIntercepts;
    UINT64  EdidIntercepts;
    UINT64  SmbiosIntercepts;
    UINT64  TcpParamIntercepts;
    UINT64  MsrIntercepts;
    UINT64  PciConfigIntercepts;
    UINT64  MmioIntercepts;
    UINT64  CoherenceViolations;
    UINT64  VmExitsTotal;
    UINT64  VmExitCyclesTotal;
    UINT64  AvgVmExitCycles;
} HIC_HC_PAYLOAD_GET_STATISTICS, *PHIC_HC_PAYLOAD_GET_STATISTICS;

// Sync Clock Payload
typedef struct _HIC_HC_PAYLOAD_SYNC_CLOCK {
    UINT64  GuestTsc;                     // Guest TSC at request time
    UINT64  HostTsc;                      // Host TSC at response time
    INT64   TscOffset;                    // Calculated offset
    UINT64  LatencyCycles;                // Round-trip latency
} HIC_HC_PAYLOAD_SYNC_CLOCK, *PHIC_HC_PAYLOAD_SYNC_CLOCK;

// Session Init Payload
typedef struct _HIC_HC_PAYLOAD_SESSION_INIT {
    UINT64  ClientNonce;                  // Client-generated nonce
    UINT32  ClientVersion;                // Client protocol version
    UINT8   PublicKey[32];                // Client public key (X25519)
} HIC_HC_PAYLOAD_SESSION_INIT, *PHIC_HC_PAYLOAD_SESSION_INIT;

// Session Init Response
typedef struct _HIC_HC_PAYLOAD_SESSION_INIT_RESP {
    UINT8   SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT64  ServerNonce;                  // Server-generated nonce
    UINT8   ServerPublicKey[32];          // Server public key (X25519)
    UINT64  SessionExpiryMs;              // Session expiry (milliseconds)
} HIC_HC_PAYLOAD_SESSION_INIT_RESP, *PHIC_HC_PAYLOAD_SESSION_INIT_RESP;

// ============================================================================
// Gatekeeper Module Payload Structures (Task 7) - from hv_gatekeeper_types.h
// ============================================================================

// GPU Override Payload
typedef struct _HIC_HC_PAYLOAD_GPU_OVERRIDE {
    UINT16  VendorId;
    UINT16  DeviceId;
    UINT32  VideoMemoryMb;
    UINT32  CoreClockMhz;
    UINT32  MemoryClockMhz;
    UINT32  CudaCores;
} HIC_HC_PAYLOAD_GPU_OVERRIDE, *PHIC_HC_PAYLOAD_GPU_OVERRIDE;

// Monitor Override Payload
typedef struct _HIC_HC_PAYLOAD_MONITOR_OVERRIDE {
    UINT32  HActive;
    UINT32  VActive;
    UINT32  PixelClockKhz;
    UINT32  RefreshRateHz;
} HIC_HC_PAYLOAD_MONITOR_OVERRIDE, *PHIC_HC_PAYLOAD_MONITOR_OVERRIDE;

// Network Override Payload
typedef struct _HIC_HC_PAYLOAD_NETWORK_OVERRIDE {
    UINT8   MacAddress[6];
    UINT8   TtlDefault;
    UINT16  TcpWindowSize;
    UINT16  Mtu;
    UINT8   TcpWindowScale;
    BOOLEAN TcpSackPermitted;
    BOOLEAN TcpTimestamps;
} HIC_HC_PAYLOAD_NETWORK_OVERRIDE, *PHIC_HC_PAYLOAD_NETWORK_OVERRIDE;

#pragma pack(pop)

// ============================================================================
// Session Management
// ============================================================================
#define HIC_MAX_SESSIONS              8
#define HIC_SESSION_TIMEOUT_MS        300000  // 5 minutes

typedef struct _HIC_SESSION {
    UINT8   Token[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT8   SharedSecret[32];             // Derived from ECDH
    UINT64  CreatedAt;                    // Host TSC at creation
    UINT64  ExpiresAt;                    // Host TSC at expiry
    UINT32  ClientCpuIndex;               // Bound to vCPU
    BOOLEAN Active;
    BOOLEAN Privileged;                   // Can execute privileged commands
} HIC_SESSION, *PHIC_SESSION;

// ============================================================================
// Global Hypercall State
// ============================================================================
typedef struct _HIC_HYPERCALL_STATE {
    KSPIN_LOCK GlobalLock;
    BOOLEAN Initialized;
    
    HIC_SESSION Sessions[HIC_MAX_SESSIONS];
    UINT32 ActiveSessionCount;
    
    // Server keys for session establishment
    UINT8 ServerPrivateKey[32];
    UINT8 ServerPublicKey[32];
    
    // Statistics
    UINT64 TotalHypercalls;
    UINT64 SuccessfulHypercall;
    UINT64 FailedHypercall;
    UINT64 RejectedHypercall;
    UINT64 AuthFailures;
    
    // Sequence number for replay protection
    UINT64 GlobalSequenceNumber;
    
} HIC_HYPERCALL_STATE, *PHIC_HYPERCALL_STATE;

extern HIC_HYPERCALL_STATE g_HicHypercallState;

// ============================================================================
// Public API
// ============================================================================

// Global Initialization
NTSTATUS HicHypercallGlobalInit(VOID);
VOID HicHypercallGlobalCleanup(VOID);

// Main Dispatch Entry (called from VM-exit handler for VMCALL/VMMCALL)
ULONG HicHypercallDispatch(PVCPU vcpu, PGUEST_REGS regs);

// Session Management
NTSTATUS HicHypercallCreateSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallValidateSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
VOID HicHypercallCloseSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);

// Command Handlers
NTSTATUS HicHypercallHandleProfileChange(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleProfileCreate(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleProfileDelete(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleProfileList(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleProfileGet(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGetStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGetDiagnostics(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGetStatistics(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleSyncClock(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleTriggerFailClosed(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleSessionInit(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGpuOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleMonitorOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleNetworkOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleMacRotate(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);

// Gatekeeper Module Handlers (Task 7) - types now in hv_gatekeeper_types.h
NTSTATUS HicHypercallHandleArmGatekeeper(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleAuthPassword(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGatekeeperStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleGatekeeperLockdown(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleSetPasswordHash(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleSetTriggerSequence(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicHypercallHandleConfigGatekeeper(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);

// Security & Validation
BOOLEAN HicHypercallValidatePacket(PHIC_HYPERCALL_PACKET packet, UINT32 packetSize);
BOOLEAN HicHypercallVerifyMac(PHIC_HYPERCALL_PACKET packet, PUINT8 sharedSecret);
NTSTATUS HicHypercallSanitizePayload(PHIC_HYPERCALL_PACKET packet);
VOID HicHypercallComputeMac(PHIC_HYPERCALL_PACKET packet, PUINT8 sharedSecret);

// Response Helpers
NTSTATUS HicHypercallBuildResponse(PHIC_HYPERCALL_PACKET packet, 
                                    HIC_HYPERCALL_RESULT result,
                                    PVOID responsePayload, UINT32 payloadSize,
                                    PUINT8 sharedSecret);

// Statistics
VOID HicHypercallGetStatistics(PUINT64 total, PUINT64 success, 
                                PUINT64 failed, PUINT64 rejected, PUINT64 authFail);

#if defined(__cplusplus)
}
#endif