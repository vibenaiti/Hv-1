// ============================================================================
// hv_gatekeeper_types.h — Gatekeeper Module Shared Types
// Single source of truth for gatekeeper payload structures
// ============================================================================
#ifndef HV_GATEKEEPER_TYPES_H
#define HV_GATEKEEPER_TYPES_H

#include "hvdef.h"

#if defined(__cplusplus)
extern "C" {
#endif

#pragma pack(push, 1)

// ============================================================================
// Gatekeeper State Enum (used by hypercall payloads)
// ============================================================================
typedef enum _HIC_GATEKEEPER_STATE {
    HIC_GK_STATE_IDLE          = 0,
    HIC_GK_STATE_LISTENING     = 1,
    HIC_GK_STATE_READY         = 2,
    HIC_GK_STATE_LOCKED        = 3,
    HIC_GK_STATE_DISARMED      = HIC_GK_STATE_IDLE,
    HIC_GK_STATE_ARMED         = HIC_GK_STATE_LISTENING,
    HIC_GK_STATE_AUTHENTICATED = HIC_GK_STATE_READY,
    HIC_GK_STATE_LOCKED_DOWN   = HIC_GK_STATE_LOCKED,
    HIC_GK_STATE_LOCKED_TEMP   = HIC_GK_STATE_LOCKED
} HIC_GATEKEEPER_STATE, *PHIC_GATEKEEPER_STATE;

// Gatekeeper Constants
#define HIC_GK_PASSWORD_HASH_SIZE     32   // SHA-256
#define HIC_GK_MAX_TRIGGER_PREFIX_LEN 32
#define HIC_GK_MAX_ATTEMPTS           5
#define HIC_GK_DEFAULT_LOCKOUT_MS     300000  // 5 minutes
#define HIC_GK_MAX_PASSWORD_ATTEMPTS  HIC_GK_MAX_ATTEMPTS
#define HIC_GK_LOCKOUT_DURATION_MS    HIC_GK_DEFAULT_LOCKOUT_MS
#define HIC_GK_DEFAULT_TRIGGER_PREFIX "[inicia"

typedef struct _HIC_GATEKEEPER_CONFIG {
    UINT8   TriggerPrefix[HIC_GK_MAX_TRIGGER_PREFIX_LEN];
    UINT32  TriggerPrefixLen;
    UINT8   ExpectedPasswordHash[HIC_GK_PASSWORD_HASH_SIZE];
    BOOLEAN PasswordHashConfigured;
    UINT32  MaxAuthAttempts;
    UINT64  LockoutDurationCycles;
    BOOLEAN RequireSessionToken;
    UINT32  InputBufferSize;
    UINT64  ListeningTimeoutCycles;
} HIC_GATEKEEPER_CONFIG, *PHIC_GATEKEEPER_CONFIG;

typedef struct _HIC_GATEKEEPER_VCPU_STATE {
    HIC_GATEKEEPER_STATE CurrentState;
    HIC_GATEKEEPER_CONFIG Config;
    UINT32  TriggerMatchIndex;
    UINT32  FailedAttempts;
    UINT64  LockoutExpiresAt;
    BOOLEAN SessionValidated;
    UINT8   InputBuffer[256];
    UINT32  InputBufferCount;
    UINT32  InputBufferHead;
    UINT64  LastInputTimestamp;
    UINT64  TotalTriggerMatches;
    UINT64  TotalAuthAttempts;
    UINT64  TotalAuthFailures;
    UINT64  TotalLockouts;
} HIC_GATEKEEPER_VCPU_STATE, *PHIC_GATEKEEPER_VCPU_STATE;

// ============================================================================
// Gatekeeper Hypercall Payload Structures (Task 7)
// ============================================================================

// Arm Gatekeeper Payload (HIC_HC_CMD_ARM_GATEKEEPER)
typedef struct _HIC_HC_PAYLOAD_ARM_GATEKEEPER {
    UINT64  SessionToken;      // Must match active session
    BOOLEAN UseDefaultPrefix;  // Use configured default trigger prefix
    UINT8   CustomPrefix[32];  // Optional custom prefix (HIC_GK_MAX_TRIGGER_PREFIX_LEN)
    UINT32  CustomPrefixLen;
    UINT64  ListeningTimeoutMs; // Auto-disarm timeout (0 = default)
} HIC_HC_PAYLOAD_ARM_GATEKEEPER, *PHIC_HC_PAYLOAD_ARM_GATEKEEPER;

// Auth Password Payload (HIC_HC_CMD_AUTH_PASSWORD)
typedef struct _HIC_HC_PAYLOAD_AUTH_PASSWORD {
    UINT8   PasswordHash[32];             // SHA-256 of password (HIC_GK_PASSWORD_HASH_SIZE)
    UINT8   SessionToken[32];             // Active session token (HIC_HYPERCALL_SESSION_TOKEN_SIZE)
    UINT64  ChallengeNonce;               // Optional challenge-response nonce
} HIC_HC_PAYLOAD_AUTH_PASSWORD, *PHIC_HC_PAYLOAD_AUTH_PASSWORD;

// Auth Password Response
typedef struct _HIC_HC_PAYLOAD_AUTH_PASSWORD_RESP {
    BOOLEAN Success;
    HIC_GATEKEEPER_STATE NewState;
    UINT32  RemainingAttempts;
    UINT64  LockoutExpiresAt;   // 0 if not locked
    UINT8   SessionToken[32];   // New token if rotated
} HIC_HC_PAYLOAD_AUTH_PASSWORD_RESP, *PHIC_HC_PAYLOAD_AUTH_PASSWORD_RESP;

// Gatekeeper Status Response (HIC_HC_CMD_GET_GATEKEEPER_STATUS)
typedef struct _HIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS {
    HIC_GATEKEEPER_STATE CurrentState;
    UINT32  FailedAttempts;
    UINT32  MaxAttempts;
    UINT64  LockoutExpiresAt;
    UINT8   TriggerPrefix[32];
    UINT32  TriggerPrefixLen;
    BOOLEAN PasswordHashConfigured;
    UINT64  TotalTriggerMatches;
    UINT64  TotalAuthAttempts;
    UINT64  TotalAuthFailures;
    UINT64  TotalLockouts;
} HIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS, *PHIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS;

// Configure Gatekeeper Payload (HIC_HC_CMD_CONFIG_GATEKEEPER)
typedef struct _HIC_HC_PAYLOAD_CONFIG_GATEKEEPER {
    UINT8   NewPasswordHash[32];
    BOOLEAN SetPasswordHash;
    UINT8   NewTriggerPrefix[32];
    UINT32  NewTriggerPrefixLen;
    BOOLEAN SetTriggerPrefix;
    UINT32  NewMaxAttempts;
    BOOLEAN SetMaxAttempts;
    UINT64  NewLockoutDurationMs;
    BOOLEAN SetLockoutDuration;
} HIC_HC_PAYLOAD_CONFIG_GATEKEEPER, *PHIC_HC_PAYLOAD_CONFIG_GATEKEEPER;

#pragma pack(pop)

#if defined(__cplusplus)
}
#endif

#endif // HV_GATEKEEPER_TYPES_H