// ============================================================================
// stealth_comm.h — Stealth Communication Module
// ChaCha20-Poly1305 sessions, mimicry types, key rotation, jitter
// ============================================================================
#pragma once

#include "hvdef.h"
#include "core/hvcore_types.h"

#if defined(__cplusplus)
extern "C" {
#endif

#pragma pack(push, 1)

// ============================================================================
// Stealth Communication Constants
// ============================================================================
#define STEALTH_COMM_MAGIC           0x53434F4D  // 'SCOM'
#define STEALTH_COMM_VERSION         1

#define STEALTH_SESSION_KEY_SIZE     32
#define STEALTH_NONCE_SIZE           16
#define STEALTH_MAX_PAYLOAD          512
#define STEALTH_MAX_BUFFER           1024
#define STEALTH_MAX_SESSIONS         16

// ============================================================================
// Mimicry Types (single source of truth)
// ============================================================================
typedef enum _STEALTH_MIMICRY_TYPE {
    STEALTH_MIMICRY_NETWORK      = 0,
    STEALTH_MIMICRY_STORAGE      = 1,
    STEALTH_MIMICRY_HID          = 2,
    STEALTH_MIMICRY_AUDIO        = 3,
    STEALTH_MIMICRY_CUSTOM       = 0xFF
} STEALTH_MIMICRY_TYPE;

// ============================================================================
// Message Types (single source of truth)
// ============================================================================
typedef enum _STEALTH_MSG_TYPE {
    STEALTH_MSG_COMMAND          = 0x01,
    STEALTH_MSG_RESPONSE         = 0x02,
    STEALTH_MSG_KEEPALIVE        = 0x03,
    STEALTH_MSG_KEY_ROTATE       = 0x04,
    STEALTH_MSG_ERROR            = 0x05
} STEALTH_MSG_TYPE;

// ============================================================================
// Session State
// ============================================================================
typedef struct _STEALTH_SESSION {
    UINT64  SessionId;
    UINT64  CreatedTimestamp;
    UINT64  LastActivity;
    UINT8   SessionKey[STEALTH_SESSION_KEY_SIZE];
    UINT8   ClientNonce[STEALTH_NONCE_SIZE];
    UINT8   ServerNonce[STEALTH_NONCE_SIZE];
    UINT32  NextMessageId;
    UINT32  SequenceNumber;
    BOOLEAN IsInitiator;
    BOOLEAN KeysDerived;
    STEALTH_MIMICRY_TYPE MimicryType;
    LIST_ENTRY ListEntry;
} STEALTH_SESSION, *PSTEALTH_SESSION;

typedef struct _STEALTH_SESSION_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 SessionCount;
    STEALTH_SESSION Sessions[STEALTH_MAX_SESSIONS];
    UINT32 MaxSessions;
    KSPIN_LOCK SessionLock;
} STEALTH_SESSION_STATE, *PSTEALTH_SESSION_STATE;

// ============================================================================
// Message Structures (explicit sizes, no zero-size arrays)
// ============================================================================
typedef struct _STEALTH_SEND_REQ {
    UINT64 SessionId;
    UINT32 MsgType;
    UINT32 PayloadSize;
    UINT8  Payload[STEALTH_MAX_PAYLOAD];
} STEALTH_SEND_REQ, *PSTEALTH_SEND_REQ;

typedef struct _STEALTH_SEND_RESP {
    UINT64 SessionId;
    UINT32 MsgId;
    UINT32 BufferSize;
    UINT8  Buffer[STEALTH_MAX_BUFFER];
} STEALTH_SEND_RESP, *PSTEALTH_SEND_RESP;

typedef struct _STEALTH_RECEIVE_REQ {
    UINT32 BufferSize;
    UINT8  Buffer[STEALTH_MAX_BUFFER];
} STEALTH_RECEIVE_REQ, *PSTEALTH_RECEIVE_REQ;

typedef struct _STEALTH_RECEIVE_RESP {
    UINT64 SessionId;
    UINT32 PayloadSize;
    UINT8  Payload[STEALTH_MAX_PAYLOAD];
} STEALTH_RECEIVE_RESP, *PSTEALTH_RECEIVE_RESP;

typedef struct _STEALTH_STATS {
    UINT64 Sent;
    UINT64 Received;
    UINT64 Encrypted;
    UINT64 Decrypted;
} STEALTH_STATS, *PSTEALTH_STATS;

#pragma pack(pop)

// ============================================================================
// Stealth Communication API
// ============================================================================
NTSTATUS StealthCommGlobalInit(VOID);
VOID StealthCommGlobalCleanup(VOID);
NTSTATUS StealthCommVcpuInit(PVCPU vcpu);
VOID StealthCommVcpuCleanup(PVCPU vcpu);

NTSTATUS StealthCommCreateSession(BOOLEAN isInitiator, PSTEALTH_SESSION* outSession);
NTSTATUS StealthCommDestroySession(UINT64 sessionId);
PSTEALTH_SESSION StealthCommFindSession(UINT64 sessionId);
VOID StealthCommCleanupExpiredSessions(VOID);

NTSTATUS StealthCommBuildOutbound(PSTEALTH_SESSION session, UINT32 msgType, PVOID payload, UINT32 payloadSize, PVOID outBuffer, PUINT32 outBufferSize);
NTSTATUS StealthCommProcessInbound(PSTEALTH_SESSION session, PVOID buffer, UINT32 bufferSize);
UINT32 StealthCommMaskIoctlCode(UINT32 baseFunctionCode, PSTEALTH_SESSION session);

VOID StealthCommGetStats(PSTEALTH_STATS out);

#if defined(__cplusplus)
}
#endif