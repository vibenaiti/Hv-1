// ============================================================================
// hv_sidechannel.h — Sprint 18: Side-Channel Hardening & Hardware Blinding
// Constant-time crypto, cache isolation, MSR masking, timer hardening
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_timing_switch.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Constant-Time Cryptography (ChaCha20/Poly1305)
// ============================================================================
#define HIC_CRYPTO_KEY_SIZE           32
#define HIC_CRYPTO_NONCE_SIZE         12
#define HIC_CRYPTO_TAG_SIZE           16
#define HIC_CRYPTO_BLOCK_SIZE         64

typedef struct _HIC_CHACHA20_STATE {
    UINT32 State[16];
    UINT64 Counter;
    UINT64 Nonce[2];
} HIC_CHACHA20_STATE, *PHIC_CHACHA20_STATE;

typedef struct _HIC_POLY1305_STATE {
    UINT64 R[3];
    UINT64 S[3];
    UINT64 Accumulator[3];
    UINT32 BufferLen;
    UINT8 Buffer[16];
} HIC_POLY1305_STATE, *PHIC_POLY1305_STATE;

// Constant-time ChaCha20-Poly1305 AEAD
NTSTATUS HicCryptoChaCha20Init(PHIC_CHACHA20_STATE state, const UINT8* key, const UINT8* nonce);
NTSTATUS HicCryptoChaCha20Encrypt(PHIC_CHACHA20_STATE state, const UINT8* plaintext, UINT8* ciphertext, UINT32 len);
NTSTATUS HicCryptoChaCha20Decrypt(PHIC_CHACHA20_STATE state, const UINT8* ciphertext, UINT8* plaintext, UINT32 len);
NTSTATUS HicCryptoChaCha20Keystream(PHIC_CHACHA20_STATE state, UINT8* keystream, UINT32 len);

NTSTATUS HicCryptoPoly1305Init(PHIC_POLY1305_STATE state, const UINT8* key);
NTSTATUS HicCryptoPoly1305Update(PHIC_POLY1305_STATE state, const UINT8* data, UINT32 len);
NTSTATUS HicCryptoPoly1305Finalize(PHIC_POLY1305_STATE state, UINT8* tag);

NTSTATUS HicCryptoAeadEncrypt(const UINT8* key, const UINT8* nonce,
                               const UINT8* plaintext, UINT32 ptLen,
                               const UINT8* aad, UINT32 aadLen,
                               UINT8* ciphertext, UINT8* tag);
NTSTATUS HicCryptoAeadDecrypt(const UINT8* key, const UINT8* nonce,
                               const UINT8* ciphertext, UINT32 ctLen,
                               const UINT8* aad, UINT32 aadLen,
                               const UINT8* tag, UINT8* plaintext);

// Constant-time X25519 (for key exchange)
NTSTATUS HicCryptoX25519(const UINT8* privateKey, const UINT8* peerPublicKey, UINT8* sharedSecret);

// ============================================================================
// Cache Isolation
// ============================================================================
#define HIC_CACHE_WAY_COUNT           12  // L3 cache ways (typical)
#define HIC_CACHE_SET_COUNT           4096
#define HIC_CACHE_LINE_SIZE           64

typedef enum _HIC_CACHE_POLICY {
    HIC_CACHE_POLICY_NORMAL       = 0,
    HIC_CACHE_POLICY_ISOLATED     = 1,  // CAT (Cache Allocation Technology)
    HIC_CACHE_POLICY_FLUSH_ON_EXIT = 2,
    HIC_CACHE_POLICY_PRIORITY     = 3
} HIC_CACHE_POLICY;

typedef struct _HIC_CACHE_ISOLATION_CONFIG {
    BOOLEAN EnableCat;
    UINT32 ReservedWays;           // Ways reserved for HV
    UINT32 CatMask;                // IA32_PQR_ASSOC mask
    BOOLEAN EnableFlushOnContextSwitch;
    BOOLEAN EnablePriorityFill;
    UINT32 PriorityLevel;          // 0=low, 1=normal, 2=high
} HIC_CACHE_ISOLATION_CONFIG, *PHIC_CACHE_ISOLATION_CONFIG;

NTSTATUS HicCacheIsolationInit(const HIC_CACHE_ISOLATION_CONFIG* config);
VOID     HicCacheIsolationCleanup(VOID);
NTSTATUS HicCacheIsolationConfigure(VOID);
NTSTATUS HicCacheIsolationFlushOnExit(BOOLEAN enable);
NTSTATUS HicCacheIsolationSetPriority(UINT32 level);
NTSTATUS HicCacheIsolationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// ============================================================================
// Branch Predictor Hardening (Advanced)
// ============================================================================
#define HIC_BRANCH_MAX_HISTORY        256

typedef enum _HIC_BRANCH_SANITIZE_MODE {
    HIC_BRANCH_SANITIZE_BASIC      = 0,  // Misprediction patterns
    HIC_BRANCH_SANITIZE_RSB        = 1,  // Return Stack Buffer
    HIC_BRANCH_SANITIZE_BTB        = 2,  // Branch Target Buffer
    HIC_BRANCH_SANITIZE_FULL       = 3   // All structures
} HIC_BRANCH_SANITIZE_MODE;

typedef struct _HIC_BRANCH_HARDENING_CONFIG {
    BOOLEAN EnableRSBFlush;
    BOOLEAN EnableBTBFlush;
    BOOLEAN EnableIBPB;
    BOOLEAN EnableIBRS;
    BOOLEAN EnableSTIBP;
    BOOLEAN EnableConstantTimeBranches;
    UINT32 FlushIterations;
    HIC_BRANCH_SANITIZE_MODE Mode;
} HIC_BRANCH_HARDENING_CONFIG, *PHIC_BRANCH_HARDENING_CONFIG;

NTSTATUS HicBranchHardeningInit(const HIC_BRANCH_HARDENING_CONFIG* config);
VOID     HicBranchHardeningCleanup(VOID);
NTSTATUS HicBranchHardeningSanitize(VOID);
NTSTATUS HicBranchHardeningFlushRSB(VOID);
NTSTATUS HicBranchHardeningFlushBTB(VOID);
NTSTATUS HicBranchHardeningEnableIBPB(BOOLEAN enable);
NTSTATUS HicBranchHardeningEnableIBRS(BOOLEAN enable);
NTSTATUS HicBranchHardeningEnableSTIBP(BOOLEAN enable);
NTSTATUS HicBranchHardeningSetMode(HIC_BRANCH_SANITIZE_MODE mode);

// ============================================================================
// Hardware Blinding (MSR/CPUID/Timer Masking)
// ============================================================================
typedef enum _HIC_HARDWARE_BLIND_TARGET {
    HIC_BLIND_MSR_PKG_POWER_LIMIT     = 0,  // MSR 0x610
    HIC_BLIND_MSR_TURBO_RATIO_LIMIT   = 1,  // MSR 0x1AD
    HIC_BLIND_MSR_ENERGY_STATUS       = 2,  // MSR 0x611/0x614
    HIC_BLIND_MSR_THERM_STATUS        = 3,  // MSR 0x19C
    HIC_BLIND_MSR_PERF_STATUS         = 4,  // MSR 0x198
    HIC_BLIND_MSR_PERF_CTL            = 5,  // MSR 0x199
    HIC_BLIND_CPUID_POWER_MGMT        = 6,  // CPUID 0x6
    HIC_BLIND_CPUID_THERMAL           = 7,  // CPUID 0x6 EAX=1
    HIC_BLIND_APIC_TIMER              = 8,
    HIC_BLIND_HPET_TIMER              = 9,
    HIC_BLIND_TSC_SCALING             = 10,
    HIC_BLIND_TSC_OFFSET              = 11,
    HIC_BLIND_MSR_PLATFORM_INFO       = 12, // MSR 0x17
    HIC_BLIND_MSR_FEATURE_CONTROL     = 13, // MSR 0x3A
    HIC_BLIND_MSR_MISC_ENABLE         = 14, // MSR 0x1A0
} HIC_HARDWARE_BLIND_TARGET;

typedef struct _HIC_HARDWARE_BLIND_CONFIG {
    BOOLEAN EnableMSRMasking;
    BOOLEAN EnableCPUIDMasking;
    BOOLEAN EnableAPICMasking;
    BOOLEAN EnableHPETMasking;
    BOOLEAN EnableTSCScaling;
    BOOLEAN EnableTSCOffset;
    UINT32 MaskedTargets;  // Bitmask of HIC_HARDWARE_BLIND_TARGET
    

    UINT64 SpoofedPkgPowerLimit;
    UINT64 SpoofedTurboRatioLimit;
    UINT64 SpoofedEnergyStatus;
    UINT64 SpoofedThermStatus;
    UINT64 SpoofedPerfStatus;
    UINT64 SpoofedPlatformInfo;
    UINT64 SpoofedFeatureControl;
    UINT64 SpoofedMiscEnable;
    
    // Timer config
    UINT32 ApicTimerFrequencyHz;
    UINT64 HpetBaseFrequencyHz;
    UINT64 TscScaleNumerator;
    UINT64 TscScaleDenominator;
    INT64  TscOffsetCycles;
} HIC_HARDWARE_BLIND_CONFIG, *PHIC_HARDWARE_BLIND_CONFIG;

NTSTATUS HicHardwareBlindingInit(const HIC_HARDWARE_BLIND_CONFIG* config);
VOID     HicHardwareBlindingCleanup(VOID);
NTSTATUS HicHardwareBlindingConfigure(VOID);
NTSTATUS HicHardwareBlindingEnableTarget(HIC_HARDWARE_BLIND_TARGET target, BOOLEAN enable);
NTSTATUS HicHardwareBlindingSetSpoofedValue(HIC_HARDWARE_BLIND_TARGET target, UINT64 value);
NTSTATUS HicHardwareBlindingGetStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize);

// VM-Exit handlers for hardware blinding
ULONG HicHardwareBlindMsrRead(PVCPU vcpu, PGUEST_REGS regs, UINT32 msrIndex);
ULONG HicHardwareBlindMsrWrite(PVCPU vcpu, PGUEST_REGS regs, UINT32 msrIndex);
ULONG HicHardwareBlindCpuid(PVCPU vcpu, PGUEST_REGS regs, UINT32 leaf, UINT32 subleaf);
ULONG HicHardwareBlindApicAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isRead, UINT32 offset);
ULONG HicHardwareBlindHpetAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isRead, UINT64 address);

// ============================================================================
// Anti-Timing Attack Protection
// ============================================================================
#define HIC_TIMING_MAX_SAMPLES        8192

typedef enum _HIC_TIMING_ATTACK_TYPE {
    HIC_TIMING_ATTACK_CACHE         = 0,  // Prime+Probe, Flush+Reload
    HIC_TIMING_ATTACK_BRANCH        = 1,  // Branch predictor
    HIC_TIMING_ATTACK_TLB           = 2,  // TLB timing
    HIC_TIMING_ATTACK_PORT          = 3,  // Port contention
    HIC_TIMING_ATTACK_INSTRUCTION   = 4,  // Instruction latency
    HIC_TIMING_ATTACK_MEMORY        = 5   // Memory access pattern
} HIC_TIMING_ATTACK_TYPE;

typedef struct _HIC_SIDECHANNEL_TIMING_SAMPLE {
    UINT64 Timestamp;
    UINT64 LatencyCycles;
    UINT32 InstructionType;
    UINT32 CPU;
    BOOLEAN Anomalous;
} HIC_SIDECHANNEL_TIMING_SAMPLE, *PHIC_SIDECHANNEL_TIMING_SAMPLE;

typedef struct _HIC_ANTI_TIMING_CONFIG {
    BOOLEAN EnableInstructionNormalization;
    BOOLEAN EnableAttackDetection;
    BOOLEAN EnableConstantTimeEnforcement;
    UINT32 SamplingRateHz;
    UINT64 AnomalyThresholdCycles;
    UINT32 MaxSamplesPerSecond;
    HIC_TIMING_ATTACK_TYPE MonitoredAttacks;  // Bitmask
} HIC_ANTI_TIMING_CONFIG, *PHIC_ANTI_TIMING_CONFIG;

typedef struct _HIC_ANTI_TIMING_CONTEXT {
    HIC_ANTI_TIMING_CONFIG Config;
    HIC_SIDECHANNEL_TIMING_SAMPLE Samples[HIC_TIMING_MAX_SAMPLES];
    UINT32 SampleIndex;
    UINT32 SampleCount;
    KDPC SamplingDpc;
    KTIMER SamplingTimer;
    BOOLEAN SamplingActive;
    
    // Statistics
    UINT64 TotalSamples;
    UINT64 AnomaliesDetected;
    UINT64 AttacksBlocked;
    UINT64 LatencyNormalizations;
} HIC_ANTI_TIMING_CONTEXT, *PHIC_ANTI_TIMING_CONTEXT;

NTSTATUS HicAntiTimingInit(const HIC_ANTI_TIMING_CONFIG* config);
VOID     HicAntiTimingCleanup(VOID);
NTSTATUS HicAntiTimingStartSampling(VOID);
VOID     HicAntiTimingStopSampling(VOID);
NTSTATUS HicAntiTimingRecordLatency(UINT64 latencyCycles, UINT32 instructionType);
NTSTATUS HicAntiTimingNormalizeInstruction(PVOID instructionPtr, UINT64* outLatencyCycles);
NTSTATUS HicAntiTimingDetectAttacks(PVOID outDetections, UINT32 maxDetections, PUINT32 outCount);
NTSTATUS HicAntiTimingEnforceConstantTime(PVOID codeStart, UINT32 codeSize);
NTSTATUS HicAntiTimingGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// ============================================================================
// Side-Channel Integration
// ============================================================================
NTSTATUS HicSideChannelHardeningInit(VOID);
VOID     HicSideChannelHardeningCleanup(VOID);
NTSTATUS HicSideChannelConfigureAll(VOID);
NTSTATUS HicSideChannelGetUnifiedStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize);

#if defined(__cplusplus)
}
#endif