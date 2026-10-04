// ============================================================================
// hic_comm.h — HicCommunicationDriver (Ring 0)
// Minimal kernel driver bridging User-mode Loader ↔ Hypervisor (Ring -1)
// via IOCTL transport and VMCALL/VMMCALL hypercalls
// ============================================================================
#pragma once
#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>

// ============================================================================
// IOCTL Definitions
// ============================================================================
#define HIC_DEVICE_NAME       L"\\Device\\HicComm"
#define HIC_DOS_DEVICE_NAME   L"\\DosDevices\\HicComm"
#define HIC_TAG               'micH'

// IOCTL Codes (Method: Buffered, Access: Any)
#define IOCTL_HIC_SEND_COMMAND \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_HIC_GET_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_HIC_TRIGGER_RELOAD \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_HIC_HANDSHAKE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_HIC_GET_VERSION \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)

// ============================================================================
// Hypercall Packet (must match hv_hypercall.h in hvcore)
// ============================================================================
#define HIC_HYPERCALL_MAGIC           0x4849435F48564D00ULL // "HIC_HVM"
#define HIC_HYPERCALL_VERSION         1
#define HIC_HYPERCALL_MAX_PAYLOAD     4096
#define HIC_HYPERCALL_SESSION_TOKEN_SIZE  32
#define HIC_SUPPORTED_COMMAND_COUNT       6
#define HIC_SESSION_TIMEOUT_MS            300000ULL

typedef enum _HIC_HYPERCALL_COMMAND {
    HIC_HC_CMD_INVALID            = 0,
    
    // Gatekeeper Module (Task 7)
    HIC_HC_ARM_GATEKEEPER         = 1,
    HIC_HC_AUTH_PASSWORD          = 2,
    HIC_HC_GATEKEEPER_STATUS      = 3,
    HIC_HC_GATEKEEPER_LOCKDOWN    = 4,
    HIC_HC_SET_PASSWORD_HASH      = 5,
    HIC_HC_SET_TRIGGER_SEQUENCE   = 6,
    
    // Profile Management
    HIC_HC_CMD_PROFILE_CHANGE     = 10,
    HIC_HC_CMD_PROFILE_CREATE     = 11,
    HIC_HC_CMD_PROFILE_DELETE     = 12,
    HIC_HC_CMD_PROFILE_LIST       = 13,
    HIC_HC_CMD_PROFILE_GET        = 14,
    HIC_HC_CMD_PROFILE_SAVE       = 15,
    HIC_HC_CMD_PROFILE_LOAD       = 16,
    
    // Status & Diagnostics
    HIC_HC_CMD_GET_STATUS         = 20,
    HIC_HC_CMD_GET_DIAGNOSTICS    = 21,
    HIC_HC_CMD_GET_STATISTICS     = 22,
    HIC_HC_CMD_DUMP_STATE         = 23,
    
    // Timing & Synchronization
    HIC_HC_CMD_SYNC_CLOCK         = 30,
    HIC_HC_CMD_TSC_CALIBRATE      = 31,
    
    // Security
    HIC_HC_CMD_TRIGGER_FAILCLOSED = 40,
    HIC_HC_CMD_SESSION_INIT       = 41,
    HIC_HC_CMD_SESSION_CLOSE      = 42,
    
    // Peripheral Control
    HIC_HC_CMD_GPU_OVERRIDE       = 50,
    HIC_HC_CMD_MONITOR_OVERRIDE   = 51,
    HIC_HC_CMD_NETWORK_OVERRIDE   = 52,
    HIC_HC_CMD_MAC_ROTATE         = 53,
    
    HIC_HC_CMD_MAX                = 54
} HIC_HYPERCALL_COMMAND;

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

typedef struct _HIC_HYPERCALL_PACKET {
    // Header
    UINT64  Magic;
    UINT32  Version;
    UINT32  CommandId;
    UINT32  PayloadSize;
    UINT32  Flags;
    UINT64  SequenceNumber;
    UINT64  Timestamp;
    
    // Security
    UINT8   SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT8   Mac[32];
    
    // Payload
    UINT8   Payload[HIC_HYPERCALL_MAX_PAYLOAD];
} HIC_HYPERCALL_PACKET, *PHIC_HYPERCALL_PACKET;

#define HIC_HC_FLAG_RESPONSE          0x00000001
#define HIC_HC_FLAG_ASYNC             0x00000002
#define HIC_HC_FLAG_PRIVILEGED        0x00000004

// ============================================================================
// Driver Communication Structures
// ============================================================================

// Send Command IOCTL Input
typedef struct _HIC_IOCTL_SEND_COMMAND_IN {
    HIC_HYPERCALL_PACKET Packet;
} HIC_IOCTL_SEND_COMMAND_IN, *PHIC_IOCTL_SEND_COMMAND_IN;

// Send Command IOCTL Output
typedef struct _HIC_IOCTL_SEND_COMMAND_OUT {
    HIC_HYPERCALL_PACKET ResponsePacket;
    NTSTATUS             HypercallStatus;
} HIC_IOCTL_SEND_COMMAND_OUT, *PHIC_IOCTL_SEND_COMMAND_OUT;

// Get Status IOCTL Output
typedef struct _HIC_IOCTL_GET_STATUS_OUT {
    BOOLEAN  HypervisorPresent;
    BOOLEAN  HypervisorActive;
    UINT32   HypervisorVersion;
    UINT32   DriverVersion;
    UINT64   TotalHypercalls;
    UINT64   SuccessfulHypercalls;
    UINT64   FailedHypercalls;
    UINT64   RejectedHypercalls;
    BOOLEAN  SessionActive;
    UINT8    SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT64   SessionExpiryMs;
    CHAR     LastError[256];
    UINT32   LastErrorCode;
} HIC_IOCTL_GET_STATUS_OUT, *PHIC_IOCTL_GET_STATUS_OUT;

// Handshake IOCTL Input
typedef struct _HIC_IOCTL_HANDSHAKE_IN {
    UINT64  ClientNonce;
    UINT32  ClientVersion;
    UINT8   PublicKey[32];  // X25519 public key
} HIC_IOCTL_HANDSHAKE_IN, *PHIC_IOCTL_HANDSHAKE_IN;

// Handshake IOCTL Output
typedef struct _HIC_IOCTL_HANDSHAKE_OUT {
    BOOLEAN  Success;
    UINT64  ServerNonce;
    UINT8   SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT8   ServerPublicKey[32];
    UINT64  SessionExpiryMs;
    UINT32  SupportedCommands[64];
    UINT32  SupportedCommandCount;
} HIC_IOCTL_HANDSHAKE_OUT, *PHIC_IOCTL_HANDSHAKE_OUT;

// Get Version IOCTL Output
typedef struct _HIC_IOCTL_GET_VERSION_OUT {
    UINT32  DriverVersionMajor;
    UINT32  DriverVersionMinor;
    UINT32  DriverVersionBuild;
    UINT32  ProtocolVersion;
    UINT64  BuildTimestamp;
    CHAR    BuildInfo[128];
} HIC_IOCTL_GET_VERSION_OUT, *PHIC_IOCTL_GET_VERSION_OUT;

typedef struct _HIC_PHASEC_CLOCK_PAYLOAD {
    UINT32 Version;
    UINT32 Size;
    UINT64 GuestTsc;
    UINT64 HostTsc;
    UINT64 TscFrequencyHz;
    INT64  TscOffset;
    UINT64 RoundTripCycles;
} HIC_PHASEC_CLOCK_PAYLOAD, *PHIC_PHASEC_CLOCK_PAYLOAD;

// ============================================================================
// Driver Context
// ============================================================================
typedef struct _HIC_DRIVER_CONTEXT {
    WDFDEVICE       Device;
    WDFCOLLECTION   PendingRequests;
    KSPIN_LOCK      RequestLock;
    
    // Session state
    BOOLEAN         SessionActive;
    UINT8           SessionToken[HIC_HYPERCALL_SESSION_TOKEN_SIZE];
    UINT8           SharedSecret[32];
    UINT64          SessionCreatedAt;
    UINT64          SessionExpiresAt;
    volatile LONG64 SequenceNumber;
    UINT64          LastClientSequence;
    
    // Handshake state
    BOOLEAN         HandshakeCompleted;
    UINT64          ClientNonce;
    UINT64          ServerNonce;
    UINT8           ClientPublicKey[32];
    UINT8           ServerPublicKey[32];
    UINT8           ServerPrivateKey[32];
    
    // Statistics
    UINT64          TotalIoctls;
    UINT64          SuccessfulIoctls;
    UINT64          FailedIoctls;
    UINT64          TotalHypercallAttempts;
    UINT64          SuccessfulHypercalls;
    UINT64          FailedHypercalls;
    UINT64          RejectedHypercalls;
    UINT64          CoreQueryFailures;
    UINT64          LastHypercallLatency;
    
    // Hypervisor connection validation
    BOOLEAN         HypervisorVerified;
    UINT64          LastVerificationTime;
} HIC_DRIVER_CONTEXT, *PHIC_DRIVER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(HIC_DRIVER_CONTEXT, HicGetDriverContext)

// ============================================================================
// Public API
// ============================================================================

// Driver entry points
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
NTSTATUS HicEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit);
VOID HicEvtDriverContextCleanup(WDFOBJECT DriverObject);

// IOCTL handlers
VOID HicEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, 
                            size_t OutputBufferLength, size_t InputBufferLength, 
                            ULONG IoControlCode);

// Internal helpers
NTSTATUS HicValidateInputBuffer(PVOID Buffer, SIZE_T BufferSize, SIZE_T ExpectedSize);
NTSTATUS HicValidateOutputBuffer(PVOID Buffer, SIZE_T BufferSize, SIZE_T ExpectedSize);
NTSTATUS HicSanitizeHypercallPacket(PHIC_HYPERCALL_PACKET packet, SIZE_T packetSize);
NTSTATUS HicExecuteHypercall(PHIC_HYPERCALL_PACKET packet, PHIC_HYPERCALL_PACKET response);
UINT64 HicAsmHypercall(UINT64 command, PVOID packet);
NTSTATUS HicVerifyHypervisorPresence(VOID);
NTSTATUS HicPerformHandshake(PHIC_IOCTL_HANDSHAKE_IN input, PHIC_IOCTL_HANDSHAKE_OUT output);
NTSTATUS HicBuildHypercallResponse(PHIC_HYPERCALL_PACKET response, 
                                    HIC_HYPERCALL_RESULT result,
                                    PVOID payload, UINT32 payloadSize);

// Crypto stubs (production: use CNG/BCrypt)
VOID HicCryptoX25519(PUINT8 outPublic, PUINT8 privateKey, PUINT8 peerPublic);
VOID HicCryptoHmacSha256(PUINT8 outMac, PUINT8 key, UINT32 keyLen, PUINT8 data, UINT32 dataLen);
VOID HicCryptoGenerateNonce(PUINT8 nonce, UINT32 len);
VOID HicCryptoDeriveSharedSecret(PUINT8 outSecret, PUINT8 myPrivate, PUINT8 peerPublic);
