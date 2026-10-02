// ============================================================================
// hv_polymorphic.h — Sprint 14: Polymorphic Engine & Binary Diversity
// Code-block shuffling, instruction substitution, per-deploy uniqueness
// ============================================================================
#pragma once
#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Polymorphic Engine Configuration
// ============================================================================
#define HIC_POLY_MAX_CODE_BLOCKS        1024
#define HIC_POLY_MAX_SUBSTITUTIONS      512
#define HIC_POLY_MAX_JUNK_VARIANTS      256
#define HIC_POLY_SEED_SIZE              32

typedef enum _HIC_POLY_TECHNIQUE {
    HIC_POLY_NONE                     = 0,
    HIC_POLY_CODE_SHUFFLE             = 1 << 0,  // Code block reordering
    HIC_POLY_INSTR_SUBSTITUTION       = 1 << 1,  // Semantic-equivalent instruction substitution
    HIC_POLY_JUNK_INJECTION           = 1 << 2,  // Dynamic junk code injection
    HIC_POLY_CONSTANT_MASKING         = 1 << 3,  // Constant/immediate value masking
    HIC_POLY_REGISTER_RENAMING        = 1 << 4,  // Register allocation randomization
    HIC_POLY_CONTROL_FLOW_FLATTEN     = 1 << 5,  // Control flow flattening
    HIC_POLY_STRING_DIVERSITY         = 1 << 6,  // Per-deploy string encryption keys
    HIC_POLY_ALL                      = 0xFFFFFFFF
} HIC_POLY_TECHNIQUE;

typedef enum _HIC_INSTR_SUBSTITUTION_TYPE {
    HIC_SUBST_ADD_TO_SUB_NEG      = 0,  // ADD reg, reg -> SUB reg, 0 / NEG reg
    HIC_SUBST_SUB_TO_ADD_NEG      = 1,  // SUB reg, reg -> ADD reg, negated
    HIC_SUBST_XOR_TO_SUB_ADD      = 2,  // XOR reg, reg -> SUB/ADD sequence
    HIC_SUBST_MOV_TO_PUSH_POP     = 3,  // MOV reg, imm -> PUSH imm / POP reg
    HIC_SUBST_MOV_TO_LEA          = 4,  // MOV reg, [mem] -> LEA reg, [mem]
    HIC_SUBST_TEST_TO_AND         = 5,  // TEST reg, reg -> AND reg, reg
    HIC_SUBST_CMP_TO_SUB          = 6,  // CMP reg, imm -> SUB reg, imm (no store)
    HIC_SUBST_JCC_TO_CMOV         = 7,  // Jcc -> CMOV + JMP
    HIC_SUBST_ROL_TO_SHLD         = 8,  // ROL/ROR -> SHLD/SHRD
    HIC_SUBST_MUL_TO_SHIFT_ADD    = 9,  // MUL imm -> SHIFT + ADD sequence
    HIC_SUBST_DIV_TO_MUL_SHIFT    = 10, // DIV imm -> MUL + SHR (magic number)
    HIC_SUBST_CUSTOM              = 0xFF
} HIC_INSTR_SUBSTITUTION_TYPE;

// Code block for shuffling
typedef struct _HIC_CODE_BLOCK {
    PVOID StartAddress;
    UINT32 Size;
    UINT32 Id;
    BOOLEAN IsHotPath;          // Don't shuffle hot path
    BOOLEAN HasRelocations;     // Contains internal jumps/calls
    BOOLEAN IsEntryPoint;       // Function entry
    UINT32 Dependencies;        // Bitmask of block dependencies
    UINT8 OriginalBytes[256];   // For verification
    UINT32 OriginalSize;
} HIC_CODE_BLOCK, *PHIC_CODE_BLOCK;

// Instruction substitution rule
typedef struct _HIC_SUBSTITUTION_RULE {
    HIC_INSTR_SUBSTITUTION_TYPE Type;
    UINT8 OriginalPattern[16];
    UINT32 OriginalSize;
    UINT8 ReplacementTemplate[32];
    UINT32 ReplacementSize;
    BOOLEAN RequiresTempReg;
    UINT8 TempRegMask;          // Available temp registers
    CHAR Description[64];
} HIC_SUBSTITUTION_RULE, *PHIC_SUBSTITUTION_RULE;

// Junk code variant
typedef struct _HIC_JUNK_VARIANT {
    UINT8 Instructions[64];
    UINT32 Size;
    UINT32 Complexity;          // 1-10
    UINT8 UsedRegisters;        // Bitmask of registers modified
    BOOLEAN HasSideEffects;     // Modifies flags/memory
    CHAR Signature[32];         // For deduplication
} HIC_JUNK_VARIANT, *PHIC_JUNK_VARIANT;

// Per-deploy configuration
typedef struct _HIC_DEPLOY_CONFIG {
    UINT8 DeploySeed[HIC_POLY_SEED_SIZE];
    UINT32 Techniques;
    UINT32 ShufflePasses;
    UINT32 SubstitutionRate;    // 0-100%
    UINT32 JunkInjectionRate;   // 0-100%
    UINT32 ConstantMaskRate;    // 0-100%
    UINT32 StringDiversityLevel; // 0-3
    UINT64 DeployTimestamp;
    CHAR DeployId[64];
    UINT8 StringMasterKey[32];
    UINT8 StringSalt[16];
    UINT8 ConstantMaskKey[32];
    UINT8 RegisterShuffleKey[16];
} HIC_DEPLOY_CONFIG, *PHIC_DEPLOY_CONFIG;

// Polymorphic engine context
typedef struct _HIC_POLY_CONTEXT {
    HIC_DEPLOY_CONFIG DeployConfig;
    
    // Code blocks
    HIC_CODE_BLOCK CodeBlocks[HIC_POLY_MAX_CODE_BLOCKS];
    UINT32 CodeBlockCount;
    UINT32 ShuffleMap[HIC_POLY_MAX_CODE_BLOCKS]; // new_index -> old_index
    
    // Substitution rules
    HIC_SUBSTITUTION_RULE SubstRules[HIC_POLY_MAX_SUBSTITUTIONS];
    UINT32 SubstRuleCount;
    
    // Junk variants
    HIC_JUNK_VARIANT JunkVariants[HIC_POLY_MAX_JUNK_VARIANTS];
    UINT32 JunkVariantCount;
    
    // Constant masks
    UINT32 ConstantMasks[256];
    UINT32 ConstantMaskCount;
    
    // Statistics
    UINT64 BlocksShuffled;
    UINT64 InstructionsSubstituted;
    UINT64 JunkBlocksInjected;
    UINT64 ConstantsMasked;
    UINT64 StringsDiversified;
    
    // Verification
    UINT32 OriginalChecksum;
    UINT32 PolymorphicChecksum;
    BOOLEAN VerificationPassed;
    
    // Lock
    KSPIN_LOCK Lock;
} HIC_POLY_CONTEXT, *PHIC_POLY_CONTEXT;

// ============================================================================
// Polymorphic Engine API
// ============================================================================
NTSTATUS HicPolyEngineInit(UINT32 techniques);
VOID     HicPolyEngineCleanup(VOID);

NTSTATUS HicPolyGenerateDeployConfig(PHIC_DEPLOY_CONFIG outConfig);
NTSTATUS HicPolyApplyPolymorphism(const HIC_DEPLOY_CONFIG* config);

// Code block management
NTSTATUS HicPolyRegisterCodeBlock(PVOID start, UINT32 size, UINT32 id, BOOLEAN isHotPath);
NTSTATUS HicPolyShuffleCodeBlocks(VOID);
NTSTATUS HicPolyApplyShuffleMap(VOID);
NTSTATUS HicPolyVerifyShuffleIntegrity(VOID);

// Instruction substitution
NTSTATUS HicPolyInitSubstitutionRules(VOID);
NTSTATUS HicPolySubstituteInstructions(PVOID codeStart, UINT32 codeSize, UINT32 rate);
NTSTATUS HicPolyApplySubstitutionRule(const HIC_SUBSTITUTION_RULE* rule, PVOID code, UINT32 size);

// Junk code
NTSTATUS HicPolyGenerateJunkVariants(UINT32 count);
NTSTATUS HicPolyInjectJunkCode(PVOID functionStart, UINT32 functionSize, UINT32 rate);
NTSTATUS HicPolySelectJunkVariant(PHIC_JUNK_VARIANT* outVariant, UINT8 availableRegs);

// Constant masking
NTSTATUS HicPolyMaskConstants(PVOID dataStart, UINT32 dataSize, UINT32 rate);
NTSTATUS HicPolyGenerateConstantMasks(VOID);
UINT32 HicPolyMaskValue(UINT32 originalValue);
UINT32 HicPolyUnmaskValue(UINT32 maskedValue);

// Register renaming
NTSTATUS HicPolyGenerateRegisterMap(UINT8* outMap);
UINT8 HicPolyRemapRegister(UINT8 originalReg);

// String diversity
NTSTATUS HicPolyDiversifyStrings(VOID);
NTSTATUS HicPolyGenerateStringKeys(PHIC_DEPLOY_CONFIG config);

// Verification
NTSTATUS HicPolyVerifyIntegrity(PVOID imageBase, UINT32 imageSize);
NTSTATUS HicPolyRunSelfTest(VOID);
NTSTATUS HicPolyMeasureOverhead(PVOID functionPtr, UINT32 iterations, double* outOverheadPercent);

// Build-time integration
NTSTATUS HicPolyCreateBuildConfig(PHIC_DEPLOY_CONFIG config, const CHAR* outputPath);
NTSTATUS HicPolyLoadBuildConfig(const CHAR* configPath, PHIC_DEPLOY_CONFIG outConfig);

// Statistics
NTSTATUS HicPolyGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

#if defined(__cplusplus)
}
#endif