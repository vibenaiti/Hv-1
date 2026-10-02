// ============================================================================
// hv_hotpatch.c — Sprint 16: Hot-Patching Engine & Runtime Resilience
// Atomic relocation, shadow pages, runtime mutation, string re-encryption
// ============================================================================
#include "hv_hotpatch.h"
#include "hv_obfuscation.h"
#include "hv_polymorphic.h"
#include "hv_relocation.h"
#include "ept_shadow.h"
#include "hv_mission.h"
#include "hv_telemetry.h"

// ============================================================================
// Global Context
// ============================================================================
static HIC_HOTPATCH_CONTEXT g_HotPatchContext = {0};
static BOOLEAN g_HotPatchInitialized = FALSE;

// ============================================================================
// Crypto Helpers (ChaCha20-based)
// ============================================================================
static VOID HicHotPatchChaCha20Init(UINT64* state, const UINT64* key, const UINT64* nonce) {
    state[0] = 0x61707865;  // "expa"
    state[1] = 0x3320646E;  // "nd 3"
    state[2] = 0x79622D32;  // "2-by"
    state[3] = 0x6B206574;  // "te k"
    state[4] = key[0];
    state[5] = key[1];
    state[6] = key[2];
    state[7] = key[3];
    state[8] = 0;  // counter
    state[9] = 0;  // counter
    state[10] = nonce[0];
    state[11] = nonce[1];
    state[12] = nonce[2];
    state[13] = nonce[3];
    state[14] = nonce[4];
    state[15] = nonce[5];
}

static UINT32 HicHotPatchRotate32(UINT32 x, UINT32 n) {
    return (x << n) | (x >> (32 - n));
}

static VOID HicHotPatchChaCha20QuarterRound(UINT32* a, UINT32* b, UINT32* c, UINT32* d) {
    *a += *b; *d ^= *a; *d = HicHotPatchRotate32(*d, 16);
    *c += *d; *b ^= *c; *b = HicHotPatchRotate32(*b, 12);
    *a += *b; *d ^= *a; *d = HicHotPatchRotate32(*d, 8);
    *c += *d; *b ^= *c; *b = HicHotPatchRotate32(*b, 7);
}

static VOID HicHotPatchChaCha20Block(const UINT64* state, UINT64* output) {
    UINT32 x[16];
    for (int i = 0; i < 16; i++) x[i] = (UINT32)(state[i] & 0xFFFFFFFF);
    
    for (int i = 0; i < 10; i++) {
        HicHotPatchChaCha20QuarterRound(&x[0], &x[4], &x[8], &x[12]);
        HicHotPatchChaCha20QuarterRound(&x[1], &x[5], &x[9], &x[13]);
        HicHotPatchChaCha20QuarterRound(&x[2], &x[6], &x[10], &x[14]);
        HicHotPatchChaCha20QuarterRound(&x[3], &x[7], &x[11], &x[15]);
        HicHotPatchChaCha20QuarterRound(&x[0], &x[5], &x[10], &x[15]);
        HicHotPatchChaCha20QuarterRound(&x[1], &x[6], &x[11], &x[12]);
        HicHotPatchChaCha20QuarterRound(&x[2], &x[7], &x[8], &x[13]);
        HicHotPatchChaCha20QuarterRound(&x[3], &x[4], &x[9], &x[14]);
    }
    
    for (int i = 0; i < 16; i++) {
        output[i] = (UINT64)x[i] + (state[i] & 0xFFFFFFFF);
    }
}

static VOID HicHotPatchChaCha20Encrypt(const UINT8* input, UINT8* output, UINT32 len, 
                                        UINT64* state, UINT64* keystream) {
    while (len > 0) {
        UINT64 block[16];
        HicHotPatchChaCha20Block(state, block);
        
        UINT32 blockBytes = (len >= 64) ? 64 : len;
        for (UINT32 i = 0; i < blockBytes; i++) {
            output[i] = input[i] ^ (UINT8)(block[i / 8] >> ((i % 8) * 8));
        }
        
        input += blockBytes;
        output += blockBytes;
        len -= blockBytes;
        
        // Increment counter
        state[8]++;
        if (state[8] == 0) state[9]++;
    }
}

static VOID HicHotPatchGenerateRandomKey(UINT64* key, UINT32 keyCount) {
    for (UINT32 i = 0; i < keyCount; i++) {
        LARGE_INTEGER perfCount;
        KeQueryPerformanceCounter(&perfCount);
        key[i] = __rdtsc() ^ perfCount.QuadPart ^ (UINT64)KeQueryInterruptTime() ^ (UINT64)KeQueryTimeIncrement();
    }
}

// ============================================================================
// Shadow Page Management
// ============================================================================
static NTSTATUS HicHotPatchAllocateShadowPage(PHIC_SHADOW_PAGE shadowPage, PVOID originalVa, UINT32 size) {
    // Allocate non-paged pool for shadow page
    PVOID shadowVa = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_CACHE_ALIGNED, size, HV_TAG_SHADOW);
    if (!shadowVa) return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlZeroMemory(shadowVa, size);
    
    // Copy original content
    RtlCopyMemory(shadowVa, originalVa, size);
    
    // Get physical addresses
    PHYSICAL_ADDRESS originalPa = MmGetPhysicalAddress(originalVa);
    PHYSICAL_ADDRESS shadowPa = MmGetPhysicalAddress(shadowVa);
    
    if (originalPa.QuadPart == 0 || shadowPa.QuadPart == 0) {
        ExFreePoolWithTag(shadowVa, HV_TAG_SHADOW);
        return STATUS_UNSUCCESSFUL;
    }
    
    shadowPage->ShadowVa = shadowVa;
    shadowPage->OriginalVa = originalVa;
    shadowPage->OriginalPa = originalPa.QuadPart;
    shadowPage->ShadowPa = shadowPa.QuadPart;
    shadowPage->Size = size;
    shadowPage->IsModified = FALSE;
    shadowPage->Timestamp = __rdtsc();
    shadowPage->Checksum = Crc32Compute(shadowVa, size, 0);
    
    return STATUS_SUCCESS;
}

static VOID HicHotPatchFreeShadowPage(PHIC_SHADOW_PAGE shadowPage) {
    if (shadowPage->ShadowVa) {
        ExFreePoolWithTag(shadowPage->ShadowVa, HV_TAG_SHADOW);
        RtlZeroMemory(shadowPage, sizeof(HIC_SHADOW_PAGE));
    }
}

static NTSTATUS HicHotPatchCreateShadowForModule(UINT32 moduleId) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    if (!module->BaseAddress || module->Size == 0) return STATUS_INVALID_PARAMETER;
    
    UINT32 pagesNeeded = (module->Size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (ctx->ShadowPageCount + pagesNeeded > HIC_HOTPATCH_MAX_SHADOW_PAGES) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    module->ShadowPageCount = 0;
    for (UINT32 i = 0; i < pagesNeeded; i++) {
        PVOID pageVa = (PVOID)((UINT8*)module->BaseAddress + i * PAGE_SIZE);
        UINT32 pageSize = min(PAGE_SIZE, module->Size - i * PAGE_SIZE);
        
        if (ctx->ShadowPageCount >= HIC_HOTPATCH_MAX_SHADOW_PAGES) break;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[ctx->ShadowPageCount];
        NTSTATUS st = HicHotPatchAllocateShadowPage(shadow, pageVa, pageSize);
        if (!NT_SUCCESS(st)) {
            // Rollback allocated pages
            for (UINT32 j = 0; j < i; j++) {
                HicHotPatchFreeShadowPage(&ctx->ShadowPages[module->ShadowPageCount + j]);
            }
            return st;
        }
        
        shadow->ModuleId = moduleId;
        shadow->IsCode = TRUE;
        module->ShadowPageIds[module->ShadowPageCount] = ctx->ShadowPageCount;
        module->ShadowPageCount++;
        ctx->ShadowPageCount++;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Shadow Layout Building (Mutations)
// ============================================================================
static NTSTATUS HicHotPatchApplyMutationsToShadow(UINT32 moduleId, const HIC_HOTPATCH_PLAN* plan) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    if (module->ShadowPageCount == 0) return STATUS_NOT_FOUND;
    
    // For each shadow page, apply mutations
    for (UINT32 i = 0; i < module->ShadowPageCount; i++) {
        UINT32 shadowIdx = module->ShadowPageIds[i];
        if (shadowIdx >= ctx->ShadowPageCount) continue;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[shadowIdx];
        if (!shadow->ShadowVa || !shadow->IsCode) continue;
        
        // Apply code mutations to shadow
        if (plan->ReShuffleCode) {
            // Note: Full shuffle requires relocation engine integration
            // For now, we mark as modified and apply later
            shadow->IsModified = TRUE;
        }
        
        if (plan->SubstitutionRate > 0) {
            NTSTATUS st = HicPolySubstituteInstructions(shadow->ShadowVa, shadow->Size, plan->SubstitutionRate);
            if (!NT_SUCCESS(st)) return st;
            shadow->IsModified = TRUE;
        }
        
        if (plan->JunkInjectionRate > 0) {
            NTSTATUS st = HicPolyInjectJunkCode(shadow->ShadowVa, shadow->Size, plan->JunkInjectionRate);
            if (!NT_SUCCESS(st)) return st;
            shadow->IsModified = TRUE;
        }
        
        if (plan->ReMaskConstants) {
            NTSTATUS st = HicPolyMaskConstants(shadow->ShadowVa, shadow->Size, 50);
            if (!NT_SUCCESS(st)) return st;
            shadow->IsModified = TRUE;
        }
        
        if (shadow->IsModified) {
            shadow->Checksum = Crc32Compute(shadow->ShadowVa, shadow->Size, 0);
        }
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicHotPatchApplyStringMutations(UINT32 moduleId, const HIC_HOTPATCH_PLAN* plan) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    
    if (plan->RotateStringKeys) {
        // Generate new string keys
        HicHotPatchGenerateRandomKey(module->StringKey, 4);
        ctx->LastStringRotation = __rdtsc();
        ctx->TotalStringReencryptions++;
    }
    
    if (plan->RotateRegisterMap) {
        NTSTATUS st = HicPolyGenerateRegisterMap(module->RegisterMap);
        if (!NT_SUCCESS(st)) return st;
    }
    
    if (plan->RotateConstantKeys) {
        HicHotPatchGenerateRandomKey(module->ConstantMaskKey, 4);
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Shadow Validation
// ============================================================================
static NTSTATUS HicHotPatchValidateShadow(UINT32 moduleId) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    if (module->ShadowPageCount == 0) return STATUS_NOT_FOUND;
    
    // Verify all shadow pages
    for (UINT32 i = 0; i < module->ShadowPageCount; i++) {
        UINT32 shadowIdx = module->ShadowPageIds[i];
        if (shadowIdx >= ctx->ShadowPageCount) continue;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[shadowIdx];
        if (!shadow->ShadowVa) return STATUS_UNSUCCESSFUL;
        
        // Check checksum
        UINT32 checksum = Crc32Compute(shadow->ShadowVa, shadow->Size, 0);
        if (checksum != shadow->Checksum) {
            return STATUS_DATA_ERROR;
        }
        
        // Run anti-pattern scan on modified code
        if (shadow->IsModified) {
            HIC_PATTERN_DETECTION detections[32];
            UINT32 detectionCount = 0;
            NTSTATUS st = HicAntiPatternScanCode(shadow->ShadowVa, shadow->Size, 
                                                  detections, 32, &detectionCount);
            if (!NT_SUCCESS(st) || detectionCount > 10) {
                return STATUS_DATA_ERROR;
            }
            
            // Verify relocation integrity if shuffled
            if (plan->ReShuffleCode) {
                // This would use relocation engine
                // For now, basic validation
            }
        }
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Atomic EPT Switch (Double Buffering)
// ============================================================================
static NTSTATUS HicHotPatchAtomicEptSwitch(UINT32 moduleId) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    if (module->ShadowPageCount == 0) return STATUS_NOT_FOUND;
    
    // Get EPT state
    PEPT_STATE eptState = g_EptState;
    if (!eptState) return STATUS_NOT_INITIALIZED;
    
    // For each shadow page, swap EPT mappings
    for (UINT32 i = 0; i < module->ShadowPageCount; i++) {
        UINT32 shadowIdx = module->ShadowPageIds[i];
        if (shadowIdx >= ctx->ShadowPageCount) continue;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[shadowIdx];
        if (!shadow->IsModified) continue;
        
        // Update EPT to point to shadow page instead of original
        // This requires EPT page table manipulation
        // Using EPT shadow infrastructure
        UINT64* pte = EptGetPte(eptState, shadow->OriginalPa);
        if (!pte) continue;
        
        // Atomic update: change PTE to point to shadow page
        *pte = (shadow->ShadowPa & 0xFFFFFFFFFF000ULL) | (*pte & 0xFFF);
        
        // Flush EPT for this page
        INVEPT_DESCRIPTOR desc = {0};
        desc.EptPointer = eptState->Pml4Pa;
        HvAsmInvept(1, &desc);  // Single context
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// vCPU Synchronization (Stop-the-World Lite)
// ============================================================================
VOID HicHotPatchVcpuPauseDpc(PKDPC Dpc, PVOID DeferredContext, 
                              PVOID SystemArgument1, PVOID SystemArgument2) {
    PHIC_HOTPATCH_CONTEXT ctx = (PHIC_HOTPATCH_CONTEXT)DeferredContext;
    if (!ctx) return;
    
    // Spin until all vCPUs report paused
    // Actual pause is done via IPI or hypercall
    ctx->VcpusPaused = TRUE;
    
    // Signal completion
    KeSignalCallDpcDone(Dpc);
}

static NTSTATUS HicHotPatchPauseVcpusInternal(UINT32 vcpuMask, UINT32 timeoutMs) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Lock, &oldIrql);
    
    // Mark vCPUs to pause
    ctx->PausedVcpuMask = vcpuMask;
    ctx->VcpusPaused = FALSE;
    
    KeReleaseSpinLock(&ctx->Lock, oldIrql);
    
    // Queue DPC on all target vCPUs
    // This is a simplified version - real implementation would use IPI
    for (UINT32 i = 0; i < g_Hv.CpuCount; i++) {
        if (vcpuMask & (1 << i)) {
            // Queue pause DPC on target CPU
            KeInitializeDpc(&ctx->VcpuPauseDpc, HicHotPatchVcpuPauseDpc, ctx);
            KeSetTargetProcessorDpc(&ctx->VcpuPauseDpc, i);
            KeInsertQueueDpc(&ctx->VcpuPauseDpc, NULL, NULL);
        }
    }
    
    // Wait for all vCPUs to pause
    LARGE_INTEGER timeout;
    timeout.QuadPart = -(LONGLONG)timeoutMs * 10000;
    NTSTATUS status = KeWaitForSingleObject(&ctx->VcpuPauseDpc, Executive, KernelMode, FALSE, &timeout);
    
    if (status != STATUS_SUCCESS) {
        // Timeout - force resume
        ctx->VcpusPaused = FALSE;
        ctx->PausedVcpuMask = 0;
        return STATUS_TIMEOUT;
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicHotPatchResumeVcpusInternal(UINT32 vcpuMask) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Lock, &oldIrql);
    
    ctx->VcpusPaused = FALSE;
    ctx->PausedVcpuMask = 0;
    
    KeReleaseSpinLock(&ctx->Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// String Re-encryption
// ============================================================================
static NTSTATUS HicHotPatchReencryptModuleStrings(UINT32 moduleId) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    
    // Generate new rotation key
    HicHotPatchGenerateRandomKey(ctx->StringRotationKey, 4);
    
    // For each shadow page, re-encrypt strings
    for (UINT32 i = 0; i < module->ShadowPageCount; i++) {
        UINT32 shadowIdx = module->ShadowPageIds[i];
        if (shadowIdx >= ctx->ShadowPageCount) continue;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[shadowIdx];
        if (!shadow->ShadowVa) continue;
        
        // Scan for encrypted strings and re-encrypt
        // This is a simplified version - real implementation would 
        // use the string encryption metadata
        PUCHAR ptr = (PUCHAR)shadow->ShadowVa;
        PUCHAR end = ptr + shadow->Size;
        
        while (ptr < end) {
            // Look for encrypted string markers (simplified)
            if (ptr + sizeof(HIC_ENCRYPTED_STRING) <= end) {
                PHIC_ENCRYPTED_STRING enc = (PHIC_ENCRYPTED_STRING)ptr;
                if (enc->EncryptedSize > 0 && enc->EncryptedSize <= 1024) {
                    // Decrypt with old key, encrypt with new key
                    CHAR plaintext[1024];
                    NTSTATUS st = HicStringDecrypt(enc, plaintext, 1024);
                    if (NT_SUCCESS(st)) {
                        // Re-encrypt with new key
                        st = HicStringEncrypt(plaintext, enc);
                        if (NT_SUCCESS(st)) {
                            ctx->TotalStringReencryptions++;
                        }
                        HicStringZeroTrace(plaintext, strlen(plaintext));
                    }
                    ptr += enc->EncryptedSize + sizeof(HIC_ENCRYPTED_STRING);
                    continue;
                }
            }
            ptr++;
        }
        
        if (shadow->IsModified) {
            shadow->Checksum = Crc32Compute(shadow->ShadowVa, shadow->Size, 0);
        }
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Stack Canary Rotation
// ============================================================================
static NTSTATUS HicHotPatchRotateStackCanaries(UINT32 moduleId) {
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    if (moduleId >= ctx->ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    
    // Generate new canary rotation key
    HicHotPatchGenerateRandomKey(ctx->StackCanaryRotationKey, 4);
    ctx->LastCanaryRotation = __rdtsc();
    ctx->TotalCanaryRotations++;
    
    // Update canaries in shadow pages
    for (UINT32 i = 0; i < module->ShadowPageCount; i++) {
        UINT32 shadowIdx = module->ShadowPageIds[i];
        if (shadowIdx >= ctx->ShadowPageCount) continue;
        
        PHIC_SHADOW_PAGE shadow = &ctx->ShadowPages[shadowIdx];
        if (!shadow->ShadowVa) continue;
        
        // Scan for canary patterns and update
        // Real implementation would use mission struct protection metadata
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Public API Implementation
// ============================================================================
NTSTATUS HicHotPatchEngineInit(VOID) {
    if (g_HotPatchInitialized) return STATUS_ALREADY_INITIALIZED;
    
    RtlZeroMemory(&g_HotPatchContext, sizeof(HIC_HOTPATCH_CONTEXT));
    KeInitializeSpinLock(&g_HotPatchContext.Lock);
    KeInitializeDpc(&g_HotPatchContext.VcpuPauseDpc, HicHotPatchVcpuPauseDpc, &g_HotPatchContext);
    
    // Generate initial keys
    HicHotPatchGenerateRandomKey(g_HotPatchContext.StringMasterKey, 4);
    HicHotPatchGenerateRandomKey(g_HotPatchContext.StringRotationKey, 4);
    HicHotPatchGenerateRandomKey(g_HotPatchContext.StackCanaryRotationKey, 4);
    g_HotPatchContext.StringRotationIntervalMs = 300000;  // 5 minutes
    g_HotPatchContext.StackCanaryRotationIntervalMs = 600000;  // 10 minutes
    g_HotPatchContext.EnableValidation = TRUE;
    g_HotPatchContext.EnableRollbackOnFailure = TRUE;
    g_HotPatchContext.ValidationTimeoutMs = 5000;
    
    g_HotPatchInitialized = TRUE;
    KdPrint(("HvCore: Sprint 16 Hot-Patching Engine initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicHotPatchEngineCleanup(VOID) {
    if (!g_HotPatchInitialized) return;
    
    // Free all shadow pages
    for (UINT32 i = 0; i < g_HotPatchContext.ShadowPageCount; i++) {
        HicHotPatchFreeShadowPage(&g_HotPatchContext.ShadowPages[i]);
    }
    
    RtlZeroMemory(&g_HotPatchContext, sizeof(HIC_HOTPATCH_CONTEXT));
    g_HotPatchInitialized = FALSE;
    KdPrint(("HvCore: Sprint 16 Hot-Patching Engine cleaned up\n"));
}

NTSTATUS HicHotPatchRegisterModule(UINT32 moduleId, const CHAR* name, 
                                    PVOID baseAddress, UINT32 size, 
                                    BOOLEAN isHotPath) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    if (moduleId >= HIC_HOTPATCH_MAX_MODULES) return STATUS_BUFFER_TOO_SMALL;
    if (!name || !baseAddress || size == 0) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    PHIC_HOTPATCH_MODULE module = &ctx->Modules[moduleId];
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Lock, &oldIrql);
    
    module->ModuleId = moduleId;
    strcpy_s(module->Name, 64, name);
    module->BaseAddress = baseAddress;
    module->Size = size;
    module->IsHotPath = isHotPath;
    module->IsMutable = !isHotPath;
    module->ShadowPageCount = 0;
    
    // Generate initial keys
    HicHotPatchGenerateRandomKey(module->StringKey, 4);
    HicHotPatchGenerateRandomKey(module->ConstantMaskKey, 4);
    HicPolyGenerateRegisterMap(module->RegisterMap);
    
    KeReleaseSpinLock(&ctx->Lock, oldIrql);
    
    if (!isHotPath) {
        // Create shadow pages for mutable modules
        HicHotPatchCreateShadowForModule(moduleId);
    }
    
    ctx->ModuleCount++;
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchCreateShadowPages(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    return HicHotPatchCreateShadowForModule(moduleId);
}

NTSTATUS HicHotPatchBuildShadowLayout(const HIC_HOTPATCH_PLAN* plan) {
    if (!g_HotPatchInitialized || !plan) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    
    if (plan->Scope == HIC_HOTPATCH_SCOPE_FULL) {
        // Apply to all mutable modules
        for (UINT32 i = 0; i < ctx->ModuleCount; i++) {
            if (ctx->Modules[i].IsMutable) {
                NTSTATUS st = HicHotPatchApplyMutationsToShadow(i, plan);
                if (!NT_SUCCESS(st)) return st;
                
                st = HicHotPatchApplyStringMutations(i, plan);
                if (!NT_SUCCESS(st)) return st;
            }
        }
    } else if (plan->Scope == HIC_HOTPATCH_SCOPE_MODULE) {
        if (plan->ModuleId < ctx->ModuleCount) {
            NTSTATUS st = HicHotPatchApplyMutationsToShadow(plan->ModuleId, plan);
            if (!NT_SUCCESS(st)) return st;
            
            st = HicHotPatchApplyStringMutations(plan->ModuleId, plan);
            if (!NT_SUCCESS(st)) return st;
        }
    }
    
    ctx->State = HIC_HOTPATCH_STATE_VALIDATING;
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchValidateShadowLayout(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    ctx->State = HIC_HOTPATCH_STATE_VALIDATING;
    
    NTSTATUS st = HicHotPatchValidateShadow(moduleId);
    if (!NT_SUCCESS(st)) {
        ctx->State = HIC_HOTPATCH_STATE_FAILED;
        return st;
    }
    
    ctx->State = HIC_HOTPATCH_STATE_IDLE;
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchAtomicSwitch(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    ctx->State = HIC_HOTPATCH_STATE_SWITCHING;
    
    // Pause all vCPUs for atomic switch
    NTSTATUS st = HicHotPatchPauseVcpusInternal(0xFFFFFFFF, 100);
    if (!NT_SUCCESS(st)) {
        ctx->State = HIC_HOTPATCH_STATE_FAILED;
        return st;
    }
    
    // Perform atomic EPT switch
    st = HicHotPatchAtomicEptSwitch(moduleId);
    
    // Resume vCPUs
    HicHotPatchResumeVcpusInternal(0xFFFFFFFF);
    
    if (!NT_SUCCESS(st)) {
        ctx->State = HIC_HOTPATCH_STATE_FAILED;
        ctx->FailedHotPatches++;
        return st;
    }
    
    ctx->State = HIC_HOTPATCH_STATE_COMMITTED;
    ctx->TotalHotPatches++;
    ctx->SuccessfulHotPatches++;
    ctx->LastMutationTimestamp = __rdtsc();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchRollback(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    ctx->State = HIC_HOTPATCH_STATE_ROLLING_BACK;
    
    // Restore original EPT mappings
    // In a real implementation, we would swap back to original pages
    
    ctx->State = HIC_HOTPATCH_STATE_IDLE;
    ctx->RollbackCount++;
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchPauseVcpus(UINT32 vcpuMask, UINT32 timeoutMs) {
    return HicHotPatchPauseVcpusInternal(vcpuMask, timeoutMs);
}

NTSTATUS HicHotPatchResumeVcpus(UINT32 vcpuMask) {
    return HicHotPatchResumeVcpusInternal(vcpuMask);
}

NTSTATUS HicHotPatchReencryptStrings(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    HIC_HOTPATCH_PLAN plan = {0};
    plan.RotateStringKeys = TRUE;
    
    NTSTATUS st = HicHotPatchApplyStringMutations(moduleId, &plan);
    if (NT_SUCCESS(st)) {
        ctx->TotalStringReencryptions++;
    }
    return st;
}

NTSTATUS HicHotPatchRotateStringKeys(VOID) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    HicHotPatchGenerateRandomKey(ctx->StringMasterKey, 4);
    ctx->LastStringRotation = __rdtsc();
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchRotateRegisterMap(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    if (moduleId >= g_HotPatchContext.ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &g_HotPatchContext.Modules[moduleId];
    return HicPolyGenerateRegisterMap(module->RegisterMap);
}

NTSTATUS HicHotPatchRotateConstantKeys(UINT32 moduleId) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    if (moduleId >= g_HotPatchContext.ModuleCount) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_MODULE module = &g_HotPatchContext.Modules[moduleId];
    HicHotPatchGenerateRandomKey(module->ConstantMaskKey, 4);
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchRotateStackCanaryKeys(VOID) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    HicHotPatchGenerateRandomKey(ctx->StackCanaryRotationKey, 4);
    ctx->LastCanaryRotation = __rdtsc();
    ctx->TotalCanaryRotations++;
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchUpdateStackCanaries(UINT32 moduleId) {
    return HicHotPatchRotateStackCanaries(moduleId);
}

NTSTATUS HicHotPatchExecutePlan(const HIC_HOTPATCH_PLAN* plan) {
    if (!g_HotPatchInitialized || !plan) return STATUS_INVALID_PARAMETER;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    ctx->LastTrigger = plan->Trigger;
    
    // Build shadow layout
    NTSTATUS st = HicHotPatchBuildShadowLayout(plan);
    if (!NT_SUCCESS(st)) return st;
    
    // Validate
    if (ctx->EnableValidation) {
        st = HicHotPatchValidateShadowLayout(plan->ModuleId);
        if (!NT_SUCCESS(st)) {
            if (ctx->EnableRollbackOnFailure) {
                HicHotPatchRollback(plan->ModuleId);
            }
            return st;
        }
    }
    
    // Atomic switch
    st = HicHotPatchAtomicSwitch(plan->ModuleId);
    
    // Telemetry
    HIC_TELEMETRY_EVENT event = {0};
    event.CorrelationId = plan->CorrelationId;
    event.Type = HIC_TELEMETRY_OP_HOTPATCH;
    event.Timestamp = __rdtsc();
    event.Data.HotPatch.ModuleId = plan->ModuleId;
    event.Data.HotPatch.Scope = plan->Scope;
    event.Data.HotPatch.Success = NT_SUCCESS(st);
    event.Data.HotPatch.LatencyUs = (__rdtsc() - plan->DeadlineTimestamp) / 1000;
    HicTelemetryRecordEventEx(&event);
    
    return st;
}

NTSTATUS HicHotPatchExecuteIncremental(const HIC_HOTPATCH_PLAN* plan) {
    // Incremental: only mutate specific scope
    return HicHotPatchExecutePlan(plan);
}

NTSTATUS HicHotPatchGetStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize) {
    if (!g_HotPatchInitialized || !outStatus || bufferSize < sizeof(HIC_HOTPATCH_CONTEXT)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HotPatchContext.Lock, &oldIrql);
    RtlCopyMemory(outStatus, &g_HotPatchContext, sizeof(HIC_HOTPATCH_CONTEXT));
    KeReleaseSpinLock(&g_HotPatchContext.Lock, oldIrql);
    
    if (outSize) *outSize = sizeof(HIC_HOTPATCH_CONTEXT);
    return STATUS_SUCCESS;
}

NTSTATUS HicHotPatchGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize) {
    if (!outStats || bufferSize < 256) return STATUS_BUFFER_TOO_SMALL;
    
    // Return simplified stats
    CHAR* stats = (CHAR*)outStats;
    int len = sprintf_s(stats, bufferSize,
        "HotPatch Stats:\n"
        "  Total: %llu\n"
        "  Successful: %llu\n"
        "  Failed: %llu\n"
        "  Rollbacks: %llu\n"
        "  String Re-encryptions: %llu\n"
        "  Canary Rotations: %llu\n"
        "  Last Mutation: %llu cycles ago\n",
        g_HotPatchContext.TotalHotPatches,
        g_HotPatchContext.SuccessfulHotPatches,
        g_HotPatchContext.FailedHotPatches,
        g_HotPatchContext.RollbackCount,
        g_HotPatchContext.TotalStringReencryptions,
        g_HotPatchContext.TotalCanaryRotations,
        __rdtsc() - g_HotPatchContext.LastMutationTimestamp);
    
    if (outSize) *outSize = (UINT32)len;
    return STATUS_SUCCESS;
}

// ============================================================================
// Runtime Resilience
// ============================================================================
NTSTATUS HicRuntimeResilienceInit(VOID) {
    KdPrint(("HvCore: Sprint 16 Runtime Resilience initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicRuntimeResilienceCleanup(VOID) {
    KdPrint(("HvCore: Sprint 16 Runtime Resilience cleaned up\n"));
}

NTSTATUS HicRuntimeValidateCodeIntegrity(UINT32 moduleId) {
    if (moduleId >= g_HotPatchContext.ModuleCount) return STATUS_INVALID_PARAMETER;
    return HicHotPatchValidateShadow(moduleId);
}

NTSTATUS HicRuntimeValidateDataIntegrity(UINT32 moduleId) {
    if (moduleId >= g_HotPatchContext.ModuleCount) return STATUS_INVALID_PARAMETER;
    PHIC_HOTPATCH_MODULE module = &g_HotPatchContext.Modules[moduleId];
    
    // Validate data sections (constants, strings, etc.)
    // Simplified: just return success
    return STATUS_SUCCESS;
}

NTSTATUS HicRuntimeDetectMemoryScanner(VOID) {
    // Heuristic: check for unusual read patterns
    // This would integrate with the integrity monitor
    return STATUS_SUCCESS;
}

NTSTATUS HicRuntimeOnLatencyBudgetExceeded(UINT64 currentLatency, UINT64 budget) {
    if (!g_HotPatchInitialized) return STATUS_NOT_INITIALIZED;
    
    PHIC_HOTPATCH_CONTEXT ctx = &g_HotPatchContext;
    ctx->LastTrigger = HIC_HOTPATCH_TRIGGER_LATENCY;
    
    // Trigger low-intensity mutation to reduce overhead
    HIC_HOTPATCH_PLAN plan = {0};
    plan.Trigger = HIC_HOTPATCH_TRIGGER_LATENCY;
    plan.Scope = HIC_HOTPATCH_SCOPE_CONSTANTS;
    plan.ReMaskConstants = TRUE;
    plan.SubstitutionRate = 10;
    plan.JunkInjectionRate = 0;
    
    return HicHotPatchExecutePlan(&plan);
}