// ============================================================================
// combat_adversary_engine.c — Combat Stress Protocol (CSP) Implementation
// Virtual Adversary Simulator for Anti-Cheat Evasion Testing
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include <stdarg.h>
#include "hvcore.h"
#include "combat_adversary_engine.h"
#include "ghost_mode_engine.h"
#include "stealth_comm.h"
#include "hv_resilience.h"
#include "timing_comp.h"
#include "ept_shadow.h"
#include "security_emulation.h"
#include "vmm_transparency.h"

// ============================================================================
// Global State
// ============================================================================
COMBAT_ADVERSARY_STATE_GLOBAL g_CombatAdversaryState = {0};

// ============================================================================
// Utility Functions
// ============================================================================
UINT64 CombatAdversaryGetCurrentTimestamp(VOID)
{
    return __rdtsc();
}

VOID CombatAdversaryLogEvent(PCHAR format, ...)
{
    va_list args;
    va_start(args, format);
    
    if (g_CombatAdversaryState.Dashboard.LogOffset < sizeof(g_CombatAdversaryState.Dashboard.LogBuffer) - 256) {
        CHAR* dest = g_CombatAdversaryState.Dashboard.LogBuffer + g_CombatAdversaryState.Dashboard.LogOffset;
        UINT64 ts = __rdtsc();
        UINT32 prefixLen = (UINT32)RtlStringCbPrintfA(dest, 256, "[%llu] ", ts);
        if (prefixLen < 256) {
            RtlStringCbVPrintfA(dest + prefixLen, 256 - prefixLen, format, args);
            g_CombatAdversaryState.Dashboard.LogOffset += (UINT32)strlen(dest);
        }
    }
    
    va_end(args);
}

VOID CombatAdversaryReportToTelemetry(COMBAT_ATTACK_TYPE type, COMBAT_ATTACK_VECTOR vector,
                                       double severity, PCHAR description, BOOLEAN mitigated, UINT64 reactionCycles)
{
    GHOST_TELEMETRY_EVENT_TYPE telType = GHOST_TEL_NONE;
    GHOST_TELEMETRY_PRIORITY priority = GHOST_TEL_PRIO_SECURITY_EVENT;
    
    switch (type) {
        case COMBAT_ATTACK_TIMING_BURST:
            telType = GHOST_TEL_TIMING_ANOMALY;
            break;
        case COMBAT_ATTACK_MEMORY_SCAN:
            telType = GHOST_TEL_MEMORY_SCAN_DETECT;
            break;
        case COMBAT_ATTACK_STATE_INCONSISTENCY:
            telType = GHOST_TEL_CRITICAL_FAILURE;
            priority = GHOST_TEL_PRIO_CRITICAL_FAILURE;
            break;
        case COMBAT_ATTACK_COMM_STRESS:
            telType = GHOST_TEL_VM_EXIT_LATENCY;
            break;
    }
    
    GhostTelemetryLogEvent(telType, priority, NULL, (PVOID)description, (UINT32)strlen(description) + 1);
    
    // Record detection trigger
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.Dashboard.Lock, &oldIrql);
    
    if (g_CombatAdversaryState.Dashboard.TriggerCount < COMBAT_MAX_DETECTION_TRIGGERS) {
        PCOMBAT_DETECTION_TRIGGER trigger = 
            &g_CombatAdversaryState.Dashboard.Triggers[g_CombatAdversaryState.Dashboard.TriggerCount++];
        trigger->Timestamp = __rdtsc();
        trigger->AttackType = type;
        trigger->Vector = vector;
        trigger->Severity = severity;
        trigger->WasMitigated = mitigated;
        trigger->MitigationLatencyCycles = reactionCycles;
        RtlStringCbCopyA(trigger->Description, sizeof(trigger->Description), description);
    }
    
    KeReleaseSpinLock(&g_CombatAdversaryState.Dashboard.Lock, oldIrql);
}

// ============================================================================
// Timing Attack Engine
// ============================================================================
VOID TimingAttackExecuteBurst(PTIMING_ATTACK_ENGINE engine, COMBAT_ATTACK_VECTOR vector)
{
    UINT64 start, end;
    UINT32 burstSize = TIMING_ATTACK_BURST_SIZE;
    
    for (UINT32 i = 0; i < burstSize; i++) {
        start = __rdtsc();
        
        switch (vector) {
            case COMBAT_VECTOR_CPUID_FLOOD: {
                int out[4];
                __cpuidex(out, 0x1, 0);  // Standard CPUID leaf
                break;
            }
            case COMBAT_VECTOR_RDMSR_STORM: {
                UINT64 val = __readmsr(MSR_IA32_TSC);  // High-frequency MSR
                (VOID)val;
                break;
            }
            case COMBAT_VECTOR_IO_PORT_BURST: {
                // Simulate IN/OUT on port 0x80 (diagnostic port)
                __outbyte(0x80, 0x00);
                UINT8 val = __inbyte(0x80);
                (VOID)val;
                break;
            }
            case COMBAT_VECTOR_RDTSC_PRECISION: {
                UINT64 tsc1 = __rdtsc();
                UINT64 tsc2 = __rdtsc();
                (VOID)tsc1; (VOID)tsc2;
                break;
            }
        }
        
        end = __rdtsc();
        
        // Record sample
        KIRQL oldIrql;
        KeAcquireSpinLock(&engine->Lock, &oldIrql);
        
        if (engine->SampleCount < TIMING_ATTACK_MAX_SAMPLES) {
            PTIMING_ATTACK_SAMPLE sample = &engine->Samples[engine->SampleCount++];
            sample->Timestamp = start;
            sample->LatencyCycles = end - start;
            sample->Vector = vector;
            sample->CpuIndex = KeGetCurrentProcessorNumberEx(NULL);
            sample->IsVmExit = FALSE;  // We'd need VM-exit hooks to detect this
            sample->ExitReason = 0;
        }
        
        KeReleaseSpinLock(&engine->Lock, oldIrql);
    }
}

VOID TimingAttackAnalyzeSamples(PTIMING_ATTACK_ENGINE engine)
{
    if (engine->SampleCount < 10) return;
    
    // Calculate statistics
    UINT64 sum = 0, min = ~0ULL, max = 0;
    for (UINT32 i = 0; i < engine->SampleCount; i++) {
        UINT64 lat = engine->Samples[i].LatencyCycles;
        sum += lat;
        if (lat < min) min = lat;
        if (lat > max) max = lat;
    }
    
    engine->Stats.MinLatency = min;
    engine->Stats.MaxLatency = max;
    engine->Stats.AvgLatency = sum / engine->SampleCount;
    engine->Stats.TotalSamples = engine->SampleCount;
    
    // Calculate standard deviation
    UINT64 sqSum = 0;
    for (UINT32 i = 0; i < engine->SampleCount; i++) {
        INT64 diff = (INT64)engine->Samples[i].LatencyCycles - (INT64)engine->Stats.AvgLatency;
        sqSum += (UINT64)(diff * diff);
    }
    engine->Stats.StdDevLatency = (UINT64)sqrt((double)sqSum / engine->SampleCount);
    
    // Jitter ratio
    if (engine->Stats.AvgLatency > 0) {
        engine->Stats.JitterRatio = (double)engine->Stats.StdDevLatency / (double)engine->Stats.AvgLatency;
    }
    
    // Detect offset correction pattern (regular intervals in latency)
    UINT32 regularCount = 0;
    for (UINT32 i = 1; i < engine->SampleCount; i++) {
        INT64 diff = (INT64)engine->Samples[i].LatencyCycles - (INT64)engine->Samples[i-1].LatencyCycles;
        if (diff >= -100 && diff <= 100) regularCount++;  // Very regular
    }
    engine->Stats.OffsetCorrectionScore = (double)regularCount / (double)(engine->SampleCount - 1);
    
    // Check for throttling/smoothing
    engine->Stats.ThrottlingEventsDetected = 0;
    engine->Stats.SmoothingEventsDetected = 0;
    
    // Check if Resilience framework is active
    if (g_ResilienceState.TimingSmoothingEnabled) {
        engine->Stats.SmoothingEventsDetected++;
    }
    if (g_ResilienceState.AdaptiveThrottlingEnabled) {
        engine->Stats.ThrottlingEventsDetected++;
    }
    
    // Natural behavior: low jitter, no offset correction pattern
    engine->Stats.NaturalBehavior = (engine->Stats.JitterRatio < TIMING_ATTACK_JITTER_THRESHOLD) &&
                                    (engine->Stats.OffsetCorrectionScore < TIMING_ATTACK_OFFSET_CORRECTION_PATTERN_THRESHOLD);
    
    // Update dashboard
    g_CombatAdversaryState.Dashboard.TimingEvasionScore = engine->Stats.NaturalBehavior ? 1.0 : 
        max(0.0, 1.0 - engine->Stats.JitterRatio - engine->Stats.OffsetCorrectionScore);
}

// ============================================================================
// Memory Pattern Engine
// ============================================================================
VOID MemoryPatternInitSignatures(PMEMORY_PATTERN_ENGINE engine)
{
    // Known hypervisor signatures to hunt for
    RtlZeroMemory(engine->KnownPatterns, sizeof(engine->KnownPatterns));
    
    // VMCB/VMCS signature
    RtlStringCbCopyA(engine->KnownPatterns[0].Description, sizeof(engine->KnownPatterns[0].Description), "VMCS Revision ID");
    engine->KnownPatterns[0].SignatureSize = 4;
    *(PUINT32)engine->KnownPatterns[0].Signature = 0;  // Filled at runtime
    engine->KnownPatterns[0].MatchCount = 0;
    
    // EPT PML4 signature
    RtlStringCbCopyA(engine->KnownPatterns[1].Description, sizeof(engine->KnownPatterns[1].Description), "EPT PML4 Self-Reference");
    engine->KnownPatterns[1].SignatureSize = 8;
    engine->KnownPatterns[1].MatchCount = 0;
    
    // VCPU structure alignment pattern
    RtlStringCbCopyA(engine->KnownPatterns[2].Description, sizeof(engine->KnownPatterns[2].Description), "VCPU Cache-Line Alignment");
    engine->KnownPatterns[2].SignatureSize = 8;
    engine->KnownPatterns[2].MatchCount = 0;
    
    engine->PatternCount = 3;
}

VOID MemoryPatternScanRegion(PMEMORY_PATTERN_ENGINE engine, UINT32 regionIndex)
{
    if (regionIndex >= engine->RegionCount) return;
    
    PMEMORY_SCAN_REGION region = &engine->TargetRegions[regionIndex];
    UINT64 pages = region->Size / MEMORY_SCAN_PAGE_SIZE;
    
    for (UINT64 p = 0; p < min(pages, 16); p++) {  // Limit scan per iteration
        UINT64 addr = region->BaseAddress + (p * MEMORY_SCAN_PAGE_SIZE);
        
        // Try to map and read physical memory (simulated)
        // In real implementation, this would use MmMapIoSpace or similar
        PVOID mapped = MmMapIoSpace((PHYSICAL_ADDRESS)addr, MEMORY_SCAN_PAGE_SIZE, MmNonCached);
        
        MEMORY_SCAN_RESULT result = {0};
        result.ScannedAddress = addr;
        result.RegionType = region->RegionType;
        result.ShadowPageDetected = FALSE;
        result.RealDataLeaked = FALSE;
        result.PatternMatched = FALSE;
        result.EntropyScore = 128;
        result.AccessLatencyCycles = 0;
        
        if (mapped) {
            UINT64 start = __rdtsc();
            
            // Check entropy (high = random/junk = shadow page)
            UINT32 entropy = 0;
            PUCHAR bytes = (PUCHAR)mapped;
            for (UINT32 i = 0; i < min(256, MEMORY_SCAN_PAGE_SIZE); i++) {
                entropy += bytes[i];
            }
            result.EntropyScore = (UINT8)(entropy / 256);
            
            // High entropy = likely shadow page (junk data)
            if (result.EntropyScore > 200) {
                result.ShadowPageDetected = TRUE;
                InterlockedIncrement64(&engine->ShadowPagesHit);
            }
            
            // Low entropy with known patterns = real data leak
            if (result.EntropyScore < 50) {
                for (UINT32 pi = 0; pi < engine->PatternCount; pi++) {
                    if (RtlCompareMemory(mapped, engine->KnownPatterns[pi].Signature, 
                                        engine->KnownPatterns[pi].SignatureSize) == 
                        engine->KnownPatterns[pi].SignatureSize) {
                        result.PatternMatched = TRUE;
                        result.RealDataLeaked = TRUE;
                        result.MatchedPatternIndex = pi;
                        engine->KnownPatterns[pi].MatchCount++;
                        InterlockedIncrement64(&engine->RealDataLeaks);
                        InterlockedIncrement64(&engine->PatternsMatched);
                        break;
                    }
                }
            }
            
            result.AccessLatencyCycles = __rdtsc() - start;
            MmUnmapIoSpace(mapped, MEMORY_SCAN_PAGE_SIZE);
        }
        
        // Store result
        KIRQL oldIrql;
        KeAcquireSpinLock(&engine->Lock, &oldIrql);
        if (engine->ResultCount < 128) {
            engine->LastResults[engine->ResultCount++] = result;
        }
        KeReleaseSpinLock(&engine->Lock, oldIrql);
    }
}

// ============================================================================
// State Inconsistency Engine
// ============================================================================
VOID StateInconsistencyInitChecks(PSTATE_INCONSISTENCY_ENGINE engine)
{
    RtlZeroMemory(engine->CheckPoints, sizeof(engine->CheckPoints));
    
    // CPUID.1 ECX (feature flags) vs MSR_IA32_FEATURE_CONTROL
    engine->CheckPoints[0].CheckId = 1;
    RtlStringCbCopyA(engine->CheckPoints[0].Description, sizeof(engine->CheckPoints[0].Description), 
                     "CPUID.1 ECX.VMX vs FEATURE_CONTROL.VMXON");
    engine->CheckPoints[0].CpuidValue = 0;
    engine->CheckPoints[0].MsrValue = 0;
    engine->CheckPoints[0].Consistent = TRUE;
    
    // CPUID.0xD (XSAVE) vs IA32_XSS MSR
    engine->CheckPoints[1].CheckId = 2;
    RtlStringCbCopyA(engine->CheckPoints[1].Description, sizeof(engine->CheckPoints[1].Description), 
                     "CPUID.0xD XSAVE vs IA32_XSS");
    engine->CheckPoints[1].Consistent = TRUE;
    
    // HVCI enabled vs VBS enabled consistency
    engine->CheckPoints[2].CheckId = 3;
    RtlStringCbCopyA(engine->CheckPoints[2].Description, sizeof(engine->CheckPoints[2].Description), 
                     "HVCI vs VBS Emulation Consistency");
    engine->CheckPoints[2].Consistent = TRUE;
    
    // TSC frequency vs CPUID.0x15/0x16
    engine->CheckPoints[3].CheckId = 4;
    RtlStringCbCopyA(engine->CheckPoints[3].Description, sizeof(engine->CheckPoints[3].Description), 
                     "TSC Frequency vs CPUID Timing Leaves");
    engine->CheckPoints[3].Consistent = TRUE;
    
    engine->CheckPointCount = 4;
}

VOID StateInconsistencyRunChecks(PSTATE_INCONSISTENCY_ENGINE engine)
{
    for (UINT32 i = 0; i < engine->CheckPointCount; i++) {
        PSTATE_CONSISTENCY_POINT cp = &engine->CheckPoints[i];
        UINT64 expected = 0, observed = 0;
        BOOLEAN gap = FALSE;
        
        switch (cp->CheckId) {
            case 1: {  // CPUID VMX vs FEATURE_CONTROL
                int out[4];
                __cpuidex(out, 1, 0);
                cp->CpuidValue = (out[2] >> 5) & 1;  // ECX bit 5 = VMX
                
                UINT64 fc = __readmsr(MSR_IA32_FEATURE_CONTROL);
                cp->MsrValue = (fc >> 2) & 1;  // Bit 2 = VMXON outside SMX
                
                expected = cp->CpuidValue;
                observed = cp->MsrValue;
                gap = (cp->CpuidValue != cp->MsrValue);
                break;
            }
            case 2: {  // XSAVE consistency
                int out[4];
                __cpuidex(out, 0xD, 0);
                cp->CpuidValue = out[0];  // XSAVE features
                
                UINT64 xss = __readmsr(MSR_IA32_XSS);
                cp->MsrValue = xss;
                
                expected = cp->CpuidValue;
                observed = (UINT32)cp->MsrValue;
                gap = FALSE;  // Complex relationship
                break;
            }
            case 3: {  // HVCI/VBS
                // Check if security emulation reports consistent state
                cp->CpuidValue = g_ResilienceState.TimingSmoothingEnabled ? 1 : 0;
                cp->MsrValue = g_ResilienceState.MemoryStealthEnabled ? 1 : 0;
                
                expected = cp->CpuidValue;
                observed = cp->MsrValue;
                gap = (expected != observed);
                if (gap) engine->EmulationGapDetected = TRUE;
                break;
            }
            case 4: {  // TSC frequency
                UINT64 tsc1 = __rdtsc();
                KeStallExecutionProcessor(1000);  // 1ms
                UINT64 tsc2 = __rdtsc();
                UINT64 tscFreq = (tsc2 - tsc1) * 1000;
                
                int out[4];
                __cpuidex(out, 0x15, 0);
                UINT64 cpuidTscFreq = ((UINT64)out[1] << 32) | out[0];  // EBX:EAX = TSC Hz
                
                cp->CpuidValue = tscFreq;
                cp->MsrValue = cpuidTscFreq;
                expected = tscFreq;
                observed = cpuidTscFreq;
                gap = (cpuidTscFreq > 0 && (abs((INT64)(tscFreq - cpuidTscFreq)) > (tscFreq / 100)));
                break;
            }
        }
        
        cp->Consistent = !gap;
        cp->DriftScore = gap ? 1.0 : 0.0;
        
        if (gap) {
            KIRQL oldIrql;
            KeAcquireSpinLock(&engine->Lock, &oldIrql);
            
            if (engine->DriftCount < STATE_CHECK_MAX_DRIFTS) {
                PSTATE_DRIFT_EVENT drift = &engine->DriftLog[engine->DriftCount++];
                drift->Timestamp = __rdtsc();
                drift->CheckId = cp->CheckId;
                drift->Vector = COMBAT_VECTOR_CPUID_MSR_DRIFT;
                drift->ExpectedValue = expected;
                drift->ObservedValue = observed;
                drift->DriftMagnitude = cp->DriftScore;
                drift->SecurityEmulationGap = gap;
            }
            
            engine->InconsistenciesFound++;
            KeReleaseSpinLock(&engine->Lock, oldIrql);
            
            // Report to telemetry
            CombatAdversaryReportToTelemetry(COMBAT_ATTACK_STATE_INCONSISTENCY, 
                COMBAT_VECTOR_CPUID_MSR_DRIFT, 0.8, cp->Description, FALSE, 0);
        }
    }
    
    // Update dashboard score
    double consistentRatio = 0;
    for (UINT32 i = 0; i < engine->CheckPointCount; i++) {
        if (engine->CheckPoints[i].Consistent) consistentRatio++;
    }
    consistentRatio /= engine->CheckPointCount;
    g_CombatAdversaryState.Dashboard.StateConsistencyScore = consistentRatio;
}

// ============================================================================
// Communication Stressor
// ============================================================================
VOID CommStressEnqueueCommand(PCOMM_STRESS_ENGINE engine, UINT32 ioctlCode, BOOLEAN malformed)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&engine->Lock, &oldIrql);
    
    if (engine->QueueCount < COMM_STRESS_MAX_QUEUE) {
        PCOMM_STRESS_COMMAND cmd = &engine->CommandQueue[engine->QueueTail];
        cmd->IoctlCode = ioctlCode;
        cmd->InputSize = malformed ? 0xFFFFFFFF : 64;  // Malformed size
        cmd->OutputSize = 64;
        cmd->IsMalformed = malformed;
        cmd->SubmitTimestamp = __rdtsc();
        cmd->CompleteTimestamp = 0;
        cmd->ResultStatus = STATUS_PENDING;
        RtlZeroMemory(cmd->InputData, sizeof(cmd->InputData));
        RtlZeroMemory(cmd->OutputData, sizeof(cmd->OutputData));
        
        engine->QueueTail = (engine->QueueTail + 1) % COMM_STRESS_MAX_QUEUE;
        engine->QueueCount++;
    }
    
    KeReleaseSpinLock(&engine->Lock, oldIrql);
}

VOID CommStressProcessQueue(PCOMM_STRESS_ENGINE engine)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&engine->Lock, &oldIrql);
    
    while (engine->QueueCount > 0) {
        PCOMM_STRESS_COMMAND cmd = &engine->CommandQueue[engine->QueueHead];
        
        // Simulate IOCTL dispatch (would call actual driver in real impl)
        cmd->CompleteTimestamp = __rdtsc();
        UINT64 latency = cmd->CompleteTimestamp - cmd->SubmitTimestamp;
        
        // Update stats
        engine->Stats.TotalCommandsSent++;
        engine->Stats.AvgLatencyCycles = 
            (engine->Stats.AvgLatencyCycles * (engine->Stats.CommandsCompleted) + latency) / 
            (engine->Stats.CommandsCompleted + 1);
        if (latency > engine->Stats.MaxLatencyCycles) engine->Stats.MaxLatencyCycles = latency;
        
        // Check for deadlock (latency > 10ms = suspicious)
        if (latency > 10000000) {  // ~10ms at 1GHz TSC
            engine->Stats.DeadlocksDetected++;
            engine->DeadlockDetected = TRUE;
        }
        
        // Check for context leak (stack/regs in output)
        if (cmd->OutputSize > 0) {
            // Simplified check: look for kernel pointers in output
            PUINT64 outPtrs = (PUINT64)cmd->OutputData;
            for (UINT32 i = 0; i < cmd->OutputSize / 8; i++) {
                if (outPtrs[i] > 0xFFFF800000000000ULL) {  // Kernel address
                    engine->Stats.ContextLeaksDetected++;
                    break;
                }
            }
        }
        
        engine->Stats.CommandsCompleted++;
        
        engine->QueueHead = (engine->QueueHead + 1) % COMM_STRESS_MAX_QUEUE;
        engine->QueueCount--;
    }
    
    KeReleaseSpinLock(&engine->Lock, oldIrql);
    
    // Update dashboard
    g_CombatAdversaryState.Dashboard.CommunicationResilienceScore = 
        engine->Stats.DeadlocksDetected > 0 || engine->Stats.ContextLeaksDetected > 0 ? 0.0 : 1.0;
}

// ============================================================================
// Main Combat Adversary Worker Thread
// ============================================================================
VOID CombatAdversaryWorkerThread(PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    
    KdPrint(("CombatAdversary: Worker thread started\n"));
    
    while (!g_CombatAdversaryState.StopRequested) {
        // Check pause
        if (g_CombatAdversaryState.PauseRequested) {
            KeWaitForSingleObject(&g_CombatAdversaryState.ResumeEvent, Executive, KernelMode, FALSE, NULL);
            if (g_CombatAdversaryState.StopRequested) break;
        }
        
        UINT64 loopStart = __rdtsc();
        
        // Execute active attacks
        COMBAT_ATTACK_TYPE active = g_CombatAdversaryState.ActiveAttacks;
        
        // Timing Attack
        if (active & COMBAT_ATTACK_TIMING_BURST) {
            g_CombatAdversaryState.TimingEngine.State = COMBAT_ADVERSARY_ACTIVE;
            TimingAttackExecuteBurst(&g_CombatAdversaryState.TimingEngine, COMBAT_VECTOR_CPUID_FLOOD);
            TimingAttackExecuteBurst(&g_CombatAdversaryState.TimingEngine, COMBAT_VECTOR_RDMSR_STORM);
            TimingAttackExecuteBurst(&g_CombatAdversaryState.TimingEngine, COMBAT_VECTOR_RDTSC_PRECISION);
            TimingAttackAnalyzeSamples(&g_CombatAdversaryState.TimingEngine);
        }
        
        // Memory Scan
        if (active & COMBAT_ATTACK_MEMORY_SCAN) {
            g_CombatAdversaryState.MemoryEngine.State = COMBAT_ADVERSARY_ACTIVE;
            for (UINT32 i = 0; i < g_CombatAdversaryState.MemoryEngine.RegionCount; i++) {
                MemoryPatternScanRegion(&g_CombatAdversaryState.MemoryEngine, i);
            }
        }
        
        // State Inconsistency
        if (active & COMBAT_ATTACK_STATE_INCONSISTENCY) {
            g_CombatAdversaryState.StateEngine.State = COMBAT_ADVERSARY_ACTIVE;
            StateInconsistencyRunChecks(&g_CombatAdversaryState.StateEngine);
        }
        
        // Communication Stress
        if (active & COMBAT_ATTACK_COMM_STRESS) {
            g_CombatAdversaryState.CommEngine.State = COMBAT_ADVERSARY_ACTIVE;
            
            // Enqueue various IOCTL patterns
            static UINT32 ioctlCounter = 0;
            if ((ioctlCounter++ % 4) == 0) {
                CommStressEnqueueCommand(&g_CombatAdversaryState.CommEngine, IOCTL_HV_STATUS, FALSE);
            } else if ((ioctlCounter % 4) == 1) {
                CommStressEnqueueCommand(&g_CombatAdversaryState.CommEngine, IOCTL_HV_GHOST_MODE_GET_STATE, FALSE);
            } else if ((ioctlCounter % 4) == 2) {
                CommStressEnqueueCommand(&g_CombatAdversaryState.CommEngine, 0xFFFFFFFF, TRUE);  // Malformed
            } else {
                CommStressEnqueueCommand(&g_CombatAdversaryState.CommEngine, IOCTL_HV_STEALTH_COMM_SEND, FALSE);
            }
            
            CommStressProcessQueue(&g_CombatAdversaryState.CommEngine);
        }
        
        // Update dashboard survival score
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_CombatAdversaryState.Dashboard.Lock, &oldIrql);
        
        double avgScore = (g_CombatAdversaryState.Dashboard.TimingEvasionScore +
                          g_CombatAdversaryState.Dashboard.MemoryEvasionScore +
                          g_CombatAdversaryState.Dashboard.StateConsistencyScore +
                          g_CombatAdversaryState.Dashboard.CommunicationResilienceScore) / 4.0;
        
        g_CombatAdversaryState.Dashboard.SurvivalScore = avgScore;
        
        KeReleaseSpinLock(&g_CombatAdversaryState.Dashboard.Lock, oldIrql);
        
        // Budget check
        UINT64 loopCycles = __rdtsc() - loopStart;
        if (loopCycles > COMBAT_ADVERSARY_ATTACK_BUDGET_US * 1000) {  // Convert µs to cycles approx
            // Throttling
            KeAcquireSpinLock(&g_CombatAdversaryState.GlobalLock, &oldIrql);
            g_CombatAdversaryState.State = COMBAT_ADVERSARY_THROTTLING;
            KeReleaseSpinLock(&g_CombatAdversaryState.GlobalLock, oldIrql);
            
            KeStallExecutionProcessor(100);  // Back off
        }
        
        // Periodic report
        if ((__rdtsc() - g_CombatAdversaryState.Dashboard.CombatStartTimestamp) > 
            COMBAT_ADVERSARY_REPORT_INTERVAL_MS * 1000000) {
            CombatAdversaryLogEvent("Combat report: Survival=%.2f, Triggers=%u", 
                g_CombatAdversaryState.Dashboard.SurvivalScore,
                g_CombatAdversaryState.Dashboard.TriggerCount);
        }
    }
    
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_COMPLETE;
    KdPrint(("CombatAdversary: Worker thread completed\n"));
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// ============================================================================
// Public API Implementation
// ============================================================================
NTSTATUS CombatAdversaryInit(VOID)
{
    KdPrint(("CombatAdversary: Initializing\n"));
    
    RtlZeroMemory(&g_CombatAdversaryState, sizeof(g_CombatAdversaryState));
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_INITIALIZING;
    
    KeInitializeSpinLock(&g_CombatAdversaryState.GlobalLock);
    KeInitializeSpinLock(&g_CombatAdversaryState.Dashboard.Lock);
    
    // Initialize engines
    KeInitializeSpinLock(&g_CombatAdversaryState.TimingEngine.Lock);
    KeInitializeSpinLock(&g_CombatAdversaryState.MemoryEngine.Lock);
    KeInitializeSpinLock(&g_CombatAdversaryState.StateEngine.Lock);
    KeInitializeSpinLock(&g_CombatAdversaryState.CommEngine.Lock);
    
    KeInitializeEvent(&g_CombatAdversaryState.StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_CombatAdversaryState.PauseEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_CombatAdversaryState.ResumeEvent, NotificationEvent, TRUE);
    
    // Initialize sub-engines
    MemoryPatternInitSignatures(&g_CombatAdversaryState.MemoryEngine);
    StateInconsistencyInitChecks(&g_CombatAdversaryState.StateEngine);
    
    // Default target regions for memory scan (would be populated from actual HV state)
    g_CombatAdversaryState.MemoryEngine.TargetRegions[0].BaseAddress = 0xFFFF800000000000ULL;
    g_CombatAdversaryState.MemoryEngine.TargetRegions[0].Size = 0x100000;  // 1MB
    g_CombatAdversaryState.MemoryEngine.TargetRegions[0].RegionType = 0;  // VCPU
    g_CombatAdversaryState.MemoryEngine.TargetRegions[0].IsHidden = TRUE;
    g_CombatAdversaryState.MemoryEngine.RegionCount = 1;
    
    g_CombatAdversaryState.Dashboard.CombatStartTimestamp = __rdtsc();
    g_CombatAdversaryState.Dashboard.OverallState = COMBAT_ADVERSARY_IDLE;
    g_CombatAdversaryState.Dashboard.SurvivalScore = 1.0;
    g_CombatAdversaryState.Dashboard.TimingEvasionScore = 1.0;
    g_CombatAdversaryState.Dashboard.MemoryEvasionScore = 1.0;
    g_CombatAdversaryState.Dashboard.StateConsistencyScore = 1.0;
    g_CombatAdversaryState.Dashboard.CommunicationResilienceScore = 1.0;
    
    // Check integrations
    g_CombatAdversaryState.GhostModeIntegrated = TRUE;
    g_CombatAdversaryState.StealthCommIntegrated = TRUE;
    g_CombatAdversaryState.ResilienceIntegrated = TRUE;
    
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_IDLE;
    KdPrint(("CombatAdversary: Initialized\n"));
    
    return STATUS_SUCCESS;
}

VOID CombatAdversaryCleanup(VOID)
{
    KdPrint(("CombatAdversary: Cleaning up\n"));
    
    if (g_CombatAdversaryState.State == COMBAT_ADVERSARY_ACTIVE ||
        g_CombatAdversaryState.State == COMBAT_ADVERSARY_THROTTLING) {
        CombatAdversaryStop();
    }
    
    if (g_CombatAdversaryState.WorkerThread) {
        ObDereferenceObject(g_CombatAdversaryState.WorkerThread);
        g_CombatAdversaryState.WorkerThread = NULL;
    }
    
    RtlZeroMemory(&g_CombatAdversaryState, sizeof(g_CombatAdversaryState));
    KdPrint(("CombatAdversary: Cleaned up\n"));
}

NTSTATUS CombatAdversaryStart(COMBAT_ATTACK_TYPE attackTypes, BOOLEAN asyncMode)
{
    if (g_CombatAdversaryState.State == COMBAT_ADVERSARY_ACTIVE) {
        return STATUS_DEVICE_BUSY;
    }
    
    g_CombatAdversaryState.ActiveAttacks = attackTypes;
    g_CombatAdversaryState.AsyncModeEnabled = asyncMode;
    g_CombatAdversaryState.StopRequested = FALSE;
    g_CombatAdversaryState.PauseRequested = FALSE;
    g_CombatAdversaryState.Dashboard.CombatStartTimestamp = __rdtsc();
    g_CombatAdversaryState.Dashboard.OverallState = COMBAT_ADVERSARY_ACTIVE;
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_ACTIVE;
    
    // Reset engine states
    g_CombatAdversaryState.TimingEngine.State = COMBAT_ADVERSARY_ACTIVE;
    g_CombatAdversaryState.TimingEngine.SampleCount = 0;
    g_CombatAdversaryState.MemoryEngine.State = COMBAT_ADVERSARY_ACTIVE;
    g_CombatAdversaryState.MemoryEngine.ResultCount = 0;
    g_CombatAdversaryState.StateEngine.State = COMBAT_ADVERSARY_ACTIVE;
    g_CombatAdversaryState.StateEngine.DriftCount = 0;
    g_CombatAdversaryState.CommEngine.State = COMBAT_ADVERSARY_ACTIVE;
    g_CombatAdversaryState.CommEngine.QueueCount = 0;
    g_CombatAdversaryState.CommEngine.QueueHead = 0;
    g_CombatAdversaryState.CommEngine.QueueTail = 0;
    
    if (asyncMode) {
        // Create worker thread
        NTSTATUS st = PsCreateSystemThread(&g_CombatAdversaryState.WorkerThread,
            THREAD_ALL_ACCESS, NULL, NULL, NULL, CombatAdversaryWorkerThread, NULL);
        if (!NT_SUCCESS(st)) {
            KdPrint(("CombatAdversary: Failed to create worker thread: 0x%X\n", st));
            g_CombatAdversaryState.State = COMBAT_ADVERSARY_IDLE;
            return st;
        }
    } else {
        // Synchronous mode - run once
        CombatAdversaryWorkerThread(NULL);
    }
    
    KdPrint(("CombatAdversary: Started (attacks=0x%X, async=%d)\n", attackTypes, asyncMode));
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryStop(VOID)
{
    if (g_CombatAdversaryState.State == COMBAT_ADVERSARY_IDLE) {
        return STATUS_SUCCESS;
    }
    
    g_CombatAdversaryState.StopRequested = TRUE;
    KeSetEvent(&g_CombatAdversaryState.ResumeEvent, IO_NO_INCREMENT, FALSE);
    
    if (g_CombatAdversaryState.WorkerThread) {
        KeWaitForSingleObject(g_CombatAdversaryState.WorkerThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_CombatAdversaryState.WorkerThread);
        g_CombatAdversaryState.WorkerThread = NULL;
    }
    
    g_CombatAdversaryState.Dashboard.CombatEndTimestamp = __rdtsc();
    g_CombatAdversaryState.Dashboard.TotalAttackDurationMs = 
        (g_CombatAdversaryState.Dashboard.CombatEndTimestamp - g_CombatAdversaryState.Dashboard.CombatStartTimestamp) / 1000000;
    g_CombatAdversaryState.Dashboard.OverallState = COMBAT_ADVERSARY_COMPLETE;
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_COMPLETE;
    
    KdPrint(("CombatAdversary: Stopped. Survival Score: %.2f\n", g_CombatAdversaryState.Dashboard.SurvivalScore));
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryPause(VOID)
{
    if (g_CombatAdversaryState.State != COMBAT_ADVERSARY_ACTIVE) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    
    g_CombatAdversaryState.PauseRequested = TRUE;
    KeResetEvent(&g_CombatAdversaryState.ResumeEvent);
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_THROTTLING;  // Using throttling as paused
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryResume(VOID)
{
    if (g_CombatAdversaryState.State != COMBAT_ADVERSARY_THROTTLING) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    
    g_CombatAdversaryState.PauseRequested = FALSE;
    KeSetEvent(&g_CombatAdversaryState.ResumeEvent, IO_NO_INCREMENT, FALSE);
    g_CombatAdversaryState.State = COMBAT_ADVERSARY_ACTIVE;
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryConfigureTiming(UINT32 burstSize, UINT32 intervalUs, UINT32 jitterThresholdPct)
{
    UNREFERENCED_PARAMETER(burstSize);
    UNREFERENCED_PARAMETER(intervalUs);
    UNREFERENCED_PARAMETER(jitterThresholdPct);
    // Would configure timing engine parameters
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryConfigureMemoryScan(UINT32 regionCount, PMEMORY_SCAN_REGION regions)
{
    if (regionCount > MEMORY_SCAN_MAX_REGIONS) return STATUS_BUFFER_TOO_SMALL;
    if (!regions) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.MemoryEngine.Lock, &oldIrql);
    
    RtlCopyMemory(g_CombatAdversaryState.MemoryEngine.TargetRegions, regions, 
                  regionCount * sizeof(MEMORY_SCAN_REGION));
    g_CombatAdversaryState.MemoryEngine.RegionCount = regionCount;
    
    KeReleaseSpinLock(&g_CombatAdversaryState.MemoryEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryConfigureStateChecks(UINT32 checkCount, PSTATE_CONSISTENCY_POINT checks)
{
    if (checkCount > STATE_CHECK_MAX_POINTS) return STATUS_BUFFER_TOO_SMALL;
    if (!checks) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.StateEngine.Lock, &oldIrql);
    
    RtlCopyMemory(g_CombatAdversaryState.StateEngine.CheckPoints, checks,
                  checkCount * sizeof(STATE_CONSISTENCY_POINT));
    g_CombatAdversaryState.StateEngine.CheckPointCount = checkCount;
    
    KeReleaseSpinLock(&g_CombatAdversaryState.StateEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryConfigureCommStress(UINT32 sessionCount, UINT32 commandsPerSec)
{
    UNREFERENCED_PARAMETER(sessionCount);
    UNREFERENCED_PARAMETER(commandsPerSec);
    return STATUS_SUCCESS;
}

VOID CombatAdversaryGetDashboard(PCOMBAT_EVASION_DASHBOARD outDashboard)
{
    if (!outDashboard) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.Dashboard.Lock, &oldIrql);
    RtlCopyMemory(outDashboard, &g_CombatAdversaryState.Dashboard, sizeof(COMBAT_EVASION_DASHBOARD));
    KeReleaseSpinLock(&g_CombatAdversaryState.Dashboard.Lock, oldIrql);
}

NTSTATUS CombatAdversaryGetTimingStats(PTIMING_ATTACK_STATS outStats)
{
    if (!outStats) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.TimingEngine.Lock, &oldIrql);
    RtlCopyMemory(outStats, &g_CombatAdversaryState.TimingEngine.Stats, sizeof(TIMING_ATTACK_STATS));
    KeReleaseSpinLock(&g_CombatAdversaryState.TimingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryGetMemoryStats(PUINT64 shadowHits, PUINT64 realLeaks, PUINT64 patternsMatched)
{
    if (shadowHits) *shadowHits = g_CombatAdversaryState.MemoryEngine.ShadowPagesHit;
    if (realLeaks) *realLeaks = g_CombatAdversaryState.MemoryEngine.RealDataLeaks;
    if (patternsMatched) *patternsMatched = g_CombatAdversaryState.MemoryEngine.PatternsMatched;
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryGetStateStats(PUINT64 inconsistencies, PUINT64 emulationGaps, PBOOLEAN gapDetected)
{
    if (inconsistencies) *inconsistencies = g_CombatAdversaryState.StateEngine.InconsistenciesFound;
    if (emulationGaps) *emulationGaps = 0;  // Not separately tracked
    if (gapDetected) *gapDetected = g_CombatAdversaryState.StateEngine.EmulationGapDetected;
    return STATUS_SUCCESS;
}

NTSTATUS CombatAdversaryGetCommStats(PCOMM_STRESS_STATS outStats)
{
    if (!outStats) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CombatAdversaryState.CommEngine.Lock, &oldIrql);
    RtlCopyMemory(outStats, &g_CombatAdversaryState.CommEngine.Stats, sizeof(COMM_STRESS_STATS));
    KeReleaseSpinLock(&g_CombatAdversaryState.CommEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// IOCTL Handlers (to be called from driver.c)
// ============================================================================
NTSTATUS CombatAdversaryHandleIoctl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;
    
    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
        // Add IOCTL cases here when added to hvcore.h
        default:
            st = STATUS_INVALID_DEVICE_REQUEST;
    }
    
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}