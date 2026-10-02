// ============================================================================
// hv_obfuscation.h — Sprint 13: Control Flow Obfuscation & Memory Hardening
// Opaque predicates, junk code, string encryption, EPT page protection
// ============================================================================
#pragma once
#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Obfuscation Configuration
// ============================================================================
#define HIC_OBFUSCATION_MAX_PREDICATES    256
#define HIC_OBFUSCATION_MAX_JUNK_BLOCKS   512
#define HIC_OBFUSCATION_MAX_STRINGS       1024
#define HIC_OBFUSCATION_STRING_KEY_SIZE   32

typedef enum _HIC_OBFUSCATION_TECHNIQUE {
    HIC_OBFUSCATION_NONE              = 0,
    HIC_OBFUSCATION_OPAQUE_PREDICATE  = 1 << 0,
    HIC_OBFUSCATION_JUNK_CODE         = 1 << 1,
    HIC_OBFUSCATION_CFF               = 1 << 2,  // Control Flow Flattening
    HIC_OBFUSCATION_FUNCTION_OUTLINE  = 1 << 3,
    HIC_OBFUSCATION_STRING_ENCRYPT    = 1 << 4,
    HIC_OBFUSCATION_EPT_PROTECT       = 1 << 5,
    HIC_OBFUSCATION_DR_VIRTUALIZE     = 1 << 6,
    HIC_OBFUSCATION_STACK_CANARY      = 1 << 7,
    HIC_OBFUSCATION_ANTI_PATTERN      = 1 << 8,
    HIC_OBFUSCATION_ALL               = 0xFFFFFFFF
} HIC_OBFUSCATION_TECHNIQUE;

typedef enum _HIC_OPAQUE_PREDICATE_TYPE {
    HIC_OPAQUE_CONSTANT_TRUE   = 0,  // Always true (complex computation)
    HIC_OPAQUE_CONSTANT_FALSE  = 1,  // Always false
    HIC_OPAQUE_DATA_DEPENDENT  = 2,  // Depends on runtime data
    HIC_OPAQUE_ENV_DEPENDENT   = 3,  // Depends on environment (TSC, etc.)
    HIC_OPAQUE_CRYPTOGRAPHIC   = 4   // Based on crypto operation
} HIC_OPAQUE_PREDICATE_TYPE;

// ============================================================================
// Opaque Predicate System
// ============================================================================
typedef struct _HIC_OPAQUE_PREDICATE {
    HIC_OPAQUE_PREDICATE_TYPE Type;
    UINT64 Key;                    // Runtime key for evaluation
    UINT64 Result;                 // Expected result (0 or 1)
    BOOLEAN IsInitialized;
    CHAR Description[64];
} HIC_OPAQUE_PREDICATE, *PHIC_OPAQUE_PREDICATE;

typedef struct _HIC_OBFUSCATION_CONTEXT {
    // Opaque predicates
    HIC_OPAQUE_PREDICATE Predicates[HIC_OBFUSCATION_MAX_PREDICATES];
    UINT32 PredicateCount;
    
    // Junk code blocks
    PVOID JunkBlocks[HIC_OBFUSCATION_MAX_JUNK_BLOCKS];
    UINT32 JunkBlockSizes[HIC_OBFUSCATION_MAX_JUNK_BLOCKS];
    UINT32 JunkBlockCount;
    
    // String encryption
    UINT8 StringMasterKey[HIC_OBFUSCATION_STRING_KEY_SIZE];
    BOOLEAN StringEncryptionActive;
    
    // EPT page protection
    BOOLEAN EptProtectionActive;
    UINT64 ProtectedCodePages[64];
    UINT32 ProtectedPageCount;
    
    // Debug register virtualization
    BOOLEAN DrVirtualizationActive;
    UINT64 GuestDrValues[8];       // DR0-DR7 per vCPU
    UINT64 HostDrValues[8];
    
    // Stack canaries
    UINT64 StackCanaryKey;
    BOOLEAN CanaryProtectionActive;
    
    // Anti-pattern detection
    BOOLEAN AntiPatternActive;
    UINT64 LastControlFlowHash;
    
    // Statistics
    UINT64 OpaquePredicateEvaluations;
    UINT64 JunkCodeExecutions;
    UINT64 StringDecryptions;
    UINT64 EptViolationsOnProtected;
    UINT64 DrAccessInterceptions;
    UINT64 CanaryViolations;
    UINT64 PatternViolations;
    
    // Lock
    KSPIN_LOCK Lock;
} HIC_OBFUSCATION_CONTEXT, *PHIC_OBFUSCATION_CONTEXT;

// ============================================================================
// String Encryption Types
// ============================================================================
typedef struct _HIC_ENCRYPTED_STRING {
    UINT8* EncryptedData;
    UINT32 EncryptedSize;
    UINT32 OriginalSize;
    UINT8 Salt[8];
    UINT32 Checksum;  // CRC32 of decrypted string
    BOOLEAN InUse;    // Currently decrypted
} HIC_ENCRYPTED_STRING, *PHIC_ENCRYPTED_STRING;

// ============================================================================
// Obfuscation Engine API
// ============================================================================
NTSTATUS HicObfuscationEngineInit(UINT32 techniques);
VOID     HicObfuscationEngineCleanup(VOID);

NTSTATUS HicObfuscationSetTechniques(UINT32 techniques);
UINT32   HicObfuscationGetTechniques(VOID);

// Opaque Predicates
NTSTATUS HicObfuscationCreateOpaquePredicate(
    HIC_OPAQUE_PREDICATE_TYPE type,
    const CHAR* description,
    UINT32* outPredicateId
);

BOOLEAN HicObfuscationEvaluatePredicate(UINT32 predicateId);
VOID     HicObfuscationInsertPredicateCheck(UINT32 predicateId, PVOID trueBlock, PVOID falseBlock);

// Junk Code
NTSTATUS HicObfuscationGenerateJunkBlock(UINT32 minSize, UINT32 maxSize, PVOID* outBlock, PUINT32 outSize);
NTSTATUS HicObfuscationInsertJunkCode(PVOID functionStart, UINT32 functionSize);
VOID     HicObfuscationExecuteJunkBlock(UINT32 blockIndex);

// String Encryption
NTSTATUS HicStringEncrypt(const CHAR* plaintext, HIC_ENCRYPTED_STRING* outEncrypted);
NTSTATUS HicStringDecrypt(const HIC_ENCRYPTED_STRING* encrypted, CHAR* outPlaintext, UINT32 maxSize);
VOID     HicStringZeroTrace(CHAR* buffer, UINT32 size);
NTSTATUS HicStringEncryptInPlace(CHAR** stringPtr);
CHAR*    HicStringDecryptOnDemand(HIC_ENCRYPTED_STRING* encrypted);

// EPT Code Page Protection
NTSTATUS HicEptProtectCodePages(PVOID startAddress, UINT32 size);
NTSTATUS HicEptUnprotectCodePages(PVOID startAddress, UINT32 size);
VOID     HicEptSetProtectionActive(BOOLEAN active);
BOOLEAN  HicEptIsProtectionActive(VOID);

// Debug Register Virtualization
NTSTATUS HicDrVirtualizationInit(VOID);
VOID     HicDrVirtualizationCleanup(VOID);
NTSTATUS HicDrVirtualizationEnable(PVCPU vcpu);
NTSTATUS HicDrVirtualizationDisable(PVCPU vcpu);
ULONG    HicDrHandleAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT32 drIndex);

// Stack Canary
NTSTATUS HicStackCanaryInit(VOID);
VOID     HicStackCanaryCleanup(VOID);
UINT64   HicStackCanaryGenerate(PVOID stackBase, PVOID stackLimit);
BOOLEAN  HicStackCanaryVerify(UINT64 canary, PVOID stackBase, PVOID stackLimit);
VOID     HicStackCanaryProtectMissionStruct(PVOID structPtr, UINT32 size);

// Anti-Pattern Detection
NTSTATUS HicAntiPatternInit(VOID);
VOID     HicAntiPatternCleanup(VOID);
NTSTATUS HicAntiPatternEnable(BOOLEAN enable);
BOOLEAN  HicAntiPatternCheckControlFlow(PVOID expectedReturn, PVOID actualReturn);

// Statistics
NTSTATUS HicObfuscationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

#if defined(__cplusplus)
}
#endif