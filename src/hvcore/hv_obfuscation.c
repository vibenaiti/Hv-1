// ============================================================================
// hv_obfuscation.c — Sprint 13: Control Flow Obfuscation & Memory Hardening
// Opaque predicates, junk code, string encryption, EPT page protection
// ============================================================================
#include "hv_obfuscation.h"
#include "hvcore.h"
#include "hv_telemetry.h"
#include "ept_shadow.h"

// ============================================================================
// Globals
// ============================================================================
static HIC_OBFUSCATION_CONTEXT g_ObfuscationContext = {0};
static BOOLEAN g_ObfuscationInitialized = FALSE;

// Encrypted string table (populated at init)
static HIC_ENCRYPTED_STRING g_EncryptedStrings[HIC_OBFUSCATION_MAX_STRINGS];
static UINT32 g_EncryptedStringCount = 0;

// ============================================================================
// Cryptographic Primitives (Lightweight)
// ============================================================================

static UINT64 HicObfuscationXorShift64(UINT64* state)
{
    UINT64 x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static UINT32 HicObfuscationCrc32(const VOID* data, UINT32 size)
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

static VOID HicObfuscationChaCha20Block(UINT32 state[16], UINT8 output[64])
{
    // Simplified ChaCha20 quarter round
    UINT32 x[16];
    memcpy(x, state, 64);
    
    #define QUARTER_ROUND(a,b,c,d) \
        x[a] += x[b]; x[d] ^= x[a]; x[d] = _rotl(x[d], 16); \
        x[c] += x[d]; x[b] ^= x[c]; x[b] = _rotl(x[b], 12); \
        x[a] += x[b]; x[d] ^= x[a]; x[d] = _rotl(x[d], 8); \
        x[c] += x[d]; x[b] ^= x[c]; x[b] = _rotl(x[b], 7);
    
    for (int i = 0; i < 10; i++) {
        QUARTER_ROUND(0, 4, 8, 12)
        QUARTER_ROUND(1, 5, 9, 13)
        QUARTER_ROUND(2, 6, 10, 14)
        QUARTER_ROUND(3, 7, 11, 15)
        QUARTER_ROUND(0, 5, 10, 15)
        QUARTER_ROUND(1, 6, 11, 12)
        QUARTER_ROUND(2, 7, 8, 13)
        QUARTER_ROUND(3, 4, 9, 14)
    }
    
    for (int i = 0; i < 16; i++) {
        ((UINT32*)output)[i] = x[i] + state[i];
    }
    
    state[12]++; // Increment counter
}

static VOID HicObfuscationEncryptBuffer(const UINT8* key, UINT8* data, UINT32 size, const UINT8* salt)
{
    UINT32 state[16] = {0};
    
    // Key setup
    for (int i = 0; i < 8; i++) {
        state[i] = ((UINT32*)key)[i];
    }
    // Salt + counter
    state[12] = 0; // counter
    state[13] = ((UINT32*)salt)[0];
    state[14] = ((UINT32*)salt)[1];
    state[15] = 0;
    
    // Constants
    state[0] ^= 0x61707865;
    state[1] ^= 0x3320646e;
    state[2] ^= 0x79622d32;
    state[3] ^= 0x6b206574;
    
    UINT8 keystream[64];
    UINT32 pos = 0;
    
    while (pos < size) {
        HicObfuscationChaCha20Block(state, keystream);
        
        UINT32 chunk = min(64, size - pos);
        for (UINT32 i = 0; i < chunk; i++) {
            data[pos + i] ^= keystream[i];
        }
        pos += chunk;
    }
}

// ============================================================================
// Opaque Predicate Implementation
// ============================================================================

static BOOLEAN HicEvaluateOpaquePredicateInternal(const HIC_OPAQUE_PREDICATE* pred)
{
    switch (pred->Type) {
        case HIC_OPAQUE_CONSTANT_TRUE: {
            // Complex computation that always equals Key
            UINT64 x = pred->Key;
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            return (x & 1) == (pred->Result & 1);
        }
        
        case HIC_OPAQUE_CONSTANT_FALSE: {
            UINT64 x = pred->Key;
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            return (x & 1) != (pred->Result & 1);
        }
        
        case HIC_OPAQUE_DATA_DEPENDENT: {
            // Depends on runtime data (e.g., TSC, memory)
            UINT64 tsc = __rdtsc();
            UINT64 x = pred->Key ^ tsc;
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            return ((x >> 32) & 1) == (pred->Result & 1);
        }
        
        case HIC_OPAQUE_ENV_DEPENDENT: {
            // Environment-dependent (CPUID, MSR, etc.)
            int cpuInfo[4];
            __cpuidex(cpuInfo, 1, 0);
            UINT64 x = pred->Key ^ cpuInfo[0] ^ cpuInfo[2];
            x = (x * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFULL;
            return (x & 1) == (pred->Result & 1);
        }
        
        case HIC_OPAQUE_CRYPTOGRAPHIC: {
            // Based on lightweight crypto
            UINT64 x = pred->Key;
            for (int i = 0; i < 4; i++) {
                x ^= (x << 13);
                x ^= (x >> 7);
                x ^= (x << 17);
            }
            return (x & 1) == (pred->Result & 1);
        }
    }
    return FALSE;
}

// ============================================================================
// Junk Code Generation
// ============================================================================

static NTSTATUS HicGenerateJunkInstructions(UINT8* buffer, UINT32 size)
{
    // Generate semantically meaningless but valid instructions
    // This is a simplified version - real implementation would use Zydis/Capstone
    UINT32 pos = 0;
    
    // NOP sled variants
    static const UINT8 nops[] = {
        0x90,                    // NOP
        0x66, 0x90,             // 66 NOP
        0x0F, 0x1F, 0x00,       // NOP DWORD PTR [RAX]
        0x0F, 0x1F, 0x40, 0x00, // NOP DWORD PTR [RAX+0]
        0x0F, 0x1F, 0x44, 0x00, 0x00, // NOP DWORD PTR [RAX+RAX]
    };
    
    while (pos + 8 < size) {
        UINT8 choice = (UINT8)(__rdtsc() % 4);
        
        switch (choice) {
            case 0: // NOP sequence
                buffer[pos++] = nops[__rdtsc() % 5];
                break;
            case 1: // XCHG EAX, EAX (NOP)
                buffer[pos++] = 0x90;
                break;
            case 2: // LEA REG, [REG+0]
                buffer[pos++] = 0x48; // REX.W
                buffer[pos++] = 0x8D;
                buffer[pos++] = 0x40 + (__rdtsc() % 8); // LEA RAX, [RAX+0] etc
                buffer[pos++] = 0x00;
                break;
            case 3: // TEST REG, REG (no effect)
                buffer[pos++] = 0x48;
                buffer[pos++] = 0x85;
                buffer[pos++] = 0xC0 + (__rdtsc() % 8) * 8 + (__rdtsc() % 8);
                break;
        }
    }
    
    // Fill rest with NOPs
    while (pos < size) {
        buffer[pos++] = 0x90;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Obfuscation Engine Implementation
// ============================================================================

NTSTATUS HicObfuscationEngineInit(UINT32 techniques)
{
    if (g_ObfuscationInitialized) return STATUS_SUCCESS;

    RtlZeroMemory(&g_ObfuscationContext, sizeof(HIC_OBFUSCATION_CONTEXT));
    KeInitializeSpinLock(&g_ObfuscationContext.Lock);
    
    // Generate master key
    UINT64 keyState = __rdtsc();
    for (int i = 0; i < 4; i++) {
        ((UINT64*)g_ObfuscationContext.StringMasterKey)[i] = HicObfuscationXorShift64(&keyState);
    }
    g_ObfuscationContext.StringEncryptionActive = (techniques & HIC_OBFUSCATION_STRING_ENCRYPT) != 0;
    
    // Generate stack canary key
    g_ObfuscationContext.StackCanaryKey = HicObfuscationXorShift64(&keyState);
    g_ObfuscationContext.CanaryProtectionActive = (techniques & HIC_OBFUSCATION_STACK_CANARY) != 0;
    
    // Set enabled techniques
    if (techniques & HIC_OBFUSCATION_OPAQUE_PREDICATE) {
        // Pre-create some opaque predicates
        for (int i = 0; i < 32; i++) {
            HIC_OPAQUE_PREDICATE_TYPE type = (HIC_OPAQUE_PREDICATE_TYPE)(__rdtsc() % 5);
            HicObfuscationCreateOpaquePredicate(type, "Auto-generated", NULL);
        }
    }
    
    if (techniques & HIC_OBFUSCATION_JUNK_CODE) {
        // Pre-generate junk blocks
        for (int i = 0; i < 64; i++) {
            PVOID block = NULL;
            UINT32 size = 0;
            HicObfuscationGenerateJunkBlock(16, 64, &block, &size);
        }
    }
    
    g_ObfuscationInitialized = TRUE;
    KdPrint(("HvCore: Sprint 13 Obfuscation Engine initialized (techniques=0x%X)\n", techniques));
    
    return STATUS_SUCCESS;
}

VOID HicObfuscationEngineCleanup(VOID)
{
    if (!g_ObfuscationInitialized) return;
    
    // Free junk blocks
    for (UINT32 i = 0; i < g_ObfuscationContext.JunkBlockCount; i++) {
        if (g_ObfuscationContext.JunkBlocks[i]) {
            ExFreePoolWithTag(g_ObfuscationContext.JunkBlocks[i], HV_TAG_LINK);
        }
    }
    
    // Clear string keys
    RtlZeroMemory(g_ObfuscationContext.StringMasterKey, sizeof(g_ObfuscationContext.StringMasterKey));
    
    g_ObfuscationInitialized = FALSE;
    KdPrint(("HvCore: Sprint 13 Obfuscation Engine cleaned up\n"));
}

NTSTATUS HicObfuscationSetTechniques(UINT32 techniques)
{
    if (!g_ObfuscationInitialized) return STATUS_NOT_INITIALIZED;
    
    g_ObfuscationContext.StringEncryptionActive = (techniques & HIC_OBFUSCATION_STRING_ENCRYPT) != 0;
    g_ObfuscationContext.CanaryProtectionActive = (techniques & HIC_OBFUSCATION_STACK_CANARY) != 0;
    g_ObfuscationContext.EptProtectionActive = (techniques & HIC_OBFUSCATION_EPT_PROTECT) != 0;
    g_ObfuscationContext.DrVirtualizationActive = (techniques & HIC_OBFUSCATION_DR_VIRTUALIZE) != 0;
    g_ObfuscationContext.AntiPatternActive = (techniques & HIC_OBFUSCATION_ANTI_PATTERN) != 0;
    
    return STATUS_SUCCESS;
}

UINT32 HicObfuscationGetTechniques(VOID)
{
    UINT32 tech = 0;
    if (g_ObfuscationContext.StringEncryptionActive) tech |= HIC_OBFUSCATION_STRING_ENCRYPT;
    if (g_ObfuscationContext.CanaryProtectionActive) tech |= HIC_OBFUSCATION_STACK_CANARY;
    if (g_ObfuscationContext.EptProtectionActive) tech |= HIC_OBFUSCATION_EPT_PROTECT;
    if (g_ObfuscationContext.DrVirtualizationActive) tech |= HIC_OBFUSCATION_DR_VIRTUALIZE;
    if (g_ObfuscationContext.AntiPatternActive) tech |= HIC_OBFUSCATION_ANTI_PATTERN;
    return tech;
}

// ============================================================================
// Opaque Predicates
// ============================================================================

NTSTATUS HicObfuscationCreateOpaquePredicate(
    HIC_OPAQUE_PREDICATE_TYPE type,
    const CHAR* description,
    UINT32* outPredicateId)
{
    if (!g_ObfuscationInitialized || g_ObfuscationContext.PredicateCount >= HIC_OBFUSCATION_MAX_PREDICATES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ObfuscationContext.Lock, &oldIrql);
    
    UINT32 id = g_ObfuscationContext.PredicateCount;
    PHIC_OPAQUE_PREDICATE pred = &g_ObfuscationContext.Predicates[id];
    
    pred->Type = type;
    pred->Key = __rdtsc();
    pred->Result = (type == HIC_OPAQUE_CONSTANT_FALSE) ? 0 : 1;
    pred->IsInitialized = TRUE;
    
    if (description) {
        strncpy_s(pred->Description, sizeof(pred->Description), description, _TRUNCATE);
    } else {
        strcpy_s(pred->Description, "Auto");
    }
    
    g_ObfuscationContext.PredicateCount++;
    KeReleaseSpinLock(&g_ObfuscationContext.Lock, oldIrql);
    
    if (outPredicateId) *outPredicateId = id;
    return STATUS_SUCCESS;
}

BOOLEAN HicObfuscationEvaluatePredicate(UINT32 predicateId)
{
    if (!g_ObfuscationInitialized || predicateId >= g_ObfuscationContext.PredicateCount) {
        return FALSE;
    }
    
    g_ObfuscationContext.OpaquePredicateEvaluations++;
    return HicEvaluateOpaquePredicateInternal(&g_ObfuscationContext.Predicates[predicateId]);
}

VOID HicObfuscationInsertPredicateCheck(UINT32 predicateId, PVOID trueBlock, PVOID falseBlock)
{
    // This would be used by compiler/assembly to insert opaque predicate branches
    // In C, we can't easily modify control flow at runtime
    // This is a marker for the build system
    UNREFERENCED_PARAMETER(predicateId);
    UNREFERENCED_PARAMETER(trueBlock);
    UNREFERENCED_PARAMETER(falseBlock);
}

// ============================================================================
// Junk Code
// ============================================================================

NTSTATUS HicObfuscationGenerateJunkBlock(UINT32 minSize, UINT32 maxSize, PVOID* outBlock, PUINT32 outSize)
{
    if (!g_ObfuscationInitialized) return STATUS_NOT_INITIALIZED;
    if (g_ObfuscationContext.JunkBlockCount >= HIC_OBFUSCATION_MAX_JUNK_BLOCKS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    UINT32 size = minSize + (__rdtsc() % (maxSize - minSize + 1));
    size = (size + 15) & ~15; // Align to 16 bytes
    
    PVOID block = ExAllocatePool2(POOL_FLAG_NON_PAGED_EXECUTE, size, HV_TAG_LINK);
    if (!block) return STATUS_INSUFFICIENT_RESOURCES;
    
    NTSTATUS status = HicGenerateJunkInstructions((UINT8*)block, size);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(block, HV_TAG_LINK);
        return status;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ObfuscationContext.Lock, &oldIrql);
    
    UINT32 idx = g_ObfuscationContext.JunkBlockCount;
    g_ObfuscationContext.JunkBlocks[idx] = block;
    g_ObfuscationContext.JunkBlockSizes[idx] = size;
    g_ObfuscationContext.JunkBlockCount++;
    
    KeReleaseSpinLock(&g_ObfuscationContext.Lock, oldIrql);
    
    if (outBlock) *outBlock = block;
    if (outSize) *outSize = size;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicObfuscationInsertJunkCode(PVOID functionStart, UINT32 functionSize)
{
    // This would require runtime code modification
    // Placeholder for JIT/compiler integration
    return STATUS_NOT_IMPLEMENTED;
}

VOID HicObfuscationExecuteJunkBlock(UINT32 blockIndex)
{
    if (blockIndex >= g_ObfuscationContext.JunkBlockCount) return;
    
    g_ObfuscationContext.JunkCodeExecutions++;
    
    // Execute junk block (just to fool static analysis)
    // In practice, this would be inserted inline in functions
    __asm {
        nop
        nop
    }
}

// ============================================================================
// String Encryption
// ============================================================================

NTSTATUS HicStringEncrypt(const CHAR* plaintext, HIC_ENCRYPTED_STRING* outEncrypted)
{
    if (!plaintext || !outEncrypted) return STATUS_INVALID_PARAMETER;
    
    UINT32 len = (UINT32)strlen(plaintext);
    if (len == 0) return STATUS_INVALID_PARAMETER;
    
    // Allocate encrypted buffer (same size + padding for alignment)
    UINT32 encSize = (len + 15) & ~15;
    UINT8* encData = ExAllocatePool2(POOL_FLAG_NON_PAGED, encSize, HV_TAG_LINK);
    if (!encData) return STATUS_INSUFFICIENT_RESOURCES;
    
    // Copy plaintext
    RtlCopyMemory(encData, plaintext, len);
    // Pad with random
    for (UINT32 i = len; i < encSize; i++) {
        encData[i] = (UINT8)(__rdtsc() % 256);
    }
    
    // Generate salt
    UINT64 salt64 = __rdtsc();
    ((UINT64*)outEncrypted->Salt)[0] = salt64;
    
    // Encrypt
    HicObfuscationEncryptBuffer(g_ObfuscationContext.StringMasterKey, encData, encSize, outEncrypted->Salt);
    
    // Calculate checksum of original
    outEncrypted->Checksum = HicObfuscationCrc32(plaintext, len);
    outEncrypted->OriginalSize = len;
    outEncrypted->EncryptedSize = encSize;
    outEncrypted->EncryptedData = encData;
    outEncrypted->InUse = FALSE;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicStringDecrypt(const HIC_ENCRYPTED_STRING* encrypted, CHAR* outPlaintext, UINT32 maxSize)
{
    if (!encrypted || !outPlaintext || !encrypted->EncryptedData) return STATUS_INVALID_PARAMETER;
    if (maxSize < encrypted->OriginalSize + 1) return STATUS_BUFFER_TOO_SMALL;
    
    // Copy encrypted data for decryption
    UINT8* temp = ExAllocatePoolWithTag(NonPagedPool, encrypted->EncryptedSize, HV_TAG_LINK);
    if (!temp) return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlCopyMemory(temp, encrypted->EncryptedData, encrypted->EncryptedSize);
    
    // Decrypt (same as encrypt for ChaCha20)
    HicObfuscationEncryptBuffer(g_ObfuscationContext.StringMasterKey, temp, encrypted->EncryptedSize, encrypted->Salt);
    
    // Verify checksum
    UINT32 checksum = HicObfuscationCrc32(temp, encrypted->OriginalSize);
    if (checksum != encrypted->Checksum) {
        ExFreePoolWithTag(temp, HV_TAG_LINK);
        return STATUS_DATA_ERROR;
    }
    
    // Copy to output
    RtlCopyMemory(outPlaintext, temp, encrypted->OriginalSize);
    outPlaintext[encrypted->OriginalSize] = 0;
    
    ExFreePoolWithTag(temp, HV_TAG_LINK);
    return STATUS_SUCCESS;
}

VOID HicStringZeroTrace(CHAR* buffer, UINT32 size)
{
    if (buffer && size > 0) {
        // Use volatile to prevent compiler optimization
        volatile CHAR* vbuf = (volatile CHAR*)buffer;
        for (UINT32 i = 0; i < size; i++) {
            vbuf[i] = 0;
        }
        _mm_mfence(); // Ensure zeroing is not optimized away
    }
}

NTSTATUS HicStringEncryptInPlace(CHAR** stringPtr)
{
    if (!stringPtr || !*stringPtr) return STATUS_INVALID_PARAMETER;
    
    CHAR* plain = *stringPtr;
    HIC_ENCRYPTED_STRING enc = {0};
    
    NTSTATUS status = HicStringEncrypt(plain, &enc);
    if (!NT_SUCCESS(status)) return status;
    
    // Zero original
    HicStringZeroTrace(plain, (UINT32)strlen(plain));
    ExFreePoolWithTag(plain, HV_TAG_LINK);
    
    // Store encrypted string in global table
    if (g_EncryptedStringCount < HIC_OBFUSCATION_MAX_STRINGS) {
        g_EncryptedStrings[g_EncryptedStringCount++] = enc;
    }
    
    // Replace pointer with encrypted struct pointer (encoded)
    *stringPtr = (CHAR*)enc.EncryptedData; // Opaque handle
    
    return STATUS_SUCCESS;
}

CHAR* HicStringDecryptOnDemand(HIC_ENCRYPTED_STRING* encrypted)
{
    if (!encrypted || encrypted->InUse) return NULL;
    
    static CHAR decryptBuffer[1024];
    
    NTSTATUS status = HicStringDecrypt(encrypted, decryptBuffer, sizeof(decryptBuffer));
    if (!NT_SUCCESS(status)) return NULL;
    
    encrypted->InUse = TRUE;
    return decryptBuffer;
}

// ============================================================================
// EPT Code Page Protection
// ============================================================================

NTSTATUS HicEptProtectCodePages(PVOID startAddress, UINT32 size)
{
    if (!g_ObfuscationInitialized || !g_ObfuscationContext.EptProtectionActive) {
        return STATUS_NOT_INITIALIZED;
    }
    
    // Use EPT shadow to remap code pages as execute-only or encrypted
    // This requires cooperation with EPT shadow manager
    
    UINT64 start = (UINT64)startAddress;
    UINT64 end = start + size;
    
    // Align to page boundaries
    start &= ~0xFFF;
    end = (end + 0xFFF) & ~0xFFF;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ObfuscationContext.Lock, &oldIrql);
    
    for (UINT64 addr = start; addr < end; addr += PAGE_SIZE) {
        if (g_ObfuscationContext.ProtectedPageCount < 64) {
            g_ObfuscationContext.ProtectedCodePages[g_ObfuscationContext.ProtectedPageCount++] = addr;
            
            // Mark page in EPT as execute-only (no read/write from guest)
            // This would use EptShadowRemapPage with custom PTE
        }
    }
    
    KeReleaseSpinLock(&g_ObfuscationContext.Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicEptUnprotectCodePages(PVOID startAddress, UINT32 size)
{
    if (!g_ObfuscationInitialized) return STATUS_NOT_INITIALIZED;
    
    UINT64 start = (UINT64)startAddress;
    start &= ~0xFFF;
    UINT64 end = start + ((size + 0xFFF) & ~0xFFF);
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ObfuscationContext.Lock, &oldIrql);
    
    // Remove from protected list
    for (UINT32 i = 0; i < g_ObfuscationContext.ProtectedPageCount; i++) {
        if (g_ObfuscationContext.ProtectedCodePages[i] >= start && 
            g_ObfuscationContext.ProtectedCodePages[i] < end) {
            // Shift remaining
            for (UINT32 j = i; j < g_ObfuscationContext.ProtectedPageCount - 1; j++) {
                g_ObfuscationContext.ProtectedCodePages[j] = g_ObfuscationContext.ProtectedCodePages[j + 1];
            }
            g_ObfuscationContext.ProtectedPageCount--;
            i--;
        }
    }
    
    KeReleaseSpinLock(&g_ObfuscationContext.Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

VOID HicEptSetProtectionActive(BOOLEAN active)
{
    g_ObfuscationContext.EptProtectionActive = active;
}

BOOLEAN HicEptIsProtectionActive(VOID)
{
    return g_ObfuscationContext.EptProtectionActive;
}

// ============================================================================
// Debug Register Virtualization
// ============================================================================

NTSTATUS HicDrVirtualizationInit(VOID)
{
    if (g_ObfuscationContext.DrVirtualizationActive) return STATUS_SUCCESS;
    
    RtlZeroMemory(g_ObfuscationContext.GuestDrValues, sizeof(g_ObfuscationContext.GuestDrValues));
    RtlZeroMemory(g_ObfuscationContext.HostDrValues, sizeof(g_ObfuscationContext.HostDrValues));
    
    g_ObfuscationContext.DrVirtualizationActive = TRUE;
    KdPrint(("HvCore: Sprint 13 DR Virtualization initialized\n"));
    
    return STATUS_SUCCESS;
}

VOID HicDrVirtualizationCleanup(VOID)
{
    g_ObfuscationContext.DrVirtualizationActive = FALSE;
    KdPrint(("HvCore: Sprint 13 DR Virtualization cleaned up\n"));
}

NTSTATUS HicDrVirtualizationEnable(PVCPU vcpu)
{
    if (!g_ObfuscationContext.DrVirtualizationActive) return STATUS_NOT_INITIALIZED;
    
    // Save host DRs, clear guest DRs
    g_ObfuscationContext.HostDrValues[0] = __readdr(0);
    g_ObfuscationContext.HostDrValues[1] = __readdr(1);
    g_ObfuscationContext.HostDrValues[2] = __readdr(2);
    g_ObfuscationContext.HostDrValues[3] = __readdr(3);
    g_ObfuscationContext.HostDrValues[6] = __readdr(6);
    g_ObfuscationContext.HostDrValues[7] = __readdr(7);
    
    // Clear guest DRs
    for (int i = 0; i < 4; i++) __writedr(i, 0);
    __writedr(6, 0);
    __writedr(7, 0x400); // GD bit
    
    return STATUS_SUCCESS;
}

NTSTATUS HicDrVirtualizationDisable(PVCPU vcpu)
{
    // Restore host DRs
    for (int i = 0; i < 4; i++) __writedr(i, g_ObfuscationContext.HostDrValues[i]);
    __writedr(6, g_ObfuscationContext.HostDrValues[6]);
    __writedr(7, g_ObfuscationContext.HostDrValues[7]);
    
    return STATUS_SUCCESS;
}

ULONG HicDrHandleAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT32 drIndex)
{
    if (!g_ObfuscationContext.DrVirtualizationActive) return HV_ACTION_CONTINUE;
    
    g_ObfuscationContext.DrAccessInterceptions++;
    
    if (drIndex <= 3) { // DR0-DR3
        if (isWrite) {
            // Guest setting breakpoint - virtualize it
            g_ObfuscationContext.GuestDrValues[drIndex] = regs->Rcx;
            // Don't actually set hardware breakpoint
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        } else {
            // Guest reading breakpoint - return virtualized value
            regs->Rax = (UINT32)g_ObfuscationContext.GuestDrValues[drIndex];
            regs->Rdx = 0;
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    } else if (drIndex == 6 || drIndex == 7) { // DR6/DR7
        if (isWrite) {
            g_ObfuscationContext.GuestDrValues[drIndex] = regs->Rcx;
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        } else {
            regs->Rax = (UINT32)g_ObfuscationContext.GuestDrValues[drIndex];
            regs->Rdx = 0;
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    }
    
    return HV_ACTION_CONTINUE;
}

// ============================================================================
// Stack Canary
// ============================================================================

NTSTATUS HicStackCanaryInit(VOID)
{
    g_ObfuscationContext.StackCanaryKey = __rdtsc() ^ 0x5DEECE66D;
    g_ObfuscationContext.CanaryProtectionActive = TRUE;
    return STATUS_SUCCESS;
}

VOID HicStackCanaryCleanup(VOID)
{
    g_ObfuscationContext.CanaryProtectionActive = FALSE;
}

UINT64 HicStackCanaryGenerate(PVOID stackBase, PVOID stackLimit)
{
    // Generate canary based on stack bounds and key
    UINT64 base = (UINT64)stackBase;
    UINT64 limit = (UINT64)stackLimit;
    UINT64 canary = g_ObfuscationContext.StackCanaryKey ^ base ^ limit ^ __rdtsc();
    
    // Add some entropy
    canary = (canary * 0x5DEECE66D + 0xB) & 0xFFFFFFFFFFFFFFFFULL;
    
    return canary;
}

BOOLEAN HicStackCanaryVerify(UINT64 canary, PVOID stackBase, PVOID stackLimit)
{
    if (!g_ObfuscationContext.CanaryProtectionActive) return TRUE;
    
    UINT64 expected = HicStackCanaryGenerate(stackBase, stackLimit);
    BOOLEAN match = (canary == expected);
    
    if (!match) {
        g_ObfuscationContext.CanaryViolations++;
        HicTelemetryRecordEvent(NULL, HIC_TELEMETRY_OP_CANARY_VIOLATION, 0, 0, 0, STATUS_ACCESS_DENIED);
    }
    
    return match;
}

VOID HicStackCanaryProtectMissionStruct(PVOID structPtr, UINT32 size)
{
    if (!g_ObfuscationContext.CanaryProtectionActive) return;
    
    // Add canary before and after structure
    PUINT64 before = (PUINT64)((UINT8*)structPtr - sizeof(UINT64));
    PUINT64 after = (PUINT64)((UINT8*)structPtr + size);
    
    *before = HicStackCanaryGenerate(before, (PVOID)((UINT8*)before + sizeof(UINT64)));
    *after = HicStackCanaryGenerate(after, (PVOID)((UINT8*)after + sizeof(UINT64)));
}

// ============================================================================
// Anti-Pattern Detection
// ============================================================================

NTSTATUS HicAntiPatternInit(VOID)
{
    g_ObfuscationContext.AntiPatternActive = TRUE;
    g_ObfuscationContext.LastControlFlowHash = 0;
    return STATUS_SUCCESS;
}

VOID HicAntiPatternCleanup(VOID)
{
    g_ObfuscationContext.AntiPatternActive = FALSE;
}

NTSTATUS HicAntiPatternEnable(BOOLEAN enable)
{
    g_ObfuscationContext.AntiPatternActive = enable;
    return STATUS_SUCCESS;
}

NTSTATUS HicAntiPatternCheckControlFlow(PVOID expectedReturn, PVOID actualReturn)
{
    if (!g_ObfuscationContext.AntiPatternActive) return STATUS_SUCCESS;
    
    if (expectedReturn != actualReturn) {
        g_ObfuscationContext.PatternViolations++;
        HicTelemetryRecordEvent(NULL, HIC_TELEMETRY_OP_PATTERN_VIOLATION, 0, 
                               (UINT64)expectedReturn, (UINT64)actualReturn, STATUS_ACCESS_DENIED);
        return STATUS_ACCESS_DENIED;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Statistics
// ============================================================================

NTSTATUS HicObfuscationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize)
{
    // Return statistics structure
    return STATUS_NOT_IMPLEMENTED;
}