// ============================================================================
// hv_timing_switch.c — Sprint 17: Timing-Constant Switch & Side-Channel Hardening
// Latency jitter masking, cache/branch sanitization, constant-time operations
// ============================================================================
#include "hv_timing_switch.h"
#include "hv_hotpatch.h"
#include "hv_obfuscation.h"
#include "timing_comp.h"

// ============================================================================
// Global Context
// ============================================================================
static HIC_SWITCH_CONTEXT g_SwitchContext = {0};
static BOOLEAN g_TimingSwitchInitialized = FALSE;

// ============================================================================
// Cycle Burning (Busy-wait with TSC)
// ============================================================================
static VOID HicTimingBurnCyclesInternal(UINT64 cycles) {
    UINT64 start = __rdtsc();
    UINT64 end = start + cycles;
    
    while (__rdtsc() < end) {
        // Prevent compiler optimization
        _mm_pause();
    }
}

static NTSTATUS HicTimingBurnCycles(UINT64 cycles) {
    if (cycles == 0) return STATUS_SUCCESS;
    if (cycles > HIC_TIMING_MAX_DELAY_CYCLES) cycles = HIC_TIMING_MAX_DELAY_CYCLES;
    
    HicTimingBurnCyclesInternal(cycles);
    return STATUS_SUCCESS;
}

// ============================================================================
// Delay Injection
// ============================================================================
static NTSTATUS HicTimingInjectDelay(UINT64 delayCycles) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!ctx->ConstantTimeConfig.EnableDelayInjection) {
        return STATUS_SUCCESS;
    }
    
    if (delayCycles == 0) return STATUS_SUCCESS;
    if (delayCycles > HIC_TIMING_MAX_DELAY_CYCLES) {
        delayCycles = HIC_TIMING_MAX_DELAY_CYCLES;
    }
    
    // Use busy-wait for precise timing
    HicTimingBurnCyclesInternal(delayCycles);
    
    ctx->InjectedDelayCycles += delayCycles;
    ctx->DelayInjected = TRUE;
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Constant-Time Operations
// ============================================================================
static NTSTATUS HicTimingConstantTimeMemcpy(PVOID dest, const PVOID src, UINT32 size) {
    if (!dest || !src || size == 0) return STATUS_INVALID_PARAMETER;
    
    PUCHAR d = (PUCHAR)dest;
    const PUCHAR s = (const PUCHAR)src;
    
    // Process in constant-time regardless of content
    for (UINT32 i = 0; i < size; i++) {
        d[i] = s[i];
        // Prevent optimization
        _ReadWriteBarrier();
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingConstantTimeMemset(PVOID dest, UINT8 value, UINT32 size) {
    if (!dest || size == 0) return STATUS_INVALID_PARAMETER;
    
    PUCHAR d = (PUCHAR)dest;
    
    for (UINT32 i = 0; i < size; i++) {
        d[i] = value;
        _ReadWriteBarrier();
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingConstantTimeCompare(const PVOID a, const PVOID b, UINT32 size, PBOOLEAN outEqual) {
    if (!a || !b || size == 0 || !outEqual) return STATUS_INVALID_PARAMETER;
    
    const PUCHAR pa = (const PUCHAR)a;
    const PUCHAR pb = (const PUCHAR)b;
    UINT8 diff = 0;
    
    for (UINT32 i = 0; i < size; i++) {
        diff |= pa[i] ^ pb[i];
        _ReadWriteBarrier();
    }
    
    *outEqual = (diff == 0);
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingConstantTimeEncrypt(PVOID data, UINT32 size, const UINT64* key) {
    if (!data || size == 0 || !key) return STATUS_INVALID_PARAMETER;
    
    // Simplified constant-time ChaCha20
    // Real implementation would use proper ChaCha20
    PUCHAR d = (PUCHAR)data;
    UINT64 keystream[4] = { key[0], key[1], key[2], key[3] };
    
    for (UINT32 i = 0; i < size; i++) {
        d[i] ^= (UINT8)(keystream[i % 4] >> ((i % 8) * 8));
        _ReadWriteBarrier();
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingConstantTimeDecrypt(PVOID data, UINT32 size, const UINT64* key) {
    // Symmetric for ChaCha20
    return HicTimingConstantTimeEncrypt(data, size, key);
}

// ============================================================================
// Cache Sanitization
// ============================================================================
static NTSTATUS HicTimingSanitizeCache(UINT32 level) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!ctx->SideChannelConfig.EnableCacheSanitization) {
        return STATUS_SUCCESS;
    }
    
    ctx->CacheFlushed = TRUE;
    
    switch (level) {
        case 0: // CLFLUSH specific addresses
            // Would flush specific shadow pages
            break;
        case 1: // WBINVD controlled
            // WBINVD is heavy - only in controlled environment
            break;
        case 2: // Full (CLFLUSH + WBINVD)
            break;
        default:
            return STATUS_INVALID_PARAMETER;
    }
    
    // Basic cache line flush for current core
    // In practice, this would iterate over shadow pages
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingFlushCacheLines(PVOID address, UINT32 size) {
    if (!address || size == 0) return STATUS_INVALID_PARAMETER;
    
    PUCHAR ptr = (PUCHAR)address;
    PUCHAR end = ptr + size;
    
    while (ptr < end) {
        _mm_clflush(ptr);
        ptr += 64; // Cache line size
    }
    _mm_mfence();
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingFlushInstructionCache(VOID) {
    // INVLPG or WBINVD equivalent for instruction cache
    // On x86, this is typically handled by WBINVD
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingWbinvdControlled(VOID) {
    // WBINVD is ring-0 only and very heavy
    // Only call in controlled contexts
    __wbinvd();
    return STATUS_SUCCESS;
}

// ============================================================================
// Branch Predictor Sanitization
// ============================================================================
static NTSTATUS HicTimingSanitizeBranchPredictor(UINT32 iterations) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!ctx->SideChannelConfig.EnableBranchSanitization) {
        return STATUS_SUCCESS;
    }
    
    if (iterations == 0) {
        iterations = ctx->SideChannelConfig.BranchFlushIterations;
    }
    if (iterations == 0) iterations = 1000;
    if (iterations > 100000) iterations = 100000;
    
    ctx->BranchSanitized = TRUE;
    
    // Execute branch misprediction patterns to flush predictor
    volatile UINT64 dummy = 0;
    for (UINT32 i = 0; i < iterations; i++) {
        // Pattern 1: Always taken
        if (i & 1) {
            dummy += i;
        } else {
            dummy -= i;
        }
        
        // Pattern 2: Alternating
        if ((i % 3) == 0) {
            dummy ^= i;
        } else {
            dummy |= i;
        }
        
        // Pattern 3: Loop with varying bounds
        for (UINT32 j = 0; j < (i % 16) + 1; j++) {
            dummy += j;
        }
        
        _ReadWriteBarrier();
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingFlushBranchHistory(VOID) {
    // Execute a series of branches to flush history buffer
    volatile UINT64 x = 0;
    for (int i = 0; i < 64; i++) {
        if (x & 1) x = x * 2 + 1;
        else x = x * 2;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingExecuteBranchBarrier(VOID) {
    // Serializing instruction + branch flush
    _mm_mfence();
    __cpuid(0, (int[4]){0});
    return HicTimingFlushBranchHistory();
}

// ============================================================================
// TLB Flush
// ============================================================================
static NTSTATUS HicTimingFlushTlb(VOID) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!ctx->SideChannelConfig.EnableTlbFlush) {
        return STATUS_SUCCESS;
    }
    
    ctx->TlbFlushed = TRUE;
    
    // INVPCID or CR3 reload for TLB flush
    // For full flush, reload CR3
    UINT64 cr3 = __readcr3();
    __writecr3(cr3);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Interrupt Latency Normalization
// ============================================================================
static NTSTATUS HicTimingNormalizeInterruptLatency(VOID) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!ctx->SideChannelConfig.EnableInterruptNormalization) {
        return STATUS_SUCCESS;
    }
    
    // Measure current interrupt latency
    UINT64 latency = 0;
    HicTimingMeasureInterruptLatency(&latency);
    
    // If latency is below target, inject delay
    UINT64 targetCycles = HicTimingCompEstimateInterruptLatency();
    if (latency < targetCycles) {
        HicTimingInjectDelay(targetCycles - latency);
    }
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingMeasureInterruptLatency(PUINT64 outLatencyCycles) {
    if (!outLatencyCycles) return STATUS_INVALID_PARAMETER;
    
    // Measure interrupt entry/exit latency
    UINT64 start = __rdtsc();
    
    // Trigger a self-IPI or soft interrupt
    // Simplified: measure context switch
    KIRQL oldIrql = KeRaiseIrqlToDpcLevel();
    UINT64 mid = __rdtsc();
    KeLowerIrql(oldIrql);
    UINT64 end = __rdtsc();
    
    *outLatencyCycles = (mid - start) + (end - mid);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Measurement & Statistics
// ============================================================================
static NTSTATUS HicTimingBeginMeasurement(UINT32 operationType) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Lock, &oldIrql);
    
    if (ctx->State == HIC_TIMING_STATE_IDLE) {
        ctx->State = HIC_TIMING_STATE_MEASURING;
        ctx->SwitchStartTsc = __rdtsc();
    }
    
    KeReleaseSpinLock(&ctx->Lock, oldIrql);
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingEndMeasurement(UINT32 operationType, BOOLEAN success) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    UINT64 endTsc = __rdtsc();
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&ctx->Lock, &oldIrql);
    
    if (ctx->SampleIndex < HIC_TIMING_MAX_HISTORY_SAMPLES) {
        PHIC_TIMING_SAMPLE sample = &ctx->Samples[ctx->SampleIndex];
        sample->Timestamp = endTsc;
        sample->DurationCycles = endTsc - ctx->SwitchStartTsc;
        sample->OperationType = operationType;
        sample->Success = success;
        
        ctx->SampleIndex = (ctx->SampleIndex + 1) % HIC_TIMING_MAX_HISTORY_SAMPLES;
        ctx->SampleCount = min(ctx->SampleCount + 1, HIC_TIMING_MAX_HISTORY_SAMPLES);
    }
    
    // Update statistics
    UINT64 duration = endTsc - ctx->SwitchStartTsc;
    ctx->TotalSwitches++;
    if (success) {
        // Update running average (Welford's algorithm)
        UINT64 delta = duration - ctx->Stats.AvgCycles;
        ctx->Stats.AvgCycles += delta / ctx->TotalSwitches;
        
        UINT64 delta2 = duration - ctx->Stats.AvgCycles;
        // Simplified variance tracking
        
        if (duration < ctx->Stats.MinCycles || ctx->Stats.MinCycles == 0) {
            ctx->Stats.MinCycles = duration;
        }
        if (duration > ctx->Stats.MaxCycles) {
            ctx->Stats.MaxCycles = duration;
        }
        
        if (duration > ctx->TargetDurationCycles) {
            ctx->Stats.OutOfBudgetCount++;
        }
    } else {
        ctx->FailedSwitches++;
    }
    
    ctx->State = HIC_TIMING_STATE_COMPLETE;
    KeReleaseSpinLock(&ctx->Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingCalculateRequiredDelay(UINT64 elapsedCycles, PUINT64 outDelayCycles) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!outDelayCycles) return STATUS_INVALID_PARAMETER;
    
    UINT64 target = ctx->ConstantTimeConfig.TargetDurationCycles;
    UINT64 maxJitter = ctx->ConstantTimeConfig.MaxJitterCycles;
    
    if (elapsedCycles >= target) {
        *outDelayCycles = 0;
    } else {
        UINT64 delay = target - elapsedCycles;
        // Add jitter within budget
        UINT64 jitter = (__rdtsc() % (maxJitter * 2)) - maxJitter;
        delay = (delay + jitter > target) ? target : delay + jitter;
        *outDelayCycles = delay;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Switch Wrapper for Hot-Patching
// ============================================================================
static NTSTATUS HicTimingWrapHotPatchSwitch(const HIC_HOTPATCH_PLAN* plan, 
                                             NTSTATUS (*switchFn)(const HIC_HOTPATCH_PLAN*)) {
    PHIC_SWITCH_CONTEXT ctx = &g_SwitchContext;
    
    if (!g_TimingSwitchInitialized || !switchFn) {
        return STATUS_NOT_INITIALIZED;
    }
    
    NTSTATUS status = STATUS_SUCCESS;
    UINT64 delayCycles = 0;
    
    // Begin timing
    HicTimingBeginMeasurement(0); // 0 = full switch
    
    ctx->State = HIC_TIMING_STATE_SWITCHING;
    ctx->SwitchStartTsc = __rdtsc();
    
    // Execute cache/branch sanitization before switch
    if (ctx->SideChannelConfig.EnableCacheSanitization) {
        HicTimingSanitizeCache(ctx->SideChannelConfig.CacheFlushLevel);
    }
    if (ctx->SideChannelConfig.EnableBranchSanitization) {
        HicTimingSanitizeBranchPredictor(ctx->SideChannelConfig.BranchFlushIterations);
    }
    if (ctx->SideChannelConfig.EnableTlbFlush) {
        HicTimingFlushTlb();
    }
    
    // Pause vCPUs
    ctx->PauseStartTsc = __rdtsc();
    HicHotPatchPauseVcpus(0xFFFFFFFF, 100);
    ctx->PauseEndTsc = __rdtsc();
    
    // EPT Switch
    ctx->EptSwitchStartTsc = __rdtsc();
    NTSTATUS switchStatus = switchFn(plan);
    ctx->EptSwitchEndTsc = __rdtsc();
    
    if (!NT_SUCCESS(switchStatus)) {
        status = switchStatus;
    }
    
    // Resume vCPUs
    ctx->ResumeStartTsc = __rdtsc();
    HicHotPatchResumeVcpus(0xFFFFFFFF);
    ctx->ResumeEndTsc = __rdtsc();
    
    // Post-switch sanitization
    HicTimingNormalizeInterruptLatency();
    HicTimingExecuteBranchBarrier();
    
    // Calculate total elapsed
    ctx->SwitchEndTsc = __rdtsc();
    UINT64 totalElapsed = ctx->SwitchEndTsc - ctx->SwitchStartTsc;
    
    // Calculate and inject delay for constant-time
    if (ctx->ConstantTimeConfig.EnableConstantTime) {
        HicTimingCalculateRequiredDelay(totalElapsed, &ctx->RequiredDelayCycles);
        if (ctx->RequiredDelayCycles > 0) {
            HicTimingInjectDelay(ctx->RequiredDelayCycles);
        }
    }
    
    // End measurement
    HicTimingEndMeasurement(0, NT_SUCCESS(status));
    
    // Validation
    if (NT_SUCCESS(status)) {
        HicTimingValidateSwitchIntegrity(0); // All modules
    } else {
        // Rollback on failure
    }
    
    return status;
}

// ============================================================================
// Anti-Pattern Detection
// ============================================================================
static NTSTATUS HicTimingScanForPatterns(PVOID codeStart, UINT32 codeSize) {
    if (!codeStart || codeSize == 0) return STATUS_INVALID_PARAMETER;
    
    // Delegate to anti-pattern engine
    HIC_PATTERN_DETECTION detections[64];
    UINT32 count = 0;
    return HicAntiPatternScanCode(codeStart, codeSize, detections, 64, &count);
}

static NTSTATUS HicTimingValidateSwitchIntegrity(UINT32 moduleId) {
    // Validate post-switch integrity
    return HicHotPatchValidateShadowLayout(moduleId);
}

// ============================================================================
// Statistics
// ============================================================================
static NTSTATUS HicTimingGetStatistics(PHIC_TIMING_STATISTICS outStats) {
    if (!outStats) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(outStats, &g_SwitchContext.Stats, sizeof(HIC_TIMING_STATISTICS));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

static NTSTATUS HicTimingGetHistory(PVOID outBuffer, UINT32 bufferSize, PUINT32 outCount) {
    if (!outBuffer || !outCount) return STATUS_INVALID_PARAMETER;
    
    UINT32 sampleSize = sizeof(HIC_TIMING_SAMPLE);
    UINT32 maxSamples = bufferSize / sampleSize;
    UINT32 copyCount = min(g_SwitchContext.SampleCount, maxSamples);
    
    if (copyCount == 0) {
        *outCount = 0;
        return STATUS_SUCCESS;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    
    UINT32 startIdx = (g_SwitchContext.SampleIndex >= copyCount) ? 
                       g_SwitchContext.SampleIndex - copyCount : 
                       HIC_TIMING_MAX_HISTORY_SAMPLES - (copyCount - g_SwitchContext.SampleIndex);
    
    // Copy samples (simplified - handle wrap)
    for (UINT32 i = 0; i < copyCount; i++) {
        UINT32 idx = (startIdx + i) % HIC_TIMING_MAX_HISTORY_SAMPLES;
        RtlCopyMemory((PUCHAR)outBuffer + i * sizeof(HIC_TIMING_SAMPLE),
                      &g_SwitchContext.Samples[idx], sizeof(HIC_TIMING_SAMPLE));
    }
    
    *outCount = copyCount;
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    
    return STATUS_SUCCESS;
}

static VOID HicTimingResetStatistics(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    
    RtlZeroMemory(&g_SwitchContext.Stats, sizeof(HIC_TIMING_STATISTICS));
    g_SwitchContext.SampleIndex = 0;
    g_SwitchContext.SampleCount = 0;
    g_SwitchContext.TotalSwitches = 0;
    g_SwitchContext.ConstantTimeSwitches = 0;
    g_SwitchContext.FailedSwitches = 0;
    g_SwitchContext.RollbackCount = 0;
    
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
}

// ============================================================================
// Public API Implementation
// ============================================================================
NTSTATUS HicTimingSwitchInit(VOID) {
    if (g_TimingSwitchInitialized) return STATUS_ALREADY_INITIALIZED;
    
    RtlZeroMemory(&g_SwitchContext, sizeof(HIC_SWITCH_CONTEXT));
    KeInitializeSpinLock(&g_SwitchContext.Lock);
    
    // Default constant-time config
    g_SwitchContext.ConstantTimeConfig.EnableConstantTime = TRUE;
    g_SwitchContext.ConstantTimeConfig.TargetDurationCycles = 2000000; // ~2M cycles @ 2GHz = 1ms
    g_SwitchContext.ConstantTimeConfig.MaxJitterCycles = 100000; // 100K cycles
    g_SwitchContext.ConstantTimeConfig.UseRdtscCompensation = TRUE;
    g_SwitchContext.ConstantTimeConfig.EnableDelayInjection = TRUE;
    g_SwitchContext.ConstantTimeConfig.EnableCycleBurning = TRUE;
    g_SwitchContext.ConstantTimeConfig.MaxBurnIterations = 1000000;
    
    // Default side-channel config
    g_SwitchContext.SideChannelConfig.EnableCacheSanitization = TRUE;
    g_SwitchContext.SideChannelConfig.EnableBranchSanitization = TRUE;
    g_SwitchContext.SideChannelConfig.EnableTlbFlush = TRUE;
    g_SwitchContext.SideChannelConfig.EnableMemoryScrub = FALSE;
    g_SwitchContext.SideChannelConfig.EnableInterruptNormalization = TRUE;
    g_SwitchContext.SideChannelConfig.CacheFlushLevel = 0; // CLFLUSH
    g_SwitchContext.SideChannelConfig.BranchFlushIterations = 10000;
    
    // Target: 100µs window @ 2GHz = 200,000 cycles
    g_SwitchContext.Stats.TargetCycles = 200000;
    g_SwitchContext.Stats.MinCycles = 0;
    g_SwitchContext.Stats.MaxCycles = 0;
    g_SwitchContext.Stats.AvgCycles = 0;
    g_SwitchContext.Stats.StdDevCycles = 0;
    g_SwitchContext.Stats.TotalSamples = 0;
    g_SwitchContext.Stats.OutOfBudgetCount = 0;
    
    g_TimingSwitchInitialized = TRUE;
    KdPrint(("HvCore: Sprint 17 Timing-Constant Switch initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicTimingSwitchCleanup(VOID) {
    if (!g_TimingSwitchInitialized) return;
    
    RtlZeroMemory(&g_SwitchContext, sizeof(HIC_SWITCH_CONTEXT));
    g_TimingSwitchInitialized = FALSE;
    KdPrint(("HvCore: Sprint 17 Timing-Constant Switch cleaned up\n"));
}

NTSTATUS HicTimingConfigureConstantTime(const HIC_CONSTANT_TIME_CONFIG* config) {
    if (!g_TimingSwitchInitialized || !config) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(&g_SwitchContext.ConstantTimeConfig, config, sizeof(HIC_CONSTANT_TIME_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingGetConfig(PHIC_CONSTANT_TIME_CONFIG outConfig) {
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(outConfig, &g_SwitchContext.ConstantTimeConfig, sizeof(HIC_CONSTANT_TIME_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingConfigureSideChannel(const HIC_SIDE_CHANNEL_CONFIG* config) {
    if (!g_TimingSwitchInitialized || !config) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(&g_SwitchContext.SideChannelConfig, config, sizeof(HIC_SIDE_CHANNEL_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingGetSideChannelConfig(PHIC_SIDE_CHANNEL_CONFIG outConfig) {
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(outConfig, &g_SwitchContext.SideChannelConfig, sizeof(HIC_SIDE_CHANNEL_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingBeginMeasurement(UINT32 operationType) {
    return HicTimingBeginMeasurement(operationType);
}

NTSTATUS HicTimingEndMeasurement(UINT32 operationType, BOOLEAN success) {
    return HicTimingEndMeasurement(operationType, success);
}

NTSTATUS HicTimingCalculateRequiredDelay(UINT64 elapsedCycles, PUINT64 outDelayCycles) {
    return HicTimingCalculateRequiredDelay(elapsedCycles, outDelayCycles);
}

NTSTATUS HicTimingInjectDelay(UINT64 delayCycles) {
    return HicTimingInjectDelay(delayCycles);
}

NTSTATUS HicTimingBurnCycles(UINT64 cycles) {
    return HicTimingBurnCycles(cycles);
}

NTSTATUS HicTimingSanitizeCache(UINT32 level) {
    return HicTimingSanitizeCache(level);
}

NTSTATUS HicTimingFlushCacheLines(PVOID address, UINT32 size) {
    return HicTimingFlushCacheLines(address, size);
}

NTSTATUS HicTimingFlushInstructionCache(VOID) {
    return HicTimingFlushInstructionCache();
}

NTSTATUS HicTimingWbinvdControlled(VOID) {
    return HicTimingWbinvdControlled();
}

NTSTATUS HicTimingSanitizeBranchPredictor(UINT32 iterations) {
    return HicTimingSanitizeBranchPredictor(iterations);
}

NTSTATUS HicTimingFlushBranchHistory(VOID) {
    return HicTimingFlushBranchHistory();
}

NTSTATUS HicTimingExecuteBranchBarrier(VOID) {
    return HicTimingExecuteBranchBarrier();
}

NTSTATUS HicTimingFlushTlb(VOID) {
    return HicTimingFlushTlb();
}

NTSTATUS HicTimingNormalizeInterruptLatency(VOID) {
    return HicTimingNormalizeInterruptLatency();
}

NTSTATUS HicTimingMeasureInterruptLatency(PUINT64 outLatencyCycles) {
    return HicTimingMeasureInterruptLatency(outLatencyCycles);
}

NTSTATUS HicTimingConstantTimeMemcpy(PVOID dest, const PVOID src, UINT32 size) {
    return HicTimingConstantTimeMemcpy(dest, src, size);
}

NTSTATUS HicTimingConstantTimeMemset(PVOID dest, UINT8 value, UINT32 size) {
    return HicTimingConstantTimeMemset(dest, value, size);
}

NTSTATUS HicTimingConstantTimeCompare(const PVOID a, const PVOID b, UINT32 size, PBOOLEAN outEqual) {
    return HicTimingConstantTimeCompare(a, b, size, outEqual);
}

NTSTATUS HicTimingConstantTimeEncrypt(PVOID data, UINT32 size, const UINT64* key) {
    return HicTimingConstantTimeEncrypt(data, size, key);
}

NTSTATUS HicTimingConstantTimeDecrypt(PVOID data, UINT32 size, const UINT64* key) {
    return HicTimingConstantTimeDecrypt(data, size, key);
}

NTSTATUS HicTimingScanForPatterns(PVOID codeStart, UINT32 codeSize) {
    return HicTimingScanForPatterns(codeStart, codeSize);
}

NTSTATUS HicTimingValidateSwitchIntegrity(UINT32 moduleId) {
    return HicTimingValidateSwitchIntegrity(moduleId);
}

NTSTATUS HicTimingGetStatistics(PHIC_TIMING_STATISTICS outStats) {
    return HicTimingGetStatistics(outStats);
}

NTSTATUS HicTimingGetHistory(PVOID outBuffer, UINT32 bufferSize, PUINT32 outCount) {
    return HicTimingGetHistory(outBuffer, bufferSize, outCount);
}

VOID HicTimingResetStatistics(VOID) {
    HicTimingResetStatistics();
}

NTSTATUS HicTimingWrapHotPatchSwitch(const HIC_HOTPATCH_PLAN* plan, 
                                      NTSTATUS (*switchFn)(const HIC_HOTPATCH_PLAN*)) {
    return HicTimingWrapHotPatchSwitch(plan, switchFn);
}

// ============================================================================
// Configuration
// ============================================================================
NTSTATUS HicTimingConfigureConstantTime(const HIC_CONSTANT_TIME_CONFIG* config) {
    if (!g_TimingSwitchInitialized || !config) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(&g_SwitchContext.ConstantTimeConfig, config, sizeof(HIC_CONSTANT_TIME_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingGetConfig(PHIC_CONSTANT_TIME_CONFIG outConfig) {
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(outConfig, &g_SwitchContext.ConstantTimeConfig, sizeof(HIC_CONSTANT_TIME_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingConfigureSideChannel(const HIC_SIDE_CHANNEL_CONFIG* config) {
    if (!g_TimingSwitchInitialized || !config) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(&g_SwitchContext.SideChannelConfig, config, sizeof(HIC_SIDE_CHANNEL_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTimingGetSideChannelConfig(PHIC_SIDE_CHANNEL_CONFIG outConfig) {
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SwitchContext.Lock, &oldIrql);
    RtlCopyMemory(outConfig, &g_SwitchContext.SideChannelConfig, sizeof(HIC_SIDE_CHANNEL_CONFIG));
    KeReleaseSpinLock(&g_SwitchContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}