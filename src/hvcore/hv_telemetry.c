// ============================================================================
// hv_telemetry.c — Correlated Telemetry & Observability Engine
// Sprint 6: Operation Orchestrator & Transactional Engine
// ============================================================================
#include "hv_telemetry.h"
#include "hvcore.h"
#include "hv_mission.h"

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HIC_TELEMETRY_BUFFER        g_TelemetryBuffer;
static HIC_CORRELATION_CONTEXT     g_CorrelationContexts[HIC_MAX_CORRELATION_CONTEXTS];
static KSPIN_LOCK                  g_CorrelationLock;
static volatile LONG64             g_EventIdCounter = 1;
static HIC_TELEMETRY_SEVERITY      g_MinSeverity = HIC_TELEMETRY_INFO;
static BOOLEAN                     g_TelemetryEnabled = TRUE;

// ---------------------------------------------------------------------------
// Initialization / Cleanup
// ---------------------------------------------------------------------------
NTSTATUS HicTelemetryInit(VOID)
{
    RtlZeroMemory(&g_TelemetryBuffer, sizeof(HIC_TELEMETRY_BUFFER));
    KeInitializeSpinLock(&g_TelemetryBuffer.Lock);
    g_TelemetryBuffer.Enabled = TRUE;
    g_TelemetryBuffer.OverflowMode = TRUE; // Overwrite oldest
    
    KeInitializeSpinLock(&g_CorrelationLock);
    RtlZeroMemory(g_CorrelationContexts, sizeof(g_CorrelationContexts));
    
    return STATUS_SUCCESS;
}

VOID HicTelemetryCleanup(VOID)
{
    g_TelemetryBuffer.Enabled = FALSE;
    // No dynamic allocations to free
}

// ---------------------------------------------------------------------------
// Correlation Context Management
// ---------------------------------------------------------------------------
static PHIC_CORRELATION_CONTEXT HicTelemetryFindOrCreateContext(UINT64 correlationId, UINT64 missionId, UINT64 traceId, UINT32 vcpuMask, HIC_MISSION_TYPE type)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CorrelationLock, &oldIrql);
    
    // Find existing
    for (UINT32 i = 0; i < HIC_MAX_CORRELATION_CONTEXTS; i++) {
        if (g_CorrelationContexts[i].Active && g_CorrelationContexts[i].CorrelationId == correlationId) {
            KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
            return &g_CorrelationContexts[i];
        }
    }
    
    // Create new
    for (UINT32 i = 0; i < HIC_MAX_CORRELATION_CONTEXTS; i++) {
        if (!g_CorrelationContexts[i].Active) {
            g_CorrelationContexts[i].Active = TRUE;
            g_CorrelationContexts[i].CorrelationId = correlationId;
            g_CorrelationContexts[i].MissionId = missionId;
            g_CorrelationContexts[i].TraceId = traceId;
            g_CorrelationContexts[i].StartTsc = __rdtsc();
            g_CorrelationContexts[i].VcpuMask = vcpuMask;
            g_CorrelationContexts[i].MissionType = type;
            g_CorrelationContexts[i].EventCount = 0;
            g_CorrelationContexts[i].TotalLatencyCycles = 0;
            g_CorrelationContexts[i].MaxLatencyCycles = 0;
            
            KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
            return &g_CorrelationContexts[i];
        }
    }
    
    KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
    return NULL; // Exhausted
}

static VOID HicTelemetryUpdateContext(PHIC_CORRELATION_CONTEXT ctx, UINT64 latencyCycles)
{
    if (!ctx) return;
    
    InterlockedIncrement(&ctx->EventCount);
    InterlockedAdd64(&ctx->TotalLatencyCycles, latencyCycles);
    
    UINT64 oldMax = ctx->MaxLatencyCycles;
    while (latencyCycles > oldMax) {
        if (InterlockedCompareExchange64(&ctx->MaxLatencyCycles, latencyCycles, oldMax) == oldMax) {
            break;
        }
        oldMax = ctx->MaxLatencyCycles;
    }
}

static VOID HicTelemetryCloseContext(UINT64 correlationId)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CorrelationLock, &oldIrql);
    
    for (UINT32 i = 0; i < HIC_MAX_CORRELATION_CONTEXTS; i++) {
        if (g_CorrelationContexts[i].Active && g_CorrelationContexts[i].CorrelationId == correlationId) {
            g_CorrelationContexts[i].Active = FALSE;
            break;
        }
    }
    
    KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
}

// ---------------------------------------------------------------------------
// Core Event Logging
// ---------------------------------------------------------------------------
VOID HicTelemetryLogEvent(
    HIC_TELEMETRY_EVENT_TYPE type,
    HIC_TELEMETRY_SEVERITY severity,
    UINT64 correlationId,
    UINT64 missionId,
    UINT64 traceId,
    UINT32 vcpuIndex,
    const UINT64* payload,
    UINT32 payloadSize,
    const CHAR* description
)
{
    if (!g_TelemetryBuffer.Enabled) return;
    if (severity < g_MinSeverity) return;
    
    // Fast path: allocate event slot
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryBuffer.Lock, &oldIrql);
    
    LONG64 writeIdx = InterlockedIncrement64(&g_TelemetryBuffer.WriteIndex) - 1;
    LONG64 slotIdx = writeIdx % HIC_TELEMETRY_BUFFER_EVENTS;
    
    PHIC_TELEMETRY_EVENT evt = &g_TelemetryBuffer.Events[slotIdx];
    
    // Check for overflow
    LONG64 readIdx = g_TelemetryBuffer.ReadIndex;
    if (writeIdx - readIdx >= HIC_TELEMETRY_BUFFER_EVENTS) {
        g_TelemetryBuffer.DroppedCount++;
        if (!g_TelemetryBuffer.OverflowMode) {
            // Drop mode: revert write index
            InterlockedDecrement64(&g_TelemetryBuffer.WriteIndex);
            KeReleaseSpinLock(&g_TelemetryBuffer.Lock, oldIrql);
            return;
        }
        // Overwrite mode: advance read index
        InterlockedIncrement64(&g_TelemetryBuffer.ReadIndex);
    }
    
    // Fill event
    evt->EventId = InterlockedIncrement64(&g_EventIdCounter);
    evt->TimestampTsc = __rdtsc();
    evt->CorrelationId = correlationId;
    evt->MissionId = missionId;
    evt->TraceId = traceId;
    evt->VcpuIndex = vcpuIndex;
    evt->CpuNumber = (UINT32)KeGetCurrentProcessorNumber();
    evt->Type = type;
    evt->Severity = severity;
    evt->PayloadSize = min(payloadSize, 8 * sizeof(UINT64));
    
    if (payload && payloadSize > 0) {
        RtlCopyMemory(evt->Payload, payload, evt->PayloadSize);
    } else {
        RtlZeroMemory(evt->Payload, sizeof(evt->Payload));
    }
    
    if (description) {
        RtlStringCchCopyA(evt->Description, 128, description);
    } else {
        evt->Description[0] = '\0';
    }
    
    // Update correlation context
    PHIC_CORRELATION_CONTEXT ctx = NULL;
    if (correlationId != 0) {
        // Find context (lock-free read)
        for (UINT32 i = 0; i < HIC_MAX_CORRELATION_CONTEXTS; i++) {
            if (g_CorrelationContexts[i].Active && g_CorrelationContexts[i].CorrelationId == correlationId) {
                ctx = &g_CorrelationContexts[i];
                break;
            }
        }
        
        if (ctx) {
            HicTelemetryUpdateContext(ctx, payload && payloadSize > 0 ? payload[0] : 0);
        }
    }
    
    g_TelemetryBuffer.EventCounter++;
    
    KeReleaseSpinLock(&g_TelemetryBuffer.Lock, oldIrql);
}

// ---------------------------------------------------------------------------
// Mission-scoped Logging
// ---------------------------------------------------------------------------
VOID HicTelemetryMissionLog(PHIC_MISSION mission, HIC_TELEMETRY_EVENT_TYPE type, HIC_TELEMETRY_SEVERITY severity, const CHAR* desc)
{
    if (!mission) return;
    
    HicTelemetryLogEvent(type, severity, 
                         mission->CorrelationId, mission->MissionId, mission->TelemetryTraceId,
                         0xFFFFFFFF, // No specific vCPU
                         NULL, 0, desc);
}

VOID HicTelemetryMissionLogPayload(PHIC_MISSION mission, HIC_TELEMETRY_EVENT_TYPE type, HIC_TELEMETRY_SEVERITY severity, const UINT64* payload, UINT32 payloadSize, const CHAR* desc)
{
    if (!mission) return;
    
    HicTelemetryLogEvent(type, severity,
                         mission->CorrelationId, mission->MissionId, mission->TelemetryTraceId,
                         0xFFFFFFFF,
                         payload, payloadSize, desc);
}

// ---------------------------------------------------------------------------
// Query & Analysis
// ---------------------------------------------------------------------------
NTSTATUS HicTelemetryQuery(PHIC_TELEMETRY_QUERY query, PHIC_TELEMETRY_EVENT outEvents, UINT32 maxEvents, PUINT32 outCount)
{
    if (!query || !outEvents || !outCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryBuffer.Lock, &oldIrql);
    
    LONG64 writeIdx = g_TelemetryBuffer.WriteIndex;
    LONG64 readIdx = g_TelemetryBuffer.ReadIndex;
    LONG64 available = writeIdx - readIdx;
    
    if (available <= 0) {
        *outCount = 0;
        KeReleaseSpinLock(&g_TelemetryBuffer.Lock, oldIrql);
        return STATUS_SUCCESS;
    }
    
    UINT32 count = 0;
    LONG64 startIdx = writeIdx - 1; // Most recent first
    
    for (LONG64 i = 0; i < available && count < maxEvents; i++) {
        LONG64 idx = (startIdx - i) % HIC_TELEMETRY_BUFFER_EVENTS;
        if (idx < 0) idx += HIC_TELEMETRY_BUFFER_EVENTS;
        
        PHIC_TELEMETRY_EVENT evt = &g_TelemetryBuffer.Events[idx];
        
        // Apply filters
        if (query->StartTsc && evt->TimestampTsc < query->StartTsc) continue;
        if (query->EndTsc && evt->TimestampTsc > query->EndTsc) continue;
        if (query->CorrelationId && evt->CorrelationId != query->CorrelationId) continue;
        if (query->MissionId && evt->MissionId != query->MissionId) continue;
        if (query->TypeFilter && evt->Type != query->TypeFilter) continue;
        if (evt->Severity < query->MinSeverity) continue;
        if (query->VcpuFilter != 0xFFFFFFFF && evt->VcpuIndex != query->VcpuFilter) continue;
        
        // Copy event
        RtlCopyMemory(&outEvents[count], evt, sizeof(HIC_TELEMETRY_EVENT));
        count++;
    }
    
    *outCount = count;
    KeReleaseSpinLock(&g_TelemetryBuffer.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTelemetryGetStats(PHIC_TELEMETRY_STATS outStats)
{
    if (!outStats) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outStats, sizeof(HIC_TELEMETRY_STATS));
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryBuffer.Lock, &oldIrql);
    
    LONG64 writeIdx = g_TelemetryBuffer.WriteIndex;
    LONG64 readIdx = g_TelemetryBuffer.ReadIndex;
    LONG64 available = writeIdx - readIdx;
    
    outStats->TotalEvents = g_TelemetryBuffer.EventCounter;
    outStats->DroppedEvents = g_TelemetryBuffer.DroppedCount;
    
    UINT64 totalLatency = 0;
    UINT64 latencyCount = 0;
    UINT64 maxLatency = 0;
    UINT64 missionSuccess = 0, missionFailure = 0, missionRollback = 0;
    UINT64 totalMissionDuration = 0, maxMissionDuration = 0;
    UINT64 missionCount = 0;
    
    for (LONG64 i = 0; i < available; i++) {
        LONG64 idx = (readIdx + i) % HIC_TELEMETRY_BUFFER_EVENTS;
        PHIC_TELEMETRY_EVENT evt = &g_TelemetryBuffer.Events[idx];
        
        if (evt->Type < 0x700) {
            outStats->EventsByType[evt->Type]++;
        }
        outStats->EventsBySeverity[evt->Severity]++;
        if (evt->VcpuIndex < 64) {
            outStats->EventsByVcpu[evt->VcpuIndex]++;
        }
        
        // Latency from payload
        if (evt->PayloadSize >= sizeof(UINT64)) {
            UINT64 latency = evt->Payload[0];
            totalLatency += latency;
            latencyCount++;
            if (latency > maxLatency) maxLatency = latency;
        }
        
        // Mission stats
        if (evt->Type == HIC_TELEMETRY_MISSION_COMMITTED) {
            missionSuccess++;
            if (evt->PayloadSize >= sizeof(UINT64)) {
                totalMissionDuration += evt->Payload[0];
                missionCount++;
                if (evt->Payload[0] > maxMissionDuration) maxMissionDuration = evt->Payload[0];
            }
        } else if (evt->Type == HIC_TELEMETRY_MISSION_FAILED) {
            missionFailure++;
        } else if (evt->Type == HIC_TELEMETRY_MISSION_ROLLED_BACK) {
            missionRollback++;
        }
    }
    
    if (latencyCount > 0) outStats->AvgLatencyCycles = totalLatency / latencyCount;
    outStats->MaxLatencyCycles = maxLatency;
    outStats->MissionSuccessCount = missionSuccess;
    outStats->MissionFailureCount = missionFailure;
    outStats->MissionRollbackCount = missionRollback;
    if (missionCount > 0) outStats->AvgMissionDurationUs = totalMissionDuration / missionCount / 3000ULL;
    outStats->MaxMissionDurationUs = maxMissionDuration / 3000ULL;
    
    KeReleaseSpinLock(&g_TelemetryBuffer.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicTelemetryGetCorrelationContext(UINT64 correlationId, PHIC_CORRELATION_CONTEXT outContext)
{
    if (!outContext || correlationId == 0) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_CorrelationLock, &oldIrql);
    
    for (UINT32 i = 0; i < HIC_MAX_CORRELATION_CONTEXTS; i++) {
        if (g_CorrelationContexts[i].Active && g_CorrelationContexts[i].CorrelationId == correlationId) {
            RtlCopyMemory(outContext, &g_CorrelationContexts[i], sizeof(HIC_CORRELATION_CONTEXT));
            KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_CorrelationLock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS HicTelemetryAnalyzeMission(UINT64 missionId, PVOID outAnalysis, UINT32 bufferSize, PUINT32 outSize)
{
    // Build a comprehensive mission analysis report
    typedef struct _MISSION_ANALYSIS {
        UINT64 MissionId;
        UINT64 CorrelationId;
        HIC_MISSION_TYPE Type;
        UINT64 StartTsc, EndTsc;
        UINT64 DurationUs;
        HIC_MISSION_STATE FinalState;
        NTSTATUS FinalStatus;
        UINT32 StepCount;
        UINT32 FailedStep;
        UINT64 TotalLatencyCycles;
        UINT64 MaxStepLatencyCycles;
        UINT32 VmexitCount;
        UINT64 AvgVmexitLatency;
        UINT32 SpoofOperations;
        UINT32 CacheFlushes;
        UINT32 MemoryBarriers;
        UINT32 RollbackOperations;
        BOOLEAN LatencyBudgetExceeded;
        BOOLEAN IntegrityCheckFailed;
        CHAR   RootCause[256];
    } MISSION_ANALYSIS, *PMISSION_ANALYSIS;
    
    if (!outAnalysis || bufferSize < sizeof(MISSION_ANALYSIS) || !outSize) {
        return STATUS_INVALID_PARAMETER;
    }
    
    PMISSION_ANALYSIS analysis = (PMISSION_ANALYSIS)outAnalysis;
    RtlZeroMemory(analysis, sizeof(MISSION_ANALYSIS));
    
    HIC_TELEMETRY_QUERY query = { 0 };
    query.MissionId = missionId;
    query.MaxEvents = 1000;
    
    HIC_TELEMETRY_EVENT events[1000];
    UINT32 eventCount = 0;
    NTSTATUS status = HicTelemetryQuery(&query, events, 1000, &eventCount);
    if (!NT_SUCCESS(status)) return status;
    
    analysis->MissionId = missionId;
    
    UINT64 totalLatency = 0, maxLatency = 0, latencyCount = 0;
    UINT32 vmexitCount = 0, spoofOps = 0, cacheFlushes = 0, memBarriers = 0, rollbacks = 0;
    UINT64 startTsc = 0, endTsc = 0;
    BOOLEAN budgetExceeded = FALSE, integrityFailed = FALSE;
    
    for (UINT32 i = 0; i < eventCount; i++) {
        PHIC_TELEMETRY_EVENT evt = &events[i];
        
        if (startTsc == 0 || evt->TimestampTsc < startTsc) startTsc = evt->TimestampTsc;
        if (evt->TimestampTsc > endTsc) endTsc = evt->TimestampTsc;
        
        if (evt->Type == HIC_TELEMETRY_MISSION_SUBMITTED) {
            analysis->CorrelationId = evt->CorrelationId;
        }
        
        if (evt->Type >= HIC_TELEMETRY_VMEXIT_INTERCEPT && evt->Type <= HIC_TELEMETRY_VMEXIT_IO) {
            vmexitCount++;
            if (evt->PayloadSize >= sizeof(UINT64)) {
                totalLatency += evt->Payload[0];
                latencyCount++;
            }
        }
        
        if (evt->Type == HIC_TELEMETRY_SPOOF_APPLIED) spoofOps++;
        if (evt->Type == HIC_TELEMETRY_SPOOF_LATENCY && evt->PayloadSize >= sizeof(UINT64)) {
            if (evt->Payload[0] > 5000) budgetExceeded = TRUE;
        }
        if (evt->Type == HIC_TELEMETRY_SPOOF_INTEGRITY && evt->Severity >= HIC_TELEMETRY_ERROR) {
            integrityFailed = TRUE;
        }
        if (evt->PayloadSize >= sizeof(UINT64) && evt->Payload[0] > maxLatency) {
            maxLatency = evt->Payload[0];
        }
        
        // Count specific operations from description or payload
        if (evt->Type == HIC_TELEMETRY_MISSION_STEP_END) {
            analysis->StepCount++;
        }
    }
    
    analysis->StartTsc = startTsc;
    analysis->EndTsc = endTsc;
    analysis->DurationUs = (endTsc - startTsc) / 3000ULL;
    analysis->TotalLatencyCycles = totalLatency;
    analysis->MaxStepLatencyCycles = maxLatency;
    analysis->VmexitCount = vmexitCount;
    analysis->AvgVmexitLatency = latencyCount ? totalLatency / latencyCount : 0;
    analysis->SpoofOperations = spoofOps;
    analysis->LatencyBudgetExceeded = budgetExceeded;
    analysis->IntegrityCheckFailed = integrityFailed;
    
    // Determine root cause
    if (budgetExceeded) {
        RtlStringCchCopyA(analysis->RootCause, 256, "Latency budget exceeded during spoofing operations");
    } else if (integrityFailed) {
        RtlStringCchCopyA(analysis->RootCause, 256, "Spoof integrity verification failed");
    } else if (analysis->FinalStatus != STATUS_SUCCESS) {
        RtlStringCchPrintfA(analysis->RootCause, 256, "Mission failed with status 0x%08X", analysis->FinalStatus);
    } else {
        RtlStringCchCopyA(analysis->RootCause, 256, "Mission completed successfully");
    }
    
    *outSize = sizeof(MISSION_ANALYSIS);
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
VOID HicTelemetrySetEnabled(BOOLEAN enabled)
{
    g_TelemetryBuffer.Enabled = enabled;
}

VOID HicTelemetrySetOverflowMode(BOOLEAN overwrite)
{
    g_TelemetryBuffer.OverflowMode = overwrite;
}

VOID HicTelemetrySetSeverityFilter(HIC_TELEMETRY_SEVERITY minSeverity)
{
    g_MinSeverity = minSeverity;
}

VOID HicTelemetryFlush(VOID)
{
    // Force flush any buffered events (no-op for ring buffer)
    // Could add persistent storage here
}

// ---------------------------------------------------------------------------
// VM-Exit Correlation Helpers
// ---------------------------------------------------------------------------
VOID HicTelemetryOnVmExit(PVCPU vcpu, ULONG exitReason, UINT64 cycles, UINT64 correlationId)
{
    UINT32 vcpuIdx = vcpu ? vcpu->CpuIndex : 0xFFFFFFFF;
    
    HIC_TELEMETRY_EVENT_TYPE type = HIC_TELEMETRY_VMEXIT_INTERCEPT;
    
    switch (exitReason) {
        case EXIT_REASON_MSR_READ:  type = HIC_TELEMETRY_VMEXIT_MSR_READ; break;
        case EXIT_REASON_MSR_WRITE: type = HIC_TELEMETRY_VMEXIT_MSR_WRITE; break;
        case EXIT_REASON_CPUID:     type = HIC_TELEMETRY_VMEXIT_CPUID; break;
        case EXIT_REASON_CR_ACCESS: type = HIC_TELEMETRY_VMEXIT_CR_ACCESS; break;
        case EXIT_REASON_EPT_VIOLATION: type = HIC_TELEMETRY_VMEXIT_EPT_VIOLATION; break;
        case EXIT_REASON_IO_INSTRUCTION: type = HIC_TELEMETRY_VMEXIT_IO; break;
    }
    
    UINT64 payload[2] = { cycles, exitReason };
    
    HicTelemetryLogEvent(type, HIC_TELEMETRY_INFO, correlationId, 0, 0, vcpuIdx, payload, sizeof(payload), "VM-Exit intercept");
}

VOID HicTelemetryOnSpoofIntercept(PVCPU vcpu, HIC_OP_STEP_TYPE stepType, UINT32 targetId, UINT64 latencyCycles, BOOLEAN success)
{
    UINT32 vcpuIdx = vcpu ? vcpu->CpuIndex : 0xFFFFFFFF;
    
    HIC_TELEMETRY_EVENT_TYPE type = success ? HIC_TELEMETRY_SPOOF_APPLIED : HIC_TELEMETRY_SPOOF_VERIFIED;
    HIC_TELEMETRY_SEVERITY severity = success ? HIC_TELEMETRY_INFO : HIC_TELEMETRY_ERROR;
    
    UINT64 payload[3] = { latencyCycles, stepType, targetId };
    
    CHAR desc[128];
    RtlStringCchPrintfA(desc, 128, "Spoof step %d target 0x%X %s (%llu cycles)", 
                        stepType, targetId, success ? "applied" : "failed", latencyCycles);
    
    HicTelemetryLogEvent(type, severity, 0, 0, 0, vcpuIdx, payload, sizeof(payload), desc);
}

// ---------------------------------------------------------------------------
// Anti-Detection Correlation Helpers
// ---------------------------------------------------------------------------
VOID HicTelemetryOnAdThresholdBreach(UINT64 correlationId, AD_STEALTH_METRIC metric, UINT64 value, UINT64 threshold)
{
    UINT64 payload[3] = { metric, value, threshold };
    
    CHAR desc[128];
    RtlStringCchPrintfA(desc, 128, "AD threshold breach: metric %d value %llu > threshold %llu", metric, value, threshold);
    
    HicTelemetryLogEvent(HIC_TELEMETRY_AD_THRESHOLD_BREACH, HIC_TELEMETRY_WARNING, 
                         correlationId, 0, 0, 0xFFFFFFFF, payload, sizeof(payload), desc);
}

VOID HicTelemetryOnAdProfileChange(UINT64 correlationId, AD_STEALTH_PROFILE oldProfile, AD_STEALTH_PROFILE newProfile)
{
    UINT64 payload[2] = { oldProfile, newProfile };
    
    CHAR desc[128];
    RtlStringCchPrintfA(desc, 128, "Anti-detection profile change: %d -> %d", oldProfile, newProfile);
    
    HicTelemetryLogEvent(HIC_TELEMETRY_AD_PROFILE_CHANGE, HIC_TELEMETRY_INFO,
                         correlationId, 0, 0, 0xFFFFFFFF, payload, sizeof(payload), desc);
}