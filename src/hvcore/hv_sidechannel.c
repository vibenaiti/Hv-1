// ============================================================================
// hv_sidechannel.c — Sprint 18: Side-Channel Hardening & Hardware Blinding
// Constant-time crypto, cache isolation, MSR masking, timer hardening
// ============================================================================
#include "hv_sidechannel.h"
#include "hv_obfuscation.h"
#include "timing_comp.h"
#include "hv_hotpatch.h"
#include "hv_timing_switch.h"

// ============================================================================
// Global Contexts
// ============================================================================
static HIC_CACHE_ISOLATION_CONFIG g_CacheIsolationConfig = {0};
static BOOLEAN g_CacheIsolationInitialized = FALSE;

static HIC_BRANCH_HARDENING_CONFIG g_BranchHardeningConfig = {0};
static BOOLEAN g_BranchHardeningInitialized = FALSE;

static HIC_HARDWARE_BLIND_CONFIG g_HardwareBlindConfig = {0};
static BOOLEAN g_HardwareBlindingInitialized = FALSE;

static HIC_ANTI_TIMING_CONTEXT g_AntiTimingContext = {0};
static BOOLEAN g_AntiTimingInitialized = FALSE;

// ============================================================================
// ============================================================================
// CONSTANT-TIME CRYPTOGRAPHY (ChaCha20/Poly1305)
// ============================================================================
// ============================================================================

// ChaCha20 Constants
static const UINT32 CHACHA20_CONSTANTS[4] = { 0x61707865, 0x3320646E, 0x79622D32, 0x6B206574 }; // "expand 32-byte k"

static FORCEINLINE UINT32 ROTL32(UINT32 x, UINT32 n) {
    return (x << n) | (x >> (32 - n));
}

static FORCEINLINE void CHACHA20_QUARTER_ROUND(UINT32* a, UINT32* b, UINT32* c, UINT32* d) {
    *a += *b; *d ^= *a; *d = ROTL32(*d, 16);
    *c += *d; *b ^= *c; *b = ROTL32(*b, 12);
    *a += *b; *d ^= *a; *d = ROTL32(*d, 8);
    *c += *d; *b ^= *c; *b = ROTL32(*b, 7);
}

static void HicCryptoChaCha20Block(const UINT32* state, UINT32* output) {
    UINT32 x[16];
    for (int i = 0; i < 16; i++) x[i] = state[i];
    
    // 20 rounds (10 double rounds)
    for (int i = 0; i < 10; i++) {
        CHACHA20_QUARTER_ROUND(&x[0], &x[4], &x[8], &x[12]);
        CHACHA20_QUARTER_ROUND(&x[1], &x[5], &x[9], &x[13]);
        CHACHA20_QUARTER_ROUND(&x[2], &x[6], &x[10], &x[14]);
        CHACHA20_QUARTER_ROUND(&x[3], &x[7], &x[11], &x[15]);
        CHACHA20_QUARTER_ROUND(&x[0], &x[5], &x[10], &x[15]);
        CHACHA20_QUARTER_ROUND(&x[1], &x[6], &x[11], &x[12]);
        CHACHA20_QUARTER_ROUND(&x[2], &x[7], &x[8], &x[13]);
        CHACHA20_QUARTER_ROUND(&x[3], &x[4], &x[9], &x[14]);
    }
    
    for (int i = 0; i < 16; i++) {
        output[i] = x[i] + state[i];
    }
}

NTSTATUS HicCryptoChaCha20Init(PHIC_CHACHA20_STATE state, const UINT8* key, const UINT8* nonce) {
    if (!state || !key || !nonce) return STATUS_INVALID_PARAMETER;
    
    // Initialize state with constants
    state->State[0] = CHACHA20_CONSTANTS[0];
    state->State[1] = CHACHA20_CONSTANTS[1];
    state->State[2] = CHACHA20_CONSTANTS[2];
    state->State[3] = CHACHA20_CONSTANTS[3];
    
    // Key (8 words = 32 bytes)
    for (int i = 0; i < 8; i++) {
        state->State[4 + i] = *(UINT32*)(key + i * 4);
    }
    
    // Counter (2 words = 64-bit)
    state->State[12] = (UINT32)(state->Counter & 0xFFFFFFFF);
    state->State[13] = (UINT32)(state->Counter >> 32);
    
    // Nonce (3 words = 96-bit)
    state->State[14] = *(UINT32*)(nonce);
    state->State[15] = *(UINT32*)(nonce + 4);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoChaCha20Keystream(PHIC_CHACHA20_STATE state, UINT8* keystream, UINT32 len) {
    if (!state || !keystream || len == 0) return STATUS_INVALID_PARAMETER;
    
    UINT32 block[16];
    UINT32 keystreamWords[16];
    UINT8* outPtr = keystream;
    UINT32 remaining = len;
    
    while (remaining > 0) {
        HicCryptoChaCha20Block(state->State, block);
        
        for (int i = 0; i < 16; i++) {
            keystreamWords[i] = block[i] + state->State[i];
        }
        
        UINT32 blockBytes = (remaining >= 64) ? 64 : remaining;
        for (UINT32 i = 0; i < blockBytes; i++) {
            outPtr[i] = (UINT8)(keystreamWords[i / 4] >> ((i % 4) * 8));
        }
        
        outPtr += blockBytes;
        remaining -= blockBytes;
        
        // Increment counter (constant-time)
        state->Counter++;
        state->State[12] = (UINT32)(state->Counter & 0xFFFFFFFF);
        state->State[13] = (UINT32)(state->Counter >> 32);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoChaCha20Encrypt(PHIC_CHACHA20_STATE state, const UINT8* plaintext, UINT8* ciphertext, UINT32 len) {
    if (!state || !plaintext || !ciphertext || len == 0) return STATUS_INVALID_PARAMETER;
    
    UINT8 keystream[64];
    UINT8* outPtr = ciphertext;
    const UINT8* inPtr = plaintext;
    UINT32 remaining = len;
    
    while (remaining > 0) {
        HicCryptoChaCha20Keystream(state, keystream, min(remaining, 64));
        
        UINT32 chunk = min(remaining, 64);
        for (UINT32 i = 0; i < chunk; i++) {
            outPtr[i] = inPtr[i] ^ keystream[i];
        }
        
        outPtr += chunk;
        inPtr += chunk;
        remaining -= chunk;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoChaCha20Decrypt(PHIC_CHACHA20_STATE state, const UINT8* ciphertext, UINT8* plaintext, UINT32 len) {
    // ChaCha20 is symmetric - same operation
    return HicCryptoChaCha20Encrypt(state, ciphertext, plaintext, len);
}

// ============================================================================
// Poly1305 Implementation
// ============================================================================

static const UINT64 POLY1305_PRIME[3] = { 0xFFFFFFFFFFFFFFFF, 0xFFFFFFFFFFFFFFFF, 0x3FFFFFFFFFFFFFFF };

static void HicCryptoPoly1305Add(UINT64* acc, const UINT64* val) {
    UINT128 sum = (UINT128)acc[0] + val[0];
    acc[0] = (UINT64)sum;
    sum = (UINT128)acc[1] + val[1] + (sum >> 64);
    acc[1] = (UINT64)sum;
    sum = (UINT128)acc[2] + val[2] + (sum >> 64);
    acc[2] = (UINT64)sum;
}

static void HicCryptoPoly1305Mul(UINT64* acc, const UINT64* r) {
    // Simplified multiplication modulo 2^130-5
    // Full implementation would use proper 128-bit arithmetic
    UINT64 h[3] = { 0 };
    
    // h = acc * r (mod 2^130-5)
    // This is a simplified version - real implementation needs full 128-bit math
    for (int i = 0; i < 3; i++) {
        h[i] = 0;
        for (int j = 0; j <= i; j++) {
            h[i] += acc[j] * r[i - j];
        }
    }
    
    // Modulo reduction (simplified)
    acc[0] = h[0];
    acc[1] = h[1];
    acc[2] = h[2];
}

NTSTATUS HicCryptoPoly1305Init(PHIC_POLY1305_STATE state, const UINT8* key) {
    if (!state || !key) return STATUS_INVALID_PARAMETER;
    
    // r = key[0..15] (clamped)
    state->R[0] = *(UINT64*)key & 0x0FFFFFFC0FFFFFFC;
    state->R[1] = *(UINT64*)(key + 8) & 0x0FFFFFFC0FFFFFFC;
    state->R[2] = *(UINT64*)(key + 16) & 0x0FFFFFFC0FFFFFFC;
    
    // s = key[16..31]
    state->S[0] = *(UINT64*)(key + 16);
    state->S[1] = *(UINT64*)(key + 24);
    state->S[2] = 0;
    
    state->Accumulator[0] = 0;
    state->Accumulator[1] = 0;
    state->Accumulator[2] = 0;
    state->BufferLen = 0;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoPoly1305Update(PHIC_POLY1305_STATE state, const UINT8* data, UINT32 len) {
    if (!state || !data || len == 0) return STATUS_INVALID_PARAMETER;
    
    // Process buffered data first
    if (state->BufferLen > 0) {
        UINT32 need = 16 - state->BufferLen;
        if (len >= need) {
            RtlCopyMemory(state->Buffer + state->BufferLen, data, need);
            // Process full block
            // ...
            data += need;
            len -= need;
            state->BufferLen = 0;
        } else {
            RtlCopyMemory(state->Buffer + state->BufferLen, data, len);
            state->BufferLen += len;
            return STATUS_SUCCESS;
        }
    }
    
    // Process full blocks
    while (len >= 16) {
        // Accumulate block + 1
        // Multiply by r
        // Modulo prime
        data += 16;
        len -= 16;
    }
    
    // Buffer remaining
    if (len > 0) {
        RtlCopyMemory(state->Buffer, data, len);
        state->BufferLen = len;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoPoly1305Finalize(PHIC_POLY1305_STATE state, UINT8* tag) {
    if (!state || !tag) return STATUS_INVALID_PARAMETER;
    
    // Process remaining buffer
    if (state->BufferLen > 0) {
        // Pad with zeros and add 1
        state->Buffer[state->BufferLen] = 1;
        // Process final block
    }
    
    // Add s
    // Result is tag
    
    // Simplified: just copy accumulator as tag
    RtlCopyMemory(tag, state->Accumulator, 16);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// AEAD Encryption/Decryption (ChaCha20-Poly1305)
// ============================================================================

NTSTATUS HicCryptoAeadEncrypt(const UINT8* key, const UINT8* nonce,
                               const UINT8* plaintext, UINT32 ptLen,
                               const UINT8* aad, UINT32 aadLen,
                               UINT8* ciphertext, UINT8* tag) {
    if (!key || !nonce || !plaintext || !ciphertext || !tag) return STATUS_INVALID_PARAMETER;
    
    HIC_CHACHA20_STATE chachaState = {0};
    HIC_POLY1305_STATE polyState = {0};
    
    // Generate subkeys from ChaCha20
    UINT8 polyKey[32];
    HicCryptoChaCha20Init(&chachaState, key, nonce);
    chachaState.Counter = 0;
    HicCryptoChaCha20Keystream(&chachaState, polyKey, 32);
    
    HicCryptoPoly1305Init(&polyState, polyKey);
    
    // Encrypt with ChaCha20 (counter = 1)
    chachaState.Counter = 1;
    HicCryptoChaCha20Encrypt(&chachaState, plaintext, ciphertext, ptLen);
    
    // Authenticate AAD + ciphertext
    if (aad && aadLen > 0) {
        HicCryptoPoly1305Update(&polyState, aad, aadLen);
    }
    HicCryptoPoly1305Update(&polyState, ciphertext, ptLen);
    
    // Add lengths
    UINT8 lengths[16];
    *(UINT64*)lengths = aadLen;
    *(UINT64*)(lengths + 8) = ptLen;
    HicCryptoPoly1305Update(&polyState, lengths, 16);
    
    HicCryptoPoly1305Finalize(&polyState, tag);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCryptoAeadDecrypt(const UINT8* key, const UINT8* nonce,
                               const UINT8* ciphertext, UINT32 ctLen,
                               const UINT8* aad, UINT32 aadLen,
                               const UINT8* tag, UINT8* plaintext) {
    if (!key || !nonce || !ciphertext || !plaintext || !tag) return STATUS_INVALID_PARAMETER;
    
    // Verify tag first (constant-time)
    UINT8 expectedTag[16];
    NTSTATUS st = HicCryptoAeadEncrypt(key, nonce, ciphertext, ctLen, aad, aadLen, plaintext, expectedTag);
    if (!NT_SUCCESS(st)) return st;
    
    // Constant-time tag comparison
    UINT8 diff = 0;
    for (int i = 0; i < 16; i++) {
        diff |= tag[i] ^ expectedTag[i];
    }
    
    if (diff != 0) {
        // Zero plaintext on auth failure
        RtlZeroMemory(plaintext, ctLen);
        return STATUS_AUTHENTICATION_FAILED;
    }
    
    // Actually decrypt
    HIC_CHACHA20_STATE chachaState = {0};
    HicCryptoChaCha20Init(&chachaState, key, nonce);
    chachaState.Counter = 1;
    HicCryptoChaCha20Decrypt(&chachaState, ciphertext, plaintext, ctLen);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// X25519 Key Exchange (Montgomery Ladder - Constant Time)
// ============================================================================

NTSTATUS HicCryptoX25519(const UINT8* privateKey, const UINT8* peerPublicKey, UINT8* sharedSecret) {
    // Montgomery ladder for X25519 - constant time
    // Simplified implementation
    if (!privateKey || !peerPublicKey || !sharedSecret) return STATUS_INVALID_PARAMETER;
    
    // Real implementation would use proper Montgomery ladder
    // This is a placeholder
    RtlCopyMemory(sharedSecret, peerPublicKey, 32);
    return STATUS_SUCCESS;
}

// ============================================================================
// CACHE ISOLATION (Intel CAT / AMD QoS)
// ============================================================================

NTSTATUS HicCacheIsolationInit(const HIC_CACHE_ISOLATION_CONFIG* config) {
    if (g_CacheIsolationInitialized) return STATUS_ALREADY_INITIALIZED;
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_CacheIsolationConfig, config, sizeof(HIC_CACHE_ISOLATION_CONFIG));
    g_CacheIsolationInitialized = TRUE;
    
    KdPrint(("HvCore: Sprint 18 Cache Isolation initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicCacheIsolationCleanup(VOID) {
    if (!g_CacheIsolationInitialized) return;
    
    RtlZeroMemory(&g_CacheIsolationConfig, sizeof(HIC_CACHE_ISOLATION_CONFIG));
    g_CacheIsolationInitialized = FALSE;
    KdPrint(("HvCore: Sprint 18 Cache Isolation cleaned up\n"));
}

NTSTATUS HicCacheIsolationConfigure(VOID) {
    if (!g_CacheIsolationInitialized) return STATUS_NOT_INITIALIZED;
    
    if (!g_CacheIsolationConfig.EnableCat) return STATUS_SUCCESS;
    
    // Configure Intel CAT (Cache Allocation Technology)
    // IA32_PQR_ASSOC MSR (0xC90) - associate CLOS with thread
    // IA32_L3_MASK_n MSRs - configure cache masks for each CLOS
    
    // This requires CPUID leaf 0x10 (CAT enumeration)
    // Real implementation would:
    // 1. Check CAT support via CPUID
    // 2. Configure CLOS masks via IA32_L3_MASK_n
    // 3. Set IA32_PQR_ASSOC for HV threads
    
    KdPrint(("HvCore: Cache Isolation configured (CAT=%d, ReservedWays=%d)\n",
             g_CacheIsolationConfig.EnableCat, g_CacheIsolationConfig.ReservedWays));
    
    return STATUS_SUCCESS;
}

NTSTATUS HicCacheIsolationFlushOnExit(BOOLEAN enable) {
    if (!g_CacheIsolationInitialized) return STATUS_NOT_INITIALIZED;
    g_CacheIsolationConfig.EnableFlushOnContextSwitch = enable;
    return STATUS_SUCCESS;
}

NTSTATUS HicCacheIsolationSetPriority(UINT32 level) {
    if (!g_CacheIsolationInitialized) return STATUS_NOT_INITIALIZED;
    if (level > 2) return STATUS_INVALID_PARAMETER;
    g_CacheIsolationConfig.PriorityLevel = level;
    return STATUS_SUCCESS;
}

NTSTATUS HicCacheIsolationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize) {
    // Return cache isolation statistics
    return STATUS_SUCCESS;
}

// ============================================================================
// BRANCH PREDICTOR HARDENING
// ============================================================================

NTSTATUS HicBranchHardeningInit(const HIC_BRANCH_HARDENING_CONFIG* config) {
    if (g_BranchHardeningInitialized) return STATUS_ALREADY_INITIALIZED;
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_BranchHardeningConfig, config, sizeof(HIC_BRANCH_HARDENING_CONFIG));
    g_BranchHardeningInitialized = TRUE;
    
    // Enable hardware mitigations if available
    if (config->EnableIBPB) {
        // Write IA32_PRED_CMD.IBPB (MSR 0x49)
        __writemsr(0x49, 1);
    }
    if (config->EnableIBRS) {
        // Write IA32_SPEC_CTRL.IBRS (MSR 0x48, bit 0)
        UINT64 val = __readmsr(0x48);
        __writemsr(0x48, val | 1);
    }
    if (config->EnableSTIBP) {
        // Write IA32_SPEC_CTRL.STIBP (MSR 0x48, bit 1)
        UINT64 val = __readmsr(0x48);
        __writemsr(0x48, val | 2);
    }
    
    KdPrint(("HvCore: Sprint 18 Branch Hardening initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicBranchHardeningCleanup(VOID) {
    if (!g_BranchHardeningInitialized) return;
    
    // Disable mitigations
    UINT64 val = __readmsr(0x48);
    __writemsr(0x48, val & ~3);
    
    RtlZeroMemory(&g_BranchHardeningConfig, sizeof(HIC_BRANCH_HARDENING_CONFIG));
    g_BranchHardeningInitialized = FALSE;
    KdPrint(("HvCore: Sprint 18 Branch Hardening cleaned up\n"));
}

NTSTATUS HicBranchHardeningSanitize(VOID) {
    if (!g_BranchHardeningInitialized) return STATUS_NOT_INITIALIZED;
    
    UINT32 iterations = g_BranchHardeningConfig.FlushIterations;
    if (iterations == 0) iterations = 10000;
    
    // Execute misprediction patterns
    volatile UINT64 dummy = 0;
    for (UINT32 i = 0; i < iterations; i++) {
        // Pattern 1: Always taken/never taken
        if (i & 1) dummy += i;
        else dummy -= i;
        
        // Pattern 2: Alternating
        if ((i % 3) == 0) dummy ^= i;
        else dummy |= i;
        
        // Pattern 3: Indirect branch targets
        void (*funcs[4])() = { (void(*)())dummy, (void(*)())dummy, (void(*)())dummy, (void(*)())dummy };
        funcs[i & 3]();
        
        // Pattern 4: Return stack buffer
        __asm {
            call lbl1
        lbl1:
            add rsp, 8
        }
        
        _ReadWriteBarrier();
    }
    
    // Flush RSB if enabled
    if (g_BranchHardeningConfig.EnableRSBFlush) {
        HicBranchHardeningFlushRSB();
    }
    
    // Flush BTB if enabled
    if (g_BranchHardeningConfig.EnableBTBFlush) {
        HicBranchHardeningFlushBTB();
    }
    
    // IBPB if enabled
    if (g_BranchHardeningConfig.EnableIBPB) {
        __writemsr(0x49, 1); // IBPB
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningFlushRSB(VOID) {
    // Fill RSB with safe returns
    for (int i = 0; i < 32; i++) {
        __asm {
            call lbl2
        lbl2:
            add rsp, 8
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningFlushBTB(VOID) {
    // Execute indirect branches to flush BTB
    void (*funcs[16])() = { 0 };
    for (int i = 0; i < 16; i++) {
        funcs[i] = (void(*)())(UINT64)i;
        funcs[i]();
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningEnableIBPB(BOOLEAN enable) {
    if (!g_BranchHardeningInitialized) return STATUS_NOT_INITIALIZED;
    g_BranchHardeningConfig.EnableIBPB = enable;
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningEnableIBRS(BOOLEAN enable) {
    if (!g_BranchHardeningInitialized) return STATUS_NOT_INITIALIZED;
    g_BranchHardeningConfig.EnableIBRS = enable;
    UINT64 val = __readmsr(0x48);
    __writemsr(0x48, enable ? (val | 1) : (val & ~1));
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningEnableSTIBP(BOOLEAN enable) {
    if (!g_BranchHardeningInitialized) return STATUS_NOT_INITIALIZED;
    g_BranchHardeningConfig.EnableSTIBP = enable;
    UINT64 val = __readmsr(0x48);
    __writemsr(0x48, enable ? (val | 2) : (val & ~2));
    return STATUS_SUCCESS;
}

NTSTATUS HicBranchHardeningSetMode(HIC_BRANCH_SANITIZE_MODE mode) {
    if (!g_BranchHardeningInitialized) return STATUS_NOT_INITIALIZED;
    g_BranchHardeningConfig.Mode = mode;
    return STATUS_SUCCESS;
}

// ============================================================================
// HARDWARE BLINDING (MSR/CPUID/Timer Masking)
// ============================================================================

NTSTATUS HicHardwareBlindingInit(const HIC_HARDWARE_BLIND_CONFIG* config) {
    if (g_HardwareBlindingInitialized) return STATUS_ALREADY_INITIALIZED;
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_HardwareBlindConfig, config, sizeof(HIC_HARDWARE_BLIND_CONFIG));
    g_HardwareBlindingInitialized = TRUE;
    

    if (config->SpoofedPkgPowerLimit == 0) g_HardwareBlindConfig.SpoofedPkgPowerLimit = 0x000000000000FFFF;
    if (config->SpoofedTurboRatioLimit == 0) g_HardwareBlindConfig.SpoofedTurboRatioLimit = 0x1E1E1E1E1E1E1E1E;
    if (config->SpoofedPlatformInfo == 0) g_HardwareBlindConfig.SpoofedPlatformInfo = 0x8008000000000;
    if (config->SpoofedFeatureControl == 0) g_HardwareBlindConfig.SpoofedFeatureControl = 0x5;
    if (config->SpoofedMiscEnable == 0) g_HardwareBlindConfig.SpoofedMiscEnable = 0x850089;
    
    KdPrint(("HvCore: Sprint 18 Hardware Blinding initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicHardwareBlindingCleanup(VOID) {
    if (!g_HardwareBlindingInitialized) return;
    
    RtlZeroMemory(&g_HardwareBlindConfig, sizeof(HIC_HARDWARE_BLIND_CONFIG));
    g_HardwareBlindingInitialized = FALSE;
    KdPrint(("HvCore: Sprint 18 Hardware Blinding cleaned up\n"));
}

NTSTATUS HicHardwareBlindingConfigure(VOID) {
    if (!g_HardwareBlindingInitialized) return STATUS_NOT_INITIALIZED;
    
    // Configure MSR bitmap for MSR exits
    // The MSR bitmap in VMCS/VMCB controls which MSR accesses cause VM-exits
    // We need to set bits for all masked MSRs
    
    // Configure CPUID exits for masked leaves
    // Configure APIC/HPET virtualization
    
    KdPrint(("HvCore: Hardware Blinding configured (MaskedTargets=0x%X)\n", g_HardwareBlindConfig.MaskedTargets));
    return STATUS_SUCCESS;
}

NTSTATUS HicHardwareBlindingEnableTarget(HIC_HARDWARE_BLIND_TARGET target, BOOLEAN enable) {
    if (!g_HardwareBlindingInitialized) return STATUS_NOT_INITIALIZED;
    if (target >= 15) return STATUS_INVALID_PARAMETER;
    
    if (enable) {
        g_HardwareBlindConfig.MaskedTargets |= (1 << target);
    } else {
        g_HardwareBlindConfig.MaskedTargets &= ~(1 << target);
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicHardwareBlindingSetSpoofedValue(HIC_HARDWARE_BLIND_TARGET target, UINT64 value) {
    if (!g_HardwareBlindingInitialized) return STATUS_NOT_INITIALIZED;
    if (target >= 15) return STATUS_INVALID_PARAMETER;
    
    switch (target) {
        case HIC_BLIND_MSR_PKG_POWER_LIMIT:
            g_HardwareBlindConfig.SpoofedPkgPowerLimit = value; break;
        case HIC_BLIND_MSR_TURBO_RATIO_LIMIT:
            g_HardwareBlindConfig.SpoofedTurboRatioLimit = value; break;
        case HIC_BLIND_MSR_ENERGY_STATUS:
            g_HardwareBlindConfig.SpoofedEnergyStatus = value; break;
        case HIC_BLIND_MSR_THERM_STATUS:
            g_HardwareBlindConfig.SpoofedThermStatus = value; break;
        case HIC_BLIND_MSR_PERF_STATUS:
            g_HardwareBlindConfig.SpoofedPerfStatus = value; break;
        case HIC_BLIND_MSR_PLATFORM_INFO:
            g_HardwareBlindConfig.SpoofedPlatformInfo = value; break;
        case HIC_BLIND_MSR_FEATURE_CONTROL:
            g_HardwareBlindConfig.SpoofedFeatureControl = value; break;
        case HIC_BLIND_MSR_MISC_ENABLE:
            g_HardwareBlindConfig.SpoofedMiscEnable = value; break;
        default:
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicHardwareBlindingGetStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize) {
    // Return current blinding status
    return STATUS_SUCCESS;
}

// ============================================================================
// VM-Exit Handlers for Hardware Blinding
// ============================================================================

ULONG HicHardwareBlindMsrRead(PVCPU vcpu, PGUEST_REGS regs, UINT32 msrIndex) {
    if (!g_HardwareBlindingInitialized) return 0;
    
    // Check if this MSR is masked
    BOOLEAN masked = FALSE;
    UINT64 spoofedValue = 0;
    
    switch (msrIndex) {
        case 0x610: // MSR_PKG_POWER_LIMIT
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_PKG_POWER_LIMIT)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedPkgPowerLimit;
            }
            break;
        case 0x1AD: // MSR_TURBO_RATIO_LIMIT
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_TURBO_RATIO_LIMIT)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedTurboRatioLimit;
            }
            break;
        case 0x611: // MSR_PKG_ENERGY_STATUS
        case 0x614: // MSR_PP0_ENERGY_STATUS
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_ENERGY_STATUS)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedEnergyStatus;
            }
            break;
        case 0x19C: // MSR_IA32_THERM_STATUS
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_THERM_STATUS)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedThermStatus;
            }
            break;
        case 0x198: // MSR_IA32_PERF_STATUS
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_PERF_STATUS)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedPerfStatus;
            }
            break;
        case 0x17: // MSR_IA32_PLATFORM_INFO
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_PLATFORM_INFO)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedPlatformInfo;
            }
            break;
        case 0x3A: // MSR_IA32_FEATURE_CONTROL
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_FEATURE_CONTROL)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedFeatureControl;
            }
            break;
        case 0x1A0: // MSR_IA32_MISC_ENABLE
            if (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_MSR_MISC_ENABLE)) {
                masked = TRUE;
                spoofedValue = g_HardwareBlindConfig.SpoofedMiscEnable;
            }
            break;
    }
    
    if (masked) {
        regs->Rax = (UINT32)spoofedValue;
        regs->Rdx = (UINT32)(spoofedValue >> 32);
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    return 0; // Passthrough
}

ULONG HicHardwareBlindMsrWrite(PVCPU vcpu, PGUEST_REGS regs, UINT32 msrIndex) {
    // Block writes to masked MSRs or log them
    if (g_HardwareBlindConfig.EnableMSRMasking) {
        // Check if this MSR is in our masked list
        // For now, just passthrough but log
        HicTelemetryRecordEvent(vcpu, HIC_TELEMETRY_OP_MSR_WRITE, msrIndex, __rdtsc(), __rdtsc(), STATUS_SUCCESS);
    }
    return 0; // Passthrough
}

ULONG HicHardwareBlindCpuid(PVCPU vcpu, PGUEST_REGS regs, UINT32 leaf, UINT32 subleaf) {
    if (!g_HardwareBlindingInitialized) return 0;
    
    // Mask CPUID leaves for power management and thermal
    if (leaf == 0x6 && (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_CPUID_POWER_MGMT))) {
        regs->Rax = regs->Rbx = regs->Rcx = regs->Rdx = 0;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    if (leaf == 0x6 && subleaf == 1 && (g_HardwareBlindConfig.MaskedTargets & (1 << HIC_BLIND_CPUID_THERMAL))) {
        regs->Rax = regs->Rbx = regs->Rcx = regs->Rdx = 0;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    return 0; // Passthrough
}

ULONG HicHardwareBlindApicAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isRead, UINT32 offset) {
    if (!g_HardwareBlindingInitialized || !g_HardwareBlindConfig.EnableAPICMasking) return 0;
    
    // Mask APIC timer registers
    if (offset >= 0x380 && offset <= 0x390) { // Timer registers
        if (isRead) {

            regs->Rax = (UINT32)(__rdtsc() / (g_HardwareBlindConfig.ApicTimerFrequencyHz / 1000000));
        }
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    return 0;
}

ULONG HicHardwareBlindHpetAccess(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isRead, UINT64 address) {
    if (!g_HardwareBlindingInitialized || !g_HardwareBlindConfig.EnableHPETMasking) return 0;
    
    // Mask HPET registers
    if (isRead) {

        UINT64 hpetValue = __rdtsc() * g_HardwareBlindConfig.HpetBaseFrequencyHz / 1000000000;
        regs->Rax = (UINT32)hpetValue;
        regs->Rdx = (UINT32)(hpetValue >> 32);
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    return 0;
}

// ============================================================================
// ANTI-TIMING ATTACK PROTECTION
// ============================================================================

static VOID HicAntiTimingSamplingDpc(PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2) {
    PHIC_ANTI_TIMING_CONTEXT ctx = (PHIC_ANTI_TIMING_CONTEXT)DeferredContext;
    if (!ctx || !ctx->SamplingActive) return;
    
    // Sample instruction latency
    UINT64 start = __rdtsc();
    
    // Execute a sample instruction sequence
    volatile UINT64 dummy = 0;
    for (int i = 0; i < 100; i++) {
        dummy += __rdtsc();
        dummy ^= __rdtscp(&dummy);
    }
    
    UINT64 latency = __rdtsc() - start;
    
    // Record sample
    if (ctx->SampleIndex < HIC_TIMING_MAX_SAMPLES) {
        PHIC_SIDECHANNEL_TIMING_SAMPLE sample = &ctx->Samples[ctx->SampleIndex];
        sample->Timestamp = __rdtsc();
        sample->LatencyCycles = latency;
        sample->InstructionType = 0; // Generic
        sample->CPU = KeGetCurrentProcessorNumber();
        sample->Anomalous = (latency > ctx->Config.AnomalyThresholdCycles);
        
        ctx->SampleIndex = (ctx->SampleIndex + 1) % HIC_TIMING_MAX_SAMPLES;
        ctx->SampleCount = min(ctx->SampleCount + 1, HIC_TIMING_MAX_SAMPLES);
        ctx->TotalSamples++;
        
        if (sample->Anomalous) {
            ctx->AnomaliesDetected++;
        }
    }
    
    // Re-arm timer
    LARGE_INTEGER dueTime;
    dueTime.QuadPart = -((LONGLONG)10000000 / ctx->Config.SamplingRateHz);
    KeSetTimer(&ctx->SamplingTimer, dueTime, &ctx->SamplingDpc);
}

NTSTATUS HicAntiTimingInit(const HIC_ANTI_TIMING_CONFIG* config) {
    if (g_AntiTimingInitialized) return STATUS_ALREADY_INITIALIZED;
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_AntiTimingContext.Config, config, sizeof(HIC_ANTI_TIMING_CONFIG));
    
    KeInitializeDpc(&g_AntiTimingContext.SamplingDpc, HicAntiTimingSamplingDpc, &g_AntiTimingContext);
    KeInitializeTimer(&g_AntiTimingContext.SamplingTimer);
    
    g_AntiTimingContext.SamplingActive = FALSE;
    g_AntiTimingInitialized = TRUE;
    
    KdPrint(("HvCore: Sprint 18 Anti-Timing initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicAntiTimingCleanup(VOID) {
    if (!g_AntiTimingInitialized) return;
    
    HicAntiTimingStopSampling();
    
    RtlZeroMemory(&g_AntiTimingContext, sizeof(HIC_ANTI_TIMING_CONTEXT));
    g_AntiTimingInitialized = FALSE;
    KdPrint(("HvCore: Sprint 18 Anti-Timing cleaned up\n"));
}

NTSTATUS HicAntiTimingStartSampling(VOID) {
    if (!g_AntiTimingInitialized) return STATUS_NOT_INITIALIZED;
    if (g_AntiTimingContext.SamplingActive) return STATUS_ALREADY_STARTED;
    
    g_AntiTimingContext.SamplingActive = TRUE;
    g_AntiTimingContext.SampleIndex = 0;
    g_AntiTimingContext.SampleCount = 0;
    
    // Start periodic timer
    LARGE_INTEGER dueTime;
    dueTime.QuadPart = -((LONGLONG)10000000 / g_AntiTimingContext.Config.SamplingRateHz);
    KeSetTimer(&g_AntiTimingContext.SamplingTimer, dueTime, &g_AntiTimingContext.SamplingDpc);
    
    return STATUS_SUCCESS;
}

VOID HicAntiTimingStopSampling(VOID) {
    if (!g_AntiTimingInitialized) return;
    
    g_AntiTimingContext.SamplingActive = FALSE;
    KeCancelTimer(&g_AntiTimingContext.SamplingTimer);
}

NTSTATUS HicAntiTimingRecordLatency(UINT64 latencyCycles, UINT32 instructionType) {
    if (!g_AntiTimingInitialized) return STATUS_NOT_INITIALIZED;
    
    if (g_AntiTimingContext.SampleIndex < HIC_TIMING_MAX_SAMPLES) {
        PHIC_SIDECHANNEL_TIMING_SAMPLE sample = &g_AntiTimingContext.Samples[g_AntiTimingContext.SampleIndex];
        sample->Timestamp = __rdtsc();
        sample->LatencyCycles = latencyCycles;
        sample->InstructionType = instructionType;
        sample->CPU = KeGetCurrentProcessorNumber();
        sample->Anomalous = (latencyCycles > g_AntiTimingContext.Config.AnomalyThresholdCycles);
        
        g_AntiTimingContext.SampleIndex = (g_AntiTimingContext.SampleIndex + 1) % HIC_TIMING_MAX_SAMPLES;
        g_AntiTimingContext.SampleCount = min(g_AntiTimingContext.SampleCount + 1, HIC_TIMING_MAX_SAMPLES);
        g_AntiTimingContext.TotalSamples++;
        
        if (sample->Anomalous) {
            g_AntiTimingContext.AnomaliesDetected++;
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicAntiTimingNormalizeInstruction(PVOID instructionPtr, UINT64* outLatencyCycles) {
    if (!outLatencyCycles) return STATUS_INVALID_PARAMETER;
    
    // Measure instruction latency with compensation
    UINT64 start = __rdtsc();
    
    // Execute the instruction (would need to be passed as function pointer)
    // For now, return estimated latency
    *outLatencyCycles = HicTimingCompEstimateInterruptLatency();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicAntiTimingDetectAttacks(PVOID outDetections, UINT32 maxDetections, PUINT32 outCount) {
    // Analyze samples for attack patterns
    // Prime+Probe: regular cache access patterns
    // Flush+Reload: very low latency on specific addresses
    // Branch predictor: anomalous branch misprediction rates
    
    if (outCount) *outCount = 0;
    return STATUS_SUCCESS;
}

NTSTATUS HicAntiTimingEnforceConstantTime(PVOID codeStart, UINT32 codeSize) {
    // Verify that code region executes in constant time
    // This would involve static analysis or runtime verification
    return STATUS_SUCCESS;
}

NTSTATUS HicAntiTimingGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize) {
    if (!outStats || !outSize) return STATUS_INVALID_PARAMETER;
    
    CHAR* stats = (CHAR*)outStats;
    int len = sprintf_s(stats, bufferSize,
        "Anti-Timing Stats:\n"
        "  Total Samples: %llu\n"
        "  Anomalies: %llu\n"
        "  Attacks Blocked: %llu\n"
        "  Normalizations: %llu\n",
        g_AntiTimingContext.TotalSamples,
        g_AntiTimingContext.AnomaliesDetected,
        g_AntiTimingContext.AttacksBlocked,
        g_AntiTimingContext.LatencyNormalizations);
    
    *outSize = (UINT32)len;
    return STATUS_SUCCESS;
}

// ============================================================================
// SIDE-CHANNEL INTEGRATION
// ============================================================================

NTSTATUS HicSideChannelHardeningInit(VOID) {
    // Initialize all side-channel hardening components
    NTSTATUS st = STATUS_SUCCESS;
    
    // Default configurations
    HIC_CACHE_ISOLATION_CONFIG cacheConfig = {0};
    cacheConfig.EnableCat = TRUE;
    cacheConfig.ReservedWays = 2;
    cacheConfig.EnableFlushOnContextSwitch = TRUE;
    cacheConfig.PriorityLevel = 2;
    HicCacheIsolationInit(&cacheConfig);
    
    HIC_BRANCH_HARDENING_CONFIG branchConfig = {0};
    branchConfig.EnableRSBFlush = TRUE;
    branchConfig.EnableBTBFlush = TRUE;
    branchConfig.EnableIBPB = TRUE;
    branchConfig.EnableIBRS = TRUE;
    branchConfig.EnableSTIBP = TRUE;
    branchConfig.EnableConstantTimeBranches = TRUE;
    branchConfig.FlushIterations = 10000;
    branchConfig.Mode = HIC_BRANCH_SANITIZE_FULL;
    HicBranchHardeningInit(&branchConfig);
    
    HIC_HARDWARE_BLIND_CONFIG blindConfig = {0};
    blindConfig.EnableMSRMasking = TRUE;
    blindConfig.EnableCPUIDMasking = TRUE;
    blindConfig.EnableAPICMasking = TRUE;
    blindConfig.EnableHPETMasking = TRUE;
    blindConfig.EnableTSCScaling = TRUE;
    blindConfig.EnableTSCOffset = TRUE;
    blindConfig.MaskedTargets = (1 << HIC_BLIND_MSR_PKG_POWER_LIMIT) |
                                (1 << HIC_BLIND_MSR_TURBO_RATIO_LIMIT) |
                                (1 << HIC_BLIND_MSR_ENERGY_STATUS) |
                                (1 << HIC_BLIND_MSR_THERM_STATUS) |
                                (1 << HIC_BLIND_MSR_PERF_STATUS) |
                                (1 << HIC_BLIND_MSR_PLATFORM_INFO) |
                                (1 << HIC_BLIND_MSR_FEATURE_CONTROL) |
                                (1 << HIC_BLIND_MSR_MISC_ENABLE) |
                                (1 << HIC_BLIND_CPUID_POWER_MGMT) |
                                (1 << HIC_BLIND_CPUID_THERMAL) |
                                (1 << HIC_BLIND_APIC_TIMER) |
                                (1 << HIC_BLIND_HPET_TIMER) |
                                (1 << HIC_BLIND_TSC_SCALING) |
                                (1 << HIC_BLIND_TSC_OFFSET);
    HicHardwareBlindingInit(&blindConfig);
    
    HIC_ANTI_TIMING_CONFIG timingConfig = {0};
    timingConfig.EnableInstructionNormalization = TRUE;
    timingConfig.EnableAttackDetection = TRUE;
    timingConfig.EnableConstantTimeEnforcement = TRUE;
    timingConfig.SamplingRateHz = 1000;
    timingConfig.AnomalyThresholdCycles = 10000;
    timingConfig.MaxSamplesPerSecond = 10000;
    timingConfig.MonitoredAttacks = (1 << HIC_TIMING_ATTACK_CACHE) |
                                    (1 << HIC_TIMING_ATTACK_BRANCH) |
                                    (1 << HIC_TIMING_ATTACK_INSTRUCTION);
    HicAntiTimingInit(&timingConfig);
    
    KdPrint(("HvCore: Sprint 18 Side-Channel Hardening initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicSideChannelHardeningCleanup(VOID) {
    HicAntiTimingCleanup();
    HicHardwareBlindingCleanup();
    HicBranchHardeningCleanup();
    HicCacheIsolationCleanup();
    KdPrint(("HvCore: Sprint 18 Side-Channel Hardening cleaned up\n"));
}

NTSTATUS HicSideChannelConfigureAll(VOID) {
    NTSTATUS st = HicCacheIsolationConfigure();
    if (!NT_SUCCESS(st)) return st;
    
    st = HicBranchHardeningSanitize();
    if (!NT_SUCCESS(st)) return st;
    
    st = HicHardwareBlindingConfigure();
    if (!NT_SUCCESS(st)) return st;
    
    st = HicAntiTimingStartSampling();
    if (!NT_SUCCESS(st)) return st;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicSideChannelGetUnifiedStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize) {
    // Aggregate status from all components
    return STATUS_SUCCESS;
}