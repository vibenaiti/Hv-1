// ============================================================================
// hv_relocation.h — Sprint 15: Relocation Engine & Adaptive Polymorphism
// Relocation map update, threat-driven mutation, entropy management
// ============================================================================
#pragma once

#include "hvdef.h"
#include "hv_polymorphic.h"
#include "hic_threat_types.h"

#if defined(__cplusplus)
extern "C" {
#endif

#pragma pack(push, 1)

// ============================================================================
// Relocation Engine Types
// ============================================================================
#define HIC_RELOC_MAX_ENTRIES           4096
#define HIC_RELOC_MAX_BLOCKS            1024

// Vendor IDs for entropy generation
typedef enum _HIC_VENDOR_ID {
    HIC_VENDOR_INTEL      = 0,
    HIC_VENDOR_AMD        = 1,
    HIC_VENDOR_NVIDIA     = 2,
    HIC_VENDOR_REALTEK    = 3,
    HIC_VENDOR_BROADCOM   = 4,
    HIC_VENDOR_GENERIC    = 0xFF
} HIC_VENDOR_ID;

typedef enum _HIC_RELOC_TYPE {
    HIC_RELOC_NONE              = 0,
    HIC_RELOC_REL32_JMP         = 1,  // E9 xx xx xx xx (JMP rel32)
    HIC_RELOC_REL32_CALL        = 2,  // E8 xx xx xx xx (CALL rel32)
    HIC_RELOC_REL8_JCC          = 3,  // 0F 8x xx xx xx xx (Jcc rel32) or 7x xx (Jcc rel8)
    HIC_RELOC_RIP_RELATIVE      = 4,  // RIP-relative data access (MOV reg, [RIP+disp32])
    HIC_RELOC_ABSOLUTE64        = 5,  // MOV reg, imm64 (absolute address)
    HIC_RELOC_INDIRECT_JMP      = 6,  // FF 25 xx xx xx xx (JMP [RIP+disp32])
    HIC_RELOC_INDIRECT_CALL     = 7,  // FF 15 xx xx xx xx (CALL [RIP+disp32])
} HIC_RELOC_TYPE;

typedef struct _HIC_RELOC_ENTRY {
    HIC_RELOC_TYPE Type;
    PVOID SourceAddress;        // Address of the instruction needing relocation
    UINT32 SourceBlockId;       // Block containing the instruction
    PVOID TargetAddress;        // Original target address
    UINT32 TargetBlockId;       // Block containing target (if internal)
    INT32 OriginalOffset;       // Original displacement/offset
    INT32 NewOffset;            // Calculated new displacement
    BOOLEAN IsExternal;         // Target outside our image
    BOOLEAN IsHotPath;          // Part of hot path
    CHAR InstructionBytes[16];  // Original instruction bytes
    UINT32 InstructionSize;
} HIC_RELOC_ENTRY, *PHIC_RELOC_ENTRY;

typedef struct _HIC_RELOCATION_MAP {
    HIC_RELOC_ENTRY Entries[HIC_RELOC_MAX_ENTRIES];
    UINT32 EntryCount;
    UINT32 BlockCount;
    BOOLEAN IsValid;
    UINT32 Checksum;
    UINT64 Timestamp;
} HIC_RELOCATION_MAP, *PHIC_RELOCATION_MAP;

// ============================================================================
// Adaptive Polymorphism Types
// ============================================================================
typedef enum _HIC_ADAPTIVE_TRIGGER {
    HIC_ADAPTIVE_TRIGGER_NONE           = 0,
    HIC_ADAPTIVE_TRIGGER_THREAT_LEVEL   = 1,  // Policy Engine threat level change
    HIC_ADAPTIVE_TRIGGER_DETECTION      = 2,  // Anti-cheat/analysis detected
    HIC_ADAPTIVE_TRIGGER_MANUAL         = 3,  // Loader command
    HIC_ADAPTIVE_TRIGGER_TIMER          = 4,  // Periodic mutation
    HIC_ADAPTIVE_TRIGGER_LATENCY        = 5,  // Latency budget exceeded
    HIC_ADAPTIVE_TRIGGER_INTEGRITY      = 6,  // Integrity check failed
} HIC_ADAPTIVE_TRIGGER;

typedef enum _HIC_MUTATION_INTENSITY {
    HIC_MUTATION_INTENSITY_NONE         = 0,  // No mutation
    HIC_MUTATION_INTENSITY_LOW          = 1,  // Minimal (performance focus)
    HIC_MUTATION_INTENSITY_MEDIUM       = 2,  // Balanced
    HIC_MUTATION_INTENSITY_HIGH         = 3,  // Maximum evasion
    HIC_MUTATION_INTENSITY_CRITICAL     = 4,  // Emergency (may degrade performance)
} HIC_MUTATION_INTENSITY;

typedef struct _HIC_ADAPTIVE_CONFIG {
    HIC_MUTATION_INTENSITY CurrentIntensity;
    HIC_THREAT_LEVEL CurrentThreatLevel;
    BOOLEAN EnableAutoMutation;
    BOOLEAN EnableRuntimeMutation;
    UINT32 MutationCooldownMs;        // Minimum time between mutations
    UINT32 MaxMutationDurationMs;     // Timeout for mutation operation
    UINT32 HotPathProtectionLevel;    // 0=none, 1=light, 2=strict
    BOOLEAN AllowHotPathMutation;     // Allow mutation of hot paths in critical
    UINT32 EntropyThreshold;          // Minimum entropy for generated values
} HIC_ADAPTIVE_CONFIG, *PHIC_ADAPTIVE_CONFIG;

typedef struct _HIC_MUTATION_PLAN {
    HIC_ADAPTIVE_TRIGGER Trigger;
    HIC_MUTATION_INTENSITY TargetIntensity;
    UINT32 Techniques;                // HIC_POLY_TECHNIQUE bitmask
    UINT32 ShuffleRate;               // 0-100
    UINT32 SubstitutionRate;          // 0-100
    UINT32 JunkInjectionRate;         // 0-100
    UINT32 ConstantMaskRate;          // 0-100
    UINT32 StringDiversityLevel;      // 0-3
    UINT32 AffectedBlockIds[64];      // Specific blocks to mutate (0=all)
    UINT32 AffectedBlockCount;
    UINT64 CorrelationId;
    UINT64 DeadlineTimestamp;
} HIC_MUTATION_PLAN, *PHIC_MUTATION_PLAN;

// ============================================================================
// Entropy Management Types
// ============================================================================
typedef enum _HIC_ENTROPY_DISTRIBUTION {
    HIC_ENTROPY_UNIFORM           = 0,  // Uniform distribution
    HIC_ENTROPY_GAUSSIAN          = 1,  // Gaussian (normal)
    HIC_ENTROPY_EXPONENTIAL       = 2,  // Exponential
    HIC_ENTROPY_BENFORD           = 3,  // Benford's Law (real-world data)
    HIC_ENTROPY_HARDWARE_SERIAL   = 4,  // Hardware serial pattern
    HIC_ENTROPY_MAC_OUI           = 5,  // MAC address OUI distribution
    HIC_ENTROPY_UUID_V4           = 6,  // RFC 4122 UUID v4
    HIC_ENTROPY_CUSTOM            = 0xFF
} HIC_ENTROPY_DISTRIBUTION;

typedef struct _HIC_ENTROPY_CONFIG {
    HIC_ENTROPY_DISTRIBUTION Distribution;
    UINT64 Seed;
    UINT32 MinValue;
    UINT32 MaxValue;
    double Mean;                    // For Gaussian
    double StdDev;                  // For Gaussian
    double Lambda;                  // For Exponential
    UINT32 CustomParams[8];         // Distribution-specific
} HIC_ENTROPY_CONFIG, *PHIC_ENTROPY_CONFIG;

// ============================================================================
// Anti-Pattern Detection (Obfuscation Self-Monitoring)
// ============================================================================
typedef enum _HIC_OBFUSCATION_PATTERN {
    HIC_PATTERN_NONE                = 0,
    HIC_PATTERN_EXCESSIVE_NOP       = 1,  // Too many NOPs in sequence
    HIC_PATTERN_REPEATED_JUNK       = 2,  // Identical junk blocks
    HIC_PATTERN_CONSTANT_JUMP       = 3,  // JMP to fixed offset pattern
    HIC_PATTERN_PREDICTABLE_SUBST   = 4,  // Substitution creating pattern
    HIC_PATTERN_ENTROPY_DROP        = 5,  // Local entropy drop
    HIC_PATTERN_INSTRUCTION_ALIGN   = 6,  // Suspicious alignment
} HIC_OBFUSCATION_PATTERN;

typedef struct _HIC_PATTERN_DETECTION {
    HIC_OBFUSCATION_PATTERN PatternType;
    PVOID Address;
    UINT32 Length;
    double ConfidenceScore;         // 0.0 - 1.0
    CHAR Description[128];
} HIC_PATTERN_DETECTION, *PHIC_PATTERN_DETECTION;

#pragma pack(pop)

// ============================================================================
// Relocation Engine API
// ============================================================================
NTSTATUS HicRelocationEngineInit(VOID);
VOID     HicRelocationEngineCleanup(VOID);

NTSTATUS HicRelocationBuildMap(PVOID imageBase, UINT32 imageSize, PHIC_RELOCATION_MAP outMap);
NTSTATUS HicRelocationApplyMap(const HIC_RELOCATION_MAP* map, PVOID imageBase, UINT32 imageSize);
NTSTATUS HicRelocationUpdateForShuffle(const HIC_RELOCATION_MAP* oldMap, 
                                        const UINT32* shuffleMap, 
                                        UINT32 blockCount,
                                        PHIC_RELOCATION_MAP outNewMap);
NTSTATUS HicRelocationVerifyIntegrity(const HIC_RELOCATION_MAP* map, PVOID imageBase);
NTSTATUS HicRelocationCalculateNewOffsets(const HIC_RELOCATION_MAP* map, 
                                           const UINT32* shuffleMap,
                                           UINT32 blockCount);
NTSTATUS HicRelocationApplyRelocations(PVOID imageBase, const HIC_RELOCATION_MAP* map);
NTSTATUS HicRelocationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// ============================================================================
// Adaptive Polymorphism API
// ============================================================================
NTSTATUS HicAdaptivePolymorphismInit(VOID);
VOID     HicAdaptivePolymorphismCleanup(VOID);

NTSTATUS HicAdaptiveSetConfig(const HIC_ADAPTIVE_CONFIG* config);
NTSTATUS HicAdaptiveGetConfig(PHIC_ADAPTIVE_CONFIG outConfig);

NTSTATUS HicAdaptiveOnThreatLevelChange(HIC_THREAT_LEVEL newLevel);
NTSTATUS HicAdaptiveOnDetectionEvent(const CHAR* detectionType);
NTSTATUS HicAdaptiveOnLatencyExceeded(UINT64 currentLatency, UINT64 budget);
NTSTATUS HicAdaptiveTriggerRuntimeMutation(const HIC_MUTATION_PLAN* plan);

NTSTATUS HicAdaptiveGenerateMutationPlan(const HIC_ADAPTIVE_CONFIG* config, 
                                          HIC_ADAPTIVE_TRIGGER trigger,
                                          PHIC_MUTATION_PLAN outPlan);
NTSTATUS HicAdaptiveExecuteMutationPlan(const HIC_MUTATION_PLAN* plan);

// Entropy management
NTSTATUS HicEntropyGenerateValue(const HIC_ENTROPY_CONFIG* config, UINT64* outValue);
NTSTATUS HicEntropyGenerateSerial(HIC_VENDOR_ID vendor, CHAR* outSerial, UINT32 maxLen);
NTSTATUS HicEntropyGenerateMac(HIC_VENDOR_ID vendor, UINT8* outMac);
NTSTATUS HicEntropyGenerateUuid(UINT8* outUuid);
NTSTATUS HicEntropyValidateDistribution(const UINT64* values, UINT32 count, 
                                         HIC_ENTROPY_DISTRIBUTION expectedDist, 
                                         double* outPValue);

// Anti-pattern detection
NTSTATUS HicAntiPatternScanCode(PVOID codeStart, UINT32 codeSize, 
                                 HIC_PATTERN_DETECTION* outDetections, 
                                 UINT32 maxDetections, PUINT32 outCount);
NTSTATUS HicAntiPatternScanEntropy(PVOID dataStart, UINT32 dataSize, double* outEntropy);
NTSTATUS HicAntiPatternValidateMutation(PVOID imageBase, UINT32 imageSize);

#if defined(__cplusplus)
}
#endif