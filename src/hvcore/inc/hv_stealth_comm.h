// ============================================================================
// hv_stealth_comm.h — Sprint 21: Stealth Communication Stack
// Covert channels, PQC readiness, zero-observability comm
// ============================================================================
#pragma once
#include <ntddk.h>

// Covert Channel Types
typedef enum _HIC_COVERT_CHANNEL_TYPE {
    HIC_COVERT_TIMING        = 0,  // Interrupt timing modulation
    HIC_COVERT_MEMORY        = 1,  // Unmapped shared memory buffers
    HIC_COVERT_CACHE         = 2,  // Cache state modulation (Prime+Probe)
    HIC_COVERT_ACPI          = 3,  // ACPI table manipulation
    HIC_COVERT_MSR           = 4,  // MSR shadow modulation
    HIC_COVERT_TSC           = 5,  // TSC offset modulation
    HIC_COVERT_INTERRUPT     = 6,  // Interrupt frequency modulation
    HIC_COVERT_HYPERCALL     = 7   // Hypercall-based covert channel
} HIC_COVERT_CHANNEL_TYPE;

// Covert Channel Configuration
typedef struct _HIC_COVERT_CHANNEL_CONFIG {
    HIC_COVERT_CHANNEL_TYPE Type;
    BOOLEAN Enable;
    UINT32 BandwidthBps;           // Target bandwidth (bits per second)
    UINT32 LatencyBudgetUs;        // Max latency per bit
    UINT8 Key[32];                 // Encryption key
    UINT8 Nonce[12];               // Nonce for AEAD
    BOOLEAN EnableForwardErrorCorrection;
    UINT32 FecBlockSize;           // FEC block size
    BOOLEAN EnableTrafficShaping;  // Mimic legitimate traffic
} HIC_COVERT_CHANNEL_CONFIG, *PHIC_COVERT_CHANNEL_CONFIG;

// Covert Channel Statistics
typedef struct _HIC_COVERT_CHANNEL_STATS {
    UINT64 BitsSent;
    UINT64 BitsReceived;
    UINT64 Errors;
    UINT64 Retransmissions;
    UINT32 CurrentBps;
    UINT32 AvgLatencyUs;
    UINT32 JitterUs;
    BOOLEAN ChannelActive;
    UINT64 LastActivityTimestamp;
} HIC_COVERT_CHANNEL_STATS, *PHIC_COVERT_CHANNEL_STATS;

// PQC (Post-Quantum Cryptography) Support
typedef enum _HIC_PQC_ALGORITHM {
    HIC_PQC_KYBER512       = 0,  // ML-KEM-512 (NIST Level 1)
    HIC_PQC_KYBER768       = 1,  // ML-KEM-768 (NIST Level 3)
    HIC_PQC_KYBER1024      = 2,  // ML-KEM-1024 (NIST Level 5)
    HIC_PQC_DILITHIUM2     = 3,  // ML-DSA-2 (NIST Level 2)
    HIC_PQC_DILITHIUM3     = 4,  // ML-DSA-3 (NIST Level 3)
    HIC_PQC_DILITHIUM5     = 5,  // ML-DSA-5 (NIST Level 5)
    HIC_PQC_SPHINCS_SHA256 = 6,  // SPHINCS+-SHA256-128f
    HIC_PQC_FALCON512      = 7,  // FALCON-512
    HIC_PQC_CLASSIC_MCELIECE = 7 // Classic McEliece
} HIC_PQC_ALGORITHM;

typedef struct _HIC_PQC_KEYPAIR {
    HIC_PQC_ALGORITHM Algorithm;
    UINT8 PublicKey[3168];    // Max size (Classic McEliece)
    UINT8 PrivateKey[6528];   // Max size
    UINT32 PublicKeyLen;
    UINT32 PrivateKeyLen;
    UINT64 CreatedTimestamp;
} HIC_PQC_KEYPAIR, *PHIC_PQC_KEYPAIR;

typedef struct _HIC_PQC_CIPHERTEXT {
    HIC_PQC_ALGORITHM Algorithm;
    UINT8 Ciphertext[3168];   // Max size
    UINT32 CiphertextLen;
    UINT8 SharedSecret[64];   // For KEM
} HIC_PQC_CIPHERTEXT, *PHIC_PQC_CIPHERTEXT;

// Covert Session
typedef struct _HIC_COVERT_SESSION {
    UINT64 SessionId;
    HIC_COVERT_CHANNEL_TYPE ChannelType;
    HIC_COVERT_CHANNEL_CONFIG Config;
    UINT8 SessionKey[32];
    HIC_PQC_KEYPAIR PqcKeypair;
    UINT64 CreatedTimestamp;
    UINT64 LastActivityTimestamp;
    BOOLEAN Active;
    BOOLEAN PqcEnabled;
} HIC_COVERT_SESSION, *PHIC_COVERT_SESSION;

// Stealth Communication Manager
typedef struct _HIC_STEALTH_COMM_CONFIG {
    BOOLEAN EnableCovertChannels;
    BOOLEAN EnablePqc;
    UINT32 MaxSessions;
    UINT32 SessionTimeoutMs;
    UINT8 MasterKey[32];
    BOOLEAN EnableTrafficShaping;
    BOOLEAN EnableStealthMode;  // Zero-observability mode
} HIC_STEALTH_COMM_CONFIG, *PHIC_STEALTH_COMM_CONFIG;

// API Functions
NTSTATUS HicStealthCommInit(const HIC_STEALTH_COMM_CONFIG* config);
VOID HicStealthCommCleanup(VOID);

// Covert Channel Management
NTSTATUS HicStealthCommCreateChannel(const HIC_COVERT_CHANNEL_CONFIG* config, PUINT64 outChannelId);
NTSTATUS HicStealthCommDestroyChannel(UINT64 channelId);
NTSTATUS HicStealthCommSend(UINT64 channelId, const UINT8* data, UINT32 size);
NTSTATUS HicStealthCommReceive(UINT64 channelId, UINT8* buffer, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicStealthCommGetChannelStats(UINT64 channelId, PHIC_COVERT_CHANNEL_STATS outStats);
NTSTATUS HicStealthCommConfigureChannel(UINT64 channelId, const HIC_COVERT_CHANNEL_CONFIG* config);

// Session Management
NTSTATUS HicStealthCommCreateSession(UINT64 channelId, PHIC_COVERT_SESSION outSession);
NTSTATUS HicStealthCommDestroySession(UINT64 sessionId);
NTSTATUS HicStealthCommGetSession(UINT64 sessionId, PHIC_COVERT_SESSION outSession);

// PQC Operations
NTSTATUS HicPqcGenerateKeypair(HIC_PQC_ALGORITHM algorithm, PHIC_PQC_KEYPAIR outKeypair);
NTSTATUS HicPqcEncapsulate(const HIC_PQC_KEYPAIR* keypair, PHIC_PQC_CIPHERTEXT outCiphertext);
NTSTATUS HicPqcDecapsulate(const HIC_PQC_KEYPAIR* keypair, const HIC_PQC_CIPHERTEXT* ciphertext, UINT8* outSharedSecret);
NTSTATUS HicPqcSign(const HIC_PQC_KEYPAIR* keypair, const UINT8* message, UINT32 msgLen, UINT8* signature, PUINT32 outSigLen);
NTSTATUS HicPqcVerify(const HIC_PQC_KEYPAIR* keypair, const UINT8* message, UINT32 msgLen, const UINT8* signature, UINT32 sigLen);

// Traffic Shaping / Mimicry
NTSTATUS HicStealthCommEnableTrafficShaping(UINT64 channelId, BOOLEAN enable);
NTSTATUS HicStealthCommSetTrafficProfile(UINT64 channelId, const CHAR* profileName);

// Zero-Observability Mode
NTSTATUS HicStealthCommEnableZeroObservability(BOOLEAN enable);
NTSTATUS HicStealthCommGetZeroObservabilityStatus(PBOOLEAN outEnabled);

#ifdef __cplusplus
}
#endif