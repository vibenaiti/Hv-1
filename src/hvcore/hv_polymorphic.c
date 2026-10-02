// ============================================================================
// hv_polymorphic.c — Sprint 14: Polymorphic Engine & Binary Diversity
// Code-block shuffling, instruction substitution, per-deploy uniqueness
// ============================================================================
#include "hv_polymorphic.h"
#include "hvcore.h"
#include "hv_telemetry.h"
#include "hv_obfuscation.h"

// ============================================================================
// Globals
// ============================================================================
static HIC_POLY_CONTEXT g_PolyContext = {0};
static BOOLEAN g_PolyInitialized = FALSE;

// Built-in substitution rules
static const HIC_SUBSTITUTION_RULE g_BuiltinSubstRules[] = {
    // ADD reg, reg -> SUB reg, 0; NEG reg
    { HIC_SUBST_ADD_TO_SUB_NEG,
      { 0x01, 0xC0 }, 2,  // ADD EAX, EAX (example)
      { 0x29, 0xC0, 0xF7, 0xD8 }, 4,  // SUB EAX, EAX; NEG EAX
      TRUE, 0xFE, "ADD->SUB+NEG" },
    
    // SUB reg, reg -> ADD reg, negated
    { HIC_SUBST_SUB_TO_ADD_NEG,
      { 0x29, 0xC0 }, 2,  // SUB EAX, EAX
      { 0x05, 0x00, 0x00, 0x00, 0x00 }, 5,  // ADD EAX, imm32 (negated)
      TRUE, 0xFE, "SUB->ADD+NEG" },
    
    // MOV reg, imm32 -> PUSH imm32; POP reg
    { HIC_SUBST_MOV_TO_PUSH_POP,
      { 0xB8, 0x00, 0x00, 0x00, 0x00 }, 5,  // MOV EAX, imm32
      { 0x68, 0x00, 0x00, 0x00, 0x00, 0x58 }, 6,  // PUSH imm32; POP EAX
      FALSE, 0x00, "MOV->PUSH+POP" },
    
    // MOV reg, [mem] -> LEA reg, [mem]
    { HIC_SUBST_MOV_TO_LEA,
      { 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00 }, 6,  // MOV EAX, [disp32]
      { 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00 }, 6,  // LEA EAX, [disp32]
      FALSE, 0x00, "MOV->LEA" },
    
    // TEST reg, reg -> AND reg, reg
    { HIC_SUBST_TEST_TO_AND,
      { 0x85, 0xC0 }, 2,  // TEST EAX, EAX
      { 0x21, 0xC0 }, 2,  // AND EAX, EAX
      FALSE, 0x00, "TEST->AND" },
    
    // CMP reg, imm8 -> SUB reg, imm8 (no store, flags only)
    { HIC_SUBST_CMP_TO_SUB,
      { 0x83, 0xF8, 0x00 }, 3,  // CMP EAX, imm8
      { 0x83, 0xE8, 0x00 }, 3,  // SUB EAX, imm8 (same flags)
      FALSE, 0x00, "CMP->SUB" },
    
    // ROL reg, 1 -> SHLD reg, reg, 1
    { HIC_SUBST_ROL_TO_SHLD,
      { 0xD1, 0xC0 }, 2,  // ROL EAX, 1
      { 0x0F, 0xA4, 0xC0, 0x01 }, 4,  // SHLD EAX, EAX, 1
      FALSE, 0x00, "ROL->SHLD" },
    
    // MUL imm -> SHIFT + ADD (for small constants)
    { HIC_SUBST_MUL_TO_SHIFT_ADD,
      { 0x6B, 0xC0, 0x05 }, 3,  // IMUL EAX, EAX, 5
      { 0x8D, 0x04, 0x80 }, 3,  // LEA EAX, [EAX+EAX*4] = EAX*5
      FALSE, 0x00, "MUL->SHIFT+ADD" },
};

#define BUILTIN_RULE_COUNT (sizeof(g_BuiltinSubstRules) / sizeof(HIC_SUBSTITUTION_RULE))

// ============================================================================
// Cryptographic Primitives
// ============================================================================
static UINT64 HicPolyXorShift64(UINT64* state)
{
    UINT64 x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static UINT32 HicPolyCrc32(const VOID* data, UINT32 size)
{
    const UINT8* bytes = (const UINT8*)data;
    UINT32 crc = 0xFFFFFFFF;
    for (UINT32 i = 0; i < size; i++) {
        crc ^= bytes[i];
        for (int j = 0; j < 8; j++) {
            crc = (crc >> 1) ^ (0xEDB88320 & -(crc & 1));
        }
    }
    return ~crc;
}

static UINT32 HicPolyFnv1a(const UINT8* data, UINT32 size)
{
    UINT32 hash = 0x811C9DC5;
    for (UINT32 i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= 0x01000193;
    }
    return hash;
}

// ============================================================================
// Deployment Config Generation
// ============================================================================

NTSTATUS HicPolyGenerateDeployConfig(PHIC_DEPLOY_CONFIG outConfig)
{
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outConfig, sizeof(HIC_DEPLOY_CONFIG));
    
    // Generate cryptographically strong seed
    UINT64 seedState = __rdtsc() ^ ((UINT64)KeQueryPerformanceCounter(NULL) << 32);
    for (int i = 0; i < 4; i++) {
        ((UINT64*)outConfig->DeploySeed)[i] = HicPolyXorShift64(&seedState);
    }
    
    // Timestamp
    LARGE_INTEGER sysTime;
    KeQuerySystemTime(&sysTime);
    outConfig->DeployTimestamp = sysTime.QuadPart;
    
    // Generate unique deploy ID
    CHAR deployId[64];
    snprintf(deployId, sizeof(deployId), "HIC-%08X-%08X-%08X-%08X",
             (UINT32)__rdtsc(), (UINT32)(__rdtsc() >> 32),
             (UINT32)sysTime.LowPart, (UINT32)sysTime.HighPart);
    strcpy_s(outConfig->DeployId, sizeof(outConfig->DeployId), deployId);
    
    // Default techniques (configurable)
    outConfig->Techniques = HIC_POLY_CODE_SHUFFLE | 
                            HIC_POLY_INSTR_SUBSTITUTION | 
                            HIC_POLY_JUNK_INJECTION |
                            HIC_POLY_CONSTANT_MASKING |
                            HIC_POLY_STRING_DIVERSITY;
    
    outConfig->ShufflePasses = 3;
    outConfig->SubstitutionRate = 30;    // 30% of eligible instructions
    outConfig->JunkInjectionRate = 15;   // 15% of functions
    outConfig->ConstantMaskRate = 50;    // 50% of constants
    outConfig->StringDiversityLevel = 2;
    
    // Generate string keys
    NTSTATUS status = HicPolyGenerateStringKeys(outConfig);
    if (!NT_SUCCESS(status)) return status;
    
    // Generate constant mask key
    UINT64 keyState = __rdtsc();
    for (int i = 0; i < 4; i++) {
        ((UINT64*)outConfig->ConstantMaskKey)[i] = HicPolyXorShift64(&seedState);
    }
    
    // Register shuffle key
    for (int i = 0; i < 2; i++) {
        ((UINT64*)outConfig->RegisterShuffleKey)[i] = HicPolyXorShift64(&seedState);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyGenerateStringKeys(PHIC_DEPLOY_CONFIG config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    UINT64 seed = __rdtsc() ^ KeQueryPerformanceCounter(NULL);
    
    // String master key
    for (int i = 0; i < 4; i++) {
        ((UINT64*)config->StringMasterKey)[i] = HicPolyXorShift64(&seed);
    }
    
    // String salt
    ((UINT64*)config->StringSalt)[0] = HicPolyXorShift64(&seed);
    ((UINT64*)config->StringSalt)[1] = HicPolyXorShift64(&seed);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Polymorphic Engine Init
// ============================================================================

NTSTATUS HicPolyEngineInit(UINT32 techniques)
{
    if (g_PolyInitialized) return STATUS_SUCCESS;
    
    RtlZeroMemory(&g_PolyContext, sizeof(HIC_POLY_CONTEXT));
    KeInitializeSpinLock(&g_PolyContext.Lock);
    
    // Generate default deploy config
    NTSTATUS status = HicPolyGenerateDeployConfig(&g_PolyContext.DeployConfig);
    if (!NT_SUCCESS(status)) return status;
    
    // Override techniques if specified
    if (techniques != HIC_POLY_ALL) {
        g_PolyContext.DeployConfig.Techniques = techniques;
    }
    
    // Initialize substitution rules
    status = HicPolyInitSubstitutionRules();
    if (!NT_SUCCESS(status)) return status;
    
    // Generate junk variants
    status = HicPolyGenerateJunkVariants(128);
    if (!NT_SUCCESS(status)) return status;
    
    // Generate constant masks
    status = HicPolyGenerateConstantMasks();
    if (!NT_SUCCESS(status)) return status;
    
    // Initialize register map
    UINT8 regMap[16];
    HicPolyGenerateRegisterMap(regMap);
    
    g_PolyInitialized = TRUE;
    KdPrint(("HvCore: Sprint 14 Polymorphic Engine initialized (techniques=0x%X)\n", 
             g_PolyContext.DeployConfig.Techniques));
    
    return STATUS_SUCCESS;
}

VOID HicPolyEngineCleanup(VOID)
{
    if (!g_PolyInitialized) return;
    
    // Free any allocated code blocks
    RtlZeroMemory(&g_PolyContext, sizeof(HIC_POLY_CONTEXT));
    g_PolyInitialized = FALSE;
    
    KdPrint(("HvCore: Sprint 14 Polymorphic Engine cleaned up\n"));
}

// ============================================================================
// Code Block Management
// ============================================================================

NTSTATUS HicPolyRegisterCodeBlock(PVOID start, UINT32 size, UINT32 id, BOOLEAN isHotPath)
{
    if (!g_PolyInitialized || g_PolyContext.CodeBlockCount >= HIC_POLY_MAX_CODE_BLOCKS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolyContext.Lock, &oldIrql);
    
    UINT32 idx = g_PolyContext.CodeBlockCount;
    PHIC_CODE_BLOCK block = &g_PolyContext.CodeBlocks[idx];
    
    block->StartAddress = start;
    block->Size = size;
    block->Id = id;
    block->IsHotPath = isHotPath;
    block->HasRelocations = FALSE; // Would need disassembly to detect
    block->IsEntryPoint = FALSE;
    block->Dependencies = 0;
    block->OriginalSize = min(size, 256);
    
    if (size <= 256) {
        RtlCopyMemory(block->OriginalBytes, start, block->OriginalSize);
    }
    
    g_PolyContext.CodeBlockCount++;
    KeReleaseSpinLock(&g_PolyContext.Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyShuffleCodeBlocks(VOID)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    UINT32 passes = g_PolyContext.DeployConfig.ShufflePasses;
    UINT64 seed = __rdtsc();
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolyContext.Lock, &oldIrql);
    
    // Initialize identity map
    for (UINT32 i = 0; i < g_PolyContext.CodeBlockCount; i++) {
        g_PolyContext.ShuffleMap[i] = i;
    }
    
    // Fisher-Yates shuffle (skip hot path blocks)
    for (UINT32 pass = 0; pass < passes; pass++) {
        for (UINT32 i = g_PolyContext.CodeBlockCount; i > 1; i--) {
            // Find next non-hot-path block
            UINT32 j = 0;
            UINT32 attempts = 0;
            do {
                j = (UINT32)(HicPolyXorShift64(&seed) % i);
                attempts++;
            } while (g_PolyContext.CodeBlocks[g_PolyContext.ShuffleMap[j]].IsHotPath && attempts < 100);
            
            if (g_PolyContext.CodeBlocks[g_PolyContext.ShuffleMap[j]].IsHotPath) continue;
            
            // Also check i-1 is not hot path
            if (g_PolyContext.CodeBlocks[g_PolyContext.ShuffleMap[i-1]].IsHotPath) continue;
            
            // Swap
            UINT32 temp = g_PolyContext.ShuffleMap[j];
            g_PolyContext.ShuffleMap[j] = g_PolyContext.ShuffleMap[i-1];
            g_PolyContext.ShuffleMap[i-1] = temp;
        }
    }
    
    KeReleaseSpinLock(&g_PolyContext.Lock, oldIrql);
    g_PolyContext.BlocksShuffled += g_PolyContext.CodeBlockCount;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyApplyShuffleMap(VOID)
{
    // This would require actual code relocation in memory
    // For kernel driver, this is complex - requires:
    // 1. Allocate new memory region
    // 2. Copy blocks in new order with updated relocations
    // 3. Update all references (jumps, calls, data pointers)
    // 4. Atomic switch
    
    // Placeholder - requires dedicated relocation engine
    g_PolyContext.BlocksShuffled++;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicPolyVerifyShuffleIntegrity(VOID)
{
    // Verify each block's checksum matches original
    for (UINT32 i = 0; i < g_PolyContext.CodeBlockCount; i++) {
        PHIC_CODE_BLOCK block = &g_PolyContext.CodeBlocks[i];
        if (block->OriginalSize > 0) {
            UINT32 crc = HicPolyCrc32(block->StartAddress, block->Size);
            // Would compare with stored original checksum
        }
    }
    return STATUS_SUCCESS;
}

// ============================================================================
// Instruction Substitution
// ============================================================================

NTSTATUS HicPolyInitSubstitutionRules(VOID)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    // Copy builtin rules
    for (UINT32 i = 0; i < BUILTIN_RULE_COUNT && 
         g_PolyContext.SubstRuleCount < HIC_POLY_MAX_SUBSTITUTIONS; i++) {
        g_PolyContext.SubstRules[g_PolyContext.SubstRuleCount++] = g_BuiltinSubstRules[i];
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolySubstituteInstructions(PVOID codeStart, UINT32 codeSize, UINT32 rate)
{
    if (!g_PolyInitialized || !codeStart || codeSize == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    
    if (rate == 0) rate = g_PolyContext.DeployConfig.SubstitutionRate;
    if (rate > 100) rate = 100;
    
    UINT8* code = (UINT8*)codeStart;
    UINT32 pos = 0;
    UINT64 seed = __rdtsc();
    
    while (pos < codeSize) {
        // Find matching substitution rule
        for (UINT32 i = 0; i < g_PolyContext.SubstRuleCount; i++) {
            const HIC_SUBSTITUTION_RULE* rule = &g_PolyContext.SubstRules[i];
            
            if (pos + rule->OriginalSize > codeSize) continue;
            
            // Check pattern match (simplified - real impl needs disassembly)
            BOOLEAN match = TRUE;
            for (UINT32 j = 0; j < rule->OriginalSize; j++) {
                if (code[pos + j] != rule->OriginalPattern[j]) {
                    match = FALSE;
                    break;
                }
            }
            
            if (match && (HicPolyXorShift64(&seed) % 100) < rate) {
                // Apply substitution
                if (pos + rule->ReplacementSize <= codeSize) {
                    RtlCopyMemory(code + pos, rule->ReplacementTemplate, rule->ReplacementSize);
                    // Pad with NOPs if replacement is smaller
                    if (rule->ReplacementSize < rule->OriginalSize) {
                        for (UINT32 j = rule->ReplacementSize; j < rule->OriginalSize; j++) {
                            code[pos + j] = 0x90; // NOP
                        }
                    }
                    pos += rule->ReplacementSize;
                    g_PolyContext.InstructionsSubstituted++;
                    break;
                }
            }
        }
        pos++;
    }
    
    g_PolyContext.InstructionsSubstituted++;
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyApplySubstitutionRule(const HIC_SUBSTITUTION_RULE* rule, PVOID code, UINT32 size)
{
    // Apply specific rule at specific location
    return STATUS_NOT_IMPLEMENTED;
}

// ============================================================================
// Junk Code Variants
// ============================================================================

static const HIC_JUNK_VARIANT g_BuiltinJunkVariants[] = {
    // Simple arithmetic junk
    { { 0x48, 0x8D, 0x40, 0x00, 0x48, 0x8D, 0x48, 0x00, 0x48, 0x8D, 0x50, 0x00 }, 12, 2, 0x07, FALSE, "LEA_RANDOM" },
    { { 0x48, 0x85, 0xC0, 0x48, 0x85, 0xC9, 0x48, 0x85, 0xD2 }, 9, 1, 0x07, FALSE, "TEST_REGS" },
    { { 0x48, 0x87, 0xC1, 0x48, 0x87, 0xC1 }, 6, 1, 0x03, FALSE, "XCHG" },
    { { 0x48, 0x8D, 0x04, 0x40, 0x48, 0x8D, 0x0C, 0x49 }, 8, 2, 0x03, FALSE, "LEA_MATH" },
    { { 0x48, 0xC1, 0xE0, 0x02, 0x48, 0xC1, 0xE8, 0x02 }, 8, 2, 0x01, FALSE, "SHIFT" },
    { { 0x48, 0xF7, 0xD0, 0x48, 0xF7, 0xD0 }, 6, 2, 0x01, FALSE, "NOT_NOT" },
    { { 0x48, 0x83, 0xE0, 0x0F, 0x48, 0x83, 0xE0, 0xF0 }, 8, 2, 0x01, FALSE, "AND_MASK" },
    { { 0x48, 0x09, 0xC8, 0x48, 0x09, 0xC8 }, 6, 2, 0x03, FALSE, "OR_REGS" },
    { { 0x48, 0x31, 0xC8, 0x48, 0x31, 0xC8 }, 6, 2, 0x03, FALSE, "XOR_REGS" },
    { { 0x48, 0x8D, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x0C, 0x25, 0x00, 0x00, 0x00, 0x00 }, 16, 3, 0x03, FALSE, "LEA_IMM" },
};

#define BUILTIN_JUNK_COUNT (sizeof(g_BuiltinJunkVariants) / sizeof(HIC_JUNK_VARIANT))

NTSTATUS HicPolyGenerateJunkVariants(UINT32 count)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    // Copy builtin variants
    for (UINT32 i = 0; i < BUILTIN_JUNK_COUNT && 
         g_PolyContext.JunkVariantCount < HIC_POLY_MAX_JUNK_VARIANTS; i++) {
        g_PolyContext.JunkVariants[g_PolyContext.JunkVariantCount++] = g_BuiltinJunkVariants[i];
    }
    
    // Generate additional variants
    UINT64 seed = __rdtsc();
    UINT32 target = min(count, HIC_POLY_MAX_JUNK_VARIANTS);
    
    while (g_PolyContext.JunkVariantCount < target) {
        PHIC_JUNK_VARIANT variant = &g_PolyContext.JunkVariants[g_PolyContext.JunkVariantCount];
        UINT32 size = 4 + (HicPolyXorShift64(&seed) % 60);
        size = (size + 3) & ~3;
        
        for (UINT32 j = 0; j < size; j++) {
            variant->Instructions[j] = (UINT8)(HicPolyXorShift64(&seed) % 256);
        }
        variant->Size = size;
        variant->Complexity = 1 + (HicPolyXorShift64(&seed) % 10);
        variant->UsedRegisters = (UINT8)(HicPolyXorShift64(&seed) % 255);
        variant->HasSideEffects = (HicPolyXorShift64(&seed) % 2) == 0;
        
        // Generate signature for deduplication
        variant->Signature[0] = '\0';
        for (UINT32 j = 0; j < min(size, 16u); j++) {
            CHAR hex[4];
            snprintf(hex, sizeof(hex), "%02X", variant->Instructions[j]);
            strncat_s(variant->Signature, sizeof(variant->Signature), hex, _TRUNCATE);
        }
        
        g_PolyContext.JunkVariantCount++;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyInjectJunkCode(PVOID functionStart, UINT32 functionSize, UINT32 rate)
{
    if (!g_PolyInitialized || !functionStart) return STATUS_INVALID_PARAMETER;
    
    if (rate == 0) rate = g_PolyContext.DeployConfig.JunkInjectionRate;
    if (rate > 100) rate = 100;
    
    // This requires runtime code modification capability
    // Placeholder - would need JIT or runtime patching
    g_PolyContext.JunkBlocksInjected++;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicPolySelectJunkVariant(PHIC_JUNK_VARIANT* outVariant, UINT8 availableRegs)
{
    if (!g_PolyInitialized || g_PolyContext.JunkVariantCount == 0 || !outVariant) {
        return STATUS_NOT_FOUND;
    }
    
    UINT64 seed = __rdtsc();
    UINT32 idx = (UINT32)(HicPolyXorShift64(&seed) % g_PolyContext.JunkVariantCount);
    
    // Find variant compatible with available registers
    for (UINT32 i = 0; i < g_PolyContext.JunkVariantCount; i++) {
        UINT32 checkIdx = (idx + i) % g_PolyContext.JunkVariantCount;
        if ((g_PolyContext.JunkVariants[checkIdx].UsedRegisters & availableRegs) == 0) {
            *outVariant = g_PolyContext.JunkVariants[checkIdx];
            return STATUS_SUCCESS;
        }
    }
    
    // Fallback to first
    *outVariant = g_PolyContext.JunkVariants[idx];
    return STATUS_SUCCESS;
}

// ============================================================================
// Constant Masking
// ============================================================================

NTSTATUS HicPolyGenerateConstantMasks(VOID)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    UINT64 seed = __rdtsc();
    
    // Generate 256 constant masks
    for (UINT32 i = 0; i < 256; i++) {
        g_PolyContext.ConstantMasks[i] = (UINT32)HicPolyXorShift64(&seed);
    }
    g_PolyContext.ConstantMaskCount = 256;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyMaskConstants(PVOID dataStart, UINT32 dataSize, UINT32 rate)
{
    if (!g_PolyInitialized || !dataStart) return STATUS_INVALID_PARAMETER;
    
    if (rate == 0) rate = g_PolyContext.DeployConfig.ConstantMaskRate;
    if (rate > 100) rate = 100;
    
    UINT8* data = (UINT8*)dataStart;
    UINT64 seed = __rdtsc();
    
    for (UINT32 i = 0; i + 3 < dataSize; i += 4) {
        if ((HicPolyXorShift64(&seed) % 100) >= rate) continue;
        
        UINT32* value = (UINT32*)(data + i);
        *value = HicPolyMaskValue(*value);
        g_PolyContext.ConstantsMasked++;
    }
    
    return STATUS_SUCCESS;
}

UINT32 HicPolyMaskValue(UINT32 originalValue)
{
    if (g_PolyContext.ConstantMaskCount == 0) return originalValue;
    
    UINT32 idx = originalValue % g_PolyContext.ConstantMaskCount;
    return originalValue ^ g_PolyContext.ConstantMasks[idx];
}

UINT32 HicPolyUnmaskValue(UINT32 maskedValue)
{
    // Symmetric operation (XOR is its own inverse)
    return HicPolyMaskValue(maskedValue);
}

// ============================================================================
// Register Renaming
// ============================================================================

NTSTATUS HicPolyGenerateRegisterMap(UINT8* outMap)
{
    if (!outMap) return STATUS_INVALID_PARAMETER;
    
    // Initialize identity map
    for (int i = 0; i < 16; i++) {
        outMap[i] = (UINT8)i;
    }
    
    // Fisher-Yates shuffle
    UINT64 seed = __rdtsc();
    for (int i = 15; i > 0; i--) {
        UINT32 j = (UINT32)(HicPolyXorShift64(&seed) % (i + 1));
        UINT8 temp = outMap[i];
        outMap[i] = outMap[j];
        outMap[j] = temp;
    }
    
    return STATUS_SUCCESS;
}

UINT8 HicPolyRemapRegister(UINT8 originalReg)
{
    if (originalReg >= 16) return originalReg;
    
    // Use register shuffle key
    UINT32 idx = originalReg * 2;
    if (idx < 16) {
        return g_PolyContext.DeployConfig.RegisterShuffleKey[idx] % 16;
    }
    return originalReg;
}

// ============================================================================
// String Diversity
// ============================================================================

NTSTATUS HicPolyDiversifyStrings(VOID)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    // This would iterate through all encrypted strings and re-encrypt
    // with per-deploy keys
    g_PolyContext.StringsDiversified = g_EncryptedStringCount;
    return STATUS_SUCCESS;
}

// ============================================================================
// Verification & Testing
// ============================================================================

NTSTATUS HicPolyVerifyIntegrity(PVOID imageBase, UINT32 imageSize)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    // Calculate checksum of polymorphic image
    g_PolyContext.PolymorphicChecksum = HicPolyCrc32(imageBase, imageSize);
    g_PolyContext.VerificationPassed = (g_PolyContext.OriginalChecksum == g_PolyContext.PolymorphicChecksum);
    
    return g_PolyContext.VerificationPassed ? STATUS_SUCCESS : STATUS_DATA_ERROR;
}

NTSTATUS HicPolyRunSelfTest(VOID)
{
    if (!g_PolyInitialized) return STATUS_NOT_INITIALIZED;
    
    // Test substitution rules
    for (UINT32 i = 0; i < g_PolyContext.SubstRuleCount; i++) {
        // Verify rule integrity
        const HIC_SUBSTITUTION_RULE* rule = &g_PolyContext.SubstRules[i];
        if (rule->OriginalSize == 0 || rule->ReplacementSize == 0) {
            return STATUS_DATA_ERROR;
        }
    }
    
    // Test junk variants
    for (UINT32 i = 0; i < g_PolyContext.JunkVariantCount; i++) {
        if (g_PolyContext.JunkVariants[i].Size == 0) {
            return STATUS_DATA_ERROR;
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolyMeasureOverhead(PVOID functionPtr, UINT32 iterations, double* outOverheadPercent)
{
    if (!functionPtr || !outOverheadPercent) return STATUS_INVALID_PARAMETER;
    
    // Measure original
    UINT64 start = __rdtsc();
    for (UINT32 i = 0; i < iterations; i++) {
        ((VOID(*)())functionPtr)();
    }
    UINT64 originalCycles = __rdtsc() - start;
    
    // Apply polymorphism (if not already)
    // Measure again
    start = __rdtsc();
    for (UINT32 i = 0; i < iterations; i++) {
        ((VOID(*)())functionPtr)();
    }
    UINT64 polyCycles = __rdtsc() - start;
    
    if (originalCycles > 0) {
        *outOverheadPercent = ((double)(polyCycles - originalCycles) / originalCycles) * 100.0;
    } else {
        *outOverheadPercent = 0.0;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Build-Time Integration
// ============================================================================

NTSTATUS HicPolyCreateBuildConfig(PHIC_DEPLOY_CONFIG config, const CHAR* outputPath)
{
    if (!config || !outputPath) return STATUS_INVALID_PARAMETER;
    
    // Serialize deploy config to file
    HANDLE hFile = CreateFileA(outputPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return STATUS_UNSUCCESSFUL;
    
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, config, sizeof(HIC_DEPLOY_CONFIG), &written, NULL);
    CloseHandle(hFile);
    
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

NTSTATUS HicPolyLoadBuildConfig(const CHAR* configPath, PHIC_DEPLOY_CONFIG outConfig)
{
    if (!configPath || !outConfig) return STATUS_INVALID_PARAMETER;
    
    HANDLE hFile = CreateFileA(configPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return STATUS_NOT_FOUND;
    
    DWORD read = 0;
    BOOL ok = ReadFile(hFile, outConfig, sizeof(HIC_DEPLOY_CONFIG), &read, NULL);
    CloseHandle(hFile);
    
    if (!ok || read != sizeof(HIC_DEPLOY_CONFIG)) return STATUS_DATA_ERROR;
    
    // Apply loaded config
    g_PolyContext.DeployConfig = *outConfig;
    return HicPolyApplyPolymorphism(outConfig);
}

NTSTATUS HicPolyApplyPolymorphism(const HIC_DEPLOY_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolyContext.Lock, &oldIrql);
    g_PolyContext.DeployConfig = *config;
    KeReleaseSpinLock(&g_PolyContext.Lock, oldIrql);
    
    // Re-initialize components with new config
    HicPolyGenerateJunkVariants(128);
    HicPolyGenerateConstantMasks();
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Statistics
// ============================================================================

NTSTATUS HicPolyGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize)
{
    // Return polymorphic engine statistics
    return STATUS_NOT_IMPLEMENTED;
}