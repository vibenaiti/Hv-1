// ============================================================================
// hv_tactical.c -- Sprint 28: Tactical Response Module Implementation
// Matches hv_abi_shared_kernel.h struct layouts EXACTLY
// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include <intrin.h>
#include "hv_tactical.h"
#include "hvcore.h"
#include "hvdef.h"

// ---------------------------------------------------------------------------
// Global State - matching shared ABI struct layouts exactly
// ---------------------------------------------------------------------------
static HV_SCANNER_STATE        g_ScannerState = {0};
static HV_FINGERPRINT_STATE    g_FingerprintState = {0};
static HV_STAGE_STATE          g_StageState = {0};
static HV_DECOY_STATE          g_DecoyState = {0};
static HV_FASTPATH_STATS       g_FastPathStats = {0};

static KDPC                    g_ScannerDpc;
static KTIMER                  g_ScannerTimer;
static BOOLEAN                 g_ScannerTimerActive = FALSE;
static LONG                    g_ScannerSequence = 0;

static HV_FASTPATH_CMD         g_FastPathQueue[HV_FASTPATH_MAX_CMDS];
static volatile LONG           g_FastPathHead = 0;
static volatile LONG           g_FastPathTail = 0;
static KSPIN_LOCK              g_FastPathLock;

// ---------------------------------------------------------------------------
// Utilities
// ---------------------------------------------------------------------------
static __forceinline UINT64 TacticalGetTimestamp(VOID)
{
    return __rdtsc();
}

static __forceinline UINT32 TacticalGetCpuIndex(VOID)
{
    PROCESSOR_NUMBER pn;
    KeGetCurrentProcessorNumberEx(&pn);
    return KeGetProcessorIndexFromNumber(&pn);
}

static __forceinline BOOLEAN FastPathQueuePush(const HV_FASTPATH_CMD* cmd)
{
    LONG head = g_FastPathHead;
    LONG next = (head + 1) % HV_FASTPATH_MAX_CMDS;
    if (next == g_FastPathTail) return FALSE; // Full
    g_FastPathQueue[head] = *cmd;
    InterlockedExchange(&g_FastPathHead, next);
    return TRUE;
}

static __forceinline BOOLEAN FastPathQueuePop(HV_FASTPATH_CMD* out)
{
    LONG tail = g_FastPathTail;
    if (tail == g_FastPathHead) return FALSE; // Empty
    *out = g_FastPathQueue[tail];
    InterlockedExchange(&g_FastPathTail, (tail + 1) % HV_FASTPATH_MAX_CMDS);
    return TRUE;
}

// ---------------------------------------------------------------------------
// Environmental Scanner -- DPC Worker (Zero-Blocking Observability)
// Matches HV_SCANNER_SNAPSHOT and HV_SCANNER_STATE exactly
// ---------------------------------------------------------------------------
static VOID ScannerCollectSnapshot(PHV_SCANNER_SNAPSHOT out)
{
    RtlZeroMemory(out, sizeof(*out));
    out->Timestamp = TacticalGetTimestamp();

    // IDT/IVT changes - compare current IDTR with baseline
    static UINT64 baseline_idtr = 0;
    UINT64 idtr;
    __sidt(&idtr);
    if (baseline_idtr == 0) baseline_idtr = idtr;
    if (idtr != baseline_idtr) out->IdtChanges = 1;

    // Cache miss rates - placeholder (would read PMC on real hardware)
    out->CacheMissRateL1 = 0;
    out->CacheMissRateL2 = 0;
    out->CacheMissRateL3 = 0;

    // System tables - snapshot key registers (IDT already done above)
    out->SystemTableChanges = 0;

    // MSR access patterns - track via MSR bitmap exits (from VCPU ExitCounts)
    out->MsrAccessCount = 0;
    for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (v) out->MsrAccessCount += v->ExitCounts[EXIT_REASON_RDMSR] + v->ExitCounts[EXIT_REASON_WRMSR];
    }

    // CPUID enumeration - track via CPUID exits
    out->CpuidEnumCount = 0;
    for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (v) out->CpuidEnumCount += v->ExitCounts[EXIT_REASON_CPUID];
    }

    // EPT violations - track via EPT violation exits
    out->EptViolationCount = 0;
    for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (v) out->EptViolationCount += v->ExitCounts[EXIT_REASON_EPT_VIOLATION];
    }

    // Interrupt rate - estimate from APIC timer + external interrupts
    out->InterruptRate = 0;

    // DMA activity - would need DMA remapping hardware support
    out->DmaOperations = 0;

    // Timer anomalies - compare TSC vs HPET/LAPIC
    out->TimerAnomalies = 0;

    // Cache timing anomalies - would use precise timing measurements
    out->CacheTimingAnomalies = 0;
}

VOID TacticalScannerDpc(PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (!g_ScannerState.Active) return;

    HV_SCANNER_SNAPSHOT snapshot;
    ScannerCollectSnapshot(&snapshot);

    // Store in circular history - matches header: History[HV_SCANNER_MAX_METRICS]
    g_ScannerState.LastSnapshot = snapshot;
    g_ScannerState.History[g_ScannerState.HistoryHead] = snapshot;
    g_ScannerState.HistoryHead = (g_ScannerState.HistoryHead + 1) % HV_SCANNER_MAX_METRICS;
    if (g_ScannerState.HistoryCount < HV_SCANNER_MAX_METRICS)
        g_ScannerState.HistoryCount++;
    g_ScannerState.TotalScans++;

    // Evaluate fingerprints against this snapshot
    TacticalFingerprintEvaluate(&snapshot);

    // Re-arm timer if configured
    if (g_ScannerState.IntervalMs > 0 && g_ScannerTimerActive) {
        LARGE_INTEGER due;
        due.QuadPart = -((LONGLONG)g_ScannerState.IntervalMs * 10000); // 100ns units
        KeSetTimer(&g_ScannerTimer, due, &g_ScannerDpc);
    }
}

// ---------------------------------------------------------------------------
// Threat Fingerprint Database - matching header struct layouts
// Matches HV_THREAT_FINGERPRINT, HV_FINGERPRINT_MATCH, HV_FINGERPRINT_STATE exactly
// ---------------------------------------------------------------------------
static VOID FingerprintInitDefault(VOID)
{
    // Default fingerprint: Memory scan pattern
    HV_THREAT_FINGERPRINT fp = {0};
    fp.Magic = HV_TACTICAL_MAGIC;
    fp.Version = HV_TACTICAL_VERSION;
    fp.Type = HV_FINGERPRINT_TYPE_MEMORY_SCAN;
    fp.Enabled = TRUE;
    RtlStringCbCopyA(fp.Name, sizeof(fp.Name), "MemoryScanSequential");
    RtlStringCbCopyA(fp.Description, sizeof(fp.Description), "Sequential memory access pattern with high EPT violations");
    fp.PatternSize = 1;
    fp.Pattern[0] = 100;
    fp.MinConfidence = 30;
    fp.MinOccurrences = 3;
    fp.WindowMs = 1000;
    fp.RecommendedActions = HV_FP_ACTION_DECOY_MEMORY | HV_FP_ACTION_WARMING;
    fp.Severity = 5;
    g_FingerprintState.Patterns[g_FingerprintState.PatternCount++] = fp;

    // Default fingerprint: Syscall timing anomaly
    fp.Type = HV_FINGERPRINT_TYPE_SYSCALL_TIMING;
    RtlStringCbCopyA(fp.Name, sizeof(fp.Name), "SyscallTimingAnomaly");
    RtlStringCbCopyA(fp.Description, sizeof(fp.Description), "Anomalous syscall timing patterns");
    fp.Pattern[0] = 50;
    fp.MinConfidence = 40;
    fp.MinOccurrences = 2;
    fp.WindowMs = 500;
    fp.RecommendedActions = HV_FP_ACTION_DECOY_TIMING | HV_FP_ACTION_ARMED;
    fp.Severity = 4;
    g_FingerprintState.Patterns[g_FingerprintState.PatternCount++] = fp;

    // Default fingerprint: CPUID/MSR enumeration
    fp.Type = HV_FINGERPRINT_TYPE_CPUID_ENUM;
    RtlStringCbCopyA(fp.Name, sizeof(fp.Name), "CpuidMsrEnumeration");
    RtlStringCbCopyA(fp.Description, sizeof(fp.Description), "Excessive CPUID and MSR enumeration");
    fp.Pattern[0] = 2;
    fp.MinConfidence = 30;
    fp.MinOccurrences = 5;
    fp.WindowMs = 2000;
    fp.RecommendedActions = HV_FP_ACTION_DECOY_MEMORY | HV_FP_ACTION_DECOY_NETWORK | HV_FP_ACTION_ARMED;
    fp.Severity = 3;
    g_FingerprintState.Patterns[g_FingerprintState.PatternCount++] = fp;

    // Default fingerprint: EPT violation pattern
    fp.Type = HV_FINGERPRINT_TYPE_EPT_VIOLATION;
    RtlStringCbCopyA(fp.Name, sizeof(fp.Name), "EptViolationPattern");
    RtlStringCbCopyA(fp.Description, sizeof(fp.Description), "Suspicious EPT violation patterns");
    fp.Pattern[0] = 50;
    fp.MinConfidence = 45;
    fp.MinOccurrences = 3;
    fp.WindowMs = 1000;
    fp.RecommendedActions = HV_FP_ACTION_DECOY_MEMORY | HV_FP_ACTION_DECOY_CPU | HV_FP_ACTION_ACTIVE;
    fp.Severity = 5;
    g_FingerprintState.Patterns[g_FingerprintState.PatternCount++] = fp;

    // Default fingerprint: Cache timing side-channel
    fp.Type = HV_FINGERPRINT_TYPE_CACHE_PATTERN;
    RtlStringCbCopyA(fp.Name, sizeof(fp.Name), "CacheTimingSideChannel");
    RtlStringCbCopyA(fp.Description, sizeof(fp.Description), "Cache timing side-channel attack pattern");
    fp.Pattern[0] = 10;
    fp.MinConfidence = 35;
    fp.MinOccurrences = 2;
    fp.WindowMs = 500;
    fp.RecommendedActions = HV_FP_ACTION_DECOY_TIMING | HV_FP_ACTION_DECOY_CPU | HV_FP_ACTION_LOCKDOWN;
    fp.Severity = 4;
    g_FingerprintState.Patterns[g_FingerprintState.PatternCount++] = fp;
}

static UINT32 FingerprintMatchPattern(const HV_THREAT_FINGERPRINT* fp, const HV_SCANNER_SNAPSHOT* snapshot, const HV_SCANNER_SNAPSHOT* history, UINT32 historyCount)
{
    UNREFERENCED_PARAMETER(history);
    UNREFERENCED_PARAMETER(historyCount);

    UINT32 matches = 0;
    UINT32 threshold = fp->PatternSize > 0 ? fp->Pattern[0] : 0;

    switch (fp->Type) {
        case HV_FINGERPRINT_TYPE_MEMORY_SCAN:  // Covers both SEQ and RAND
            if (snapshot->EptViolationCount > threshold) matches++;
            break;
        case HV_FINGERPRINT_TYPE_SYSCALL_TIMING:
            if (snapshot->CacheTimingAnomalies > threshold) matches++;
            break;
        case HV_FINGERPRINT_TYPE_CPUID_ENUM:
        case HV_FINGERPRINT_TYPE_MSR_ENUM:
            if ((snapshot->CpuidEnumCount + snapshot->MsrAccessCount) > threshold) matches++;
            break;
        case HV_FINGERPRINT_TYPE_EPT_VIOLATION:
            if (snapshot->EptViolationCount > threshold) matches++;
            break;
        case HV_FINGERPRINT_TYPE_CACHE_PATTERN:
            if (snapshot->CacheTimingAnomalies > threshold) matches++;
            break;
        default:
            break;
    }

    return matches;
}

VOID TacticalFingerprintEvaluate(const HV_SCANNER_SNAPSHOT* snapshot)
{
    if (!snapshot || g_FingerprintState.PatternCount == 0) return;

    UINT32 totalConfidence = 0;
    UINT32 matchedCount = 0;

    for (UINT32 i = 0; i < g_FingerprintState.PatternCount; i++) {
        HV_THREAT_FINGERPRINT* fp = &g_FingerprintState.Patterns[i];
        if (!fp->Enabled) continue;

        UINT32 matches = FingerprintMatchPattern(fp, snapshot, g_ScannerState.History, g_ScannerState.HistoryCount);

        if (matches >= fp->MinOccurrences) {
            UINT32 confidence = (matches * 100) / (fp->MinOccurrences * 2);
            if (confidence > 100) confidence = 100;

            if (confidence >= fp->MinConfidence) {
                HV_FINGERPRINT_MATCH match = {0};
                match.Timestamp = TacticalGetTimestamp();
                match.FingerprintIndex = i;
                match.Confidence = confidence;
                match.Occurrences = matches;
                match.WindowStart = snapshot->Timestamp - (ULONGLONG)fp->WindowMs * 10000;
                match.WindowEnd = snapshot->Timestamp;
                match.TriggeredActions = fp->RecommendedActions;

                // Matches header: RecentMatches[32] with MatchesHead
                g_FingerprintState.RecentMatches[g_FingerprintState.MatchesHead] = match;
                g_FingerprintState.MatchesHead = (g_FingerprintState.MatchesHead + 1) % 32;
                if (g_FingerprintState.MatchCount < 32) g_FingerprintState.MatchCount++;

                totalConfidence += confidence;
                matchedCount++;
            }
        }
    }

    if (g_StageState.AutoTransitionEnabled) {
        TacticalStageEvaluate((totalConfidence > 100) ? 100 : totalConfidence, matchedCount * 20);
    }
}

// ---------------------------------------------------------------------------
// Defense Stage State Machine - matching header HV_STAGE_STATE layout
// ---------------------------------------------------------------------------
#define HV_STAGE_MAX 6  // DORMANT, WARMING, ARMED, ACTIVE, LOCKDOWN, RECOVERY

static BOOLEAN StageCanTransition(UINT32 from, UINT32 to)
{
    if (from == HV_STAGE_DORMANT && to == HV_STAGE_WARMING) return TRUE;
    if (from == HV_STAGE_WARMING && to == HV_STAGE_ARMED) return TRUE;
    if (from == HV_STAGE_ARMED && to == HV_STAGE_ACTIVE) return TRUE;
    if (from == HV_STAGE_ACTIVE && to == HV_STAGE_LOCKDOWN) return TRUE;
    if (from == HV_STAGE_LOCKDOWN && to == HV_STAGE_RECOVERY) return TRUE;
    if (from == HV_STAGE_RECOVERY && to == HV_STAGE_DORMANT) return TRUE;
    if (to == HV_STAGE_LOCKDOWN) return TRUE; // Emergency lockdown from any state
    if (from == HV_STAGE_LOCKDOWN && to == HV_STAGE_RECOVERY) return TRUE;
    return FALSE;
}

static VOID StageTransition(UINT32 newStage, UINT32 trigger)
{
    if (newStage >= HV_STAGE_MAX) return;
    if (newStage == g_StageState.CurrentStage) return;

    UINT64 now = TacticalGetTimestamp();
    UINT64 timeInStage = now - g_StageState.StageEnterTime;
    g_StageState.TimeInStageMs[g_StageState.CurrentStage] += timeInStage / 10000;

    g_StageState.PreviousStage = g_StageState.CurrentStage;
    g_StageState.CurrentStage = newStage;
    g_StageState.StageEnterTime = now;
    g_StageState.LastTransitionTime = now;
    g_StageState.TransitionCount++;
    g_StageState.TransitionTrigger[newStage] = trigger;
}

VOID TacticalStageEvaluate(UINT32 threatConfidence, UINT32 dangerLevel)
{
    if (!g_StageState.AutoTransitionEnabled) return;

    UINT64 now = TacticalGetTimestamp();
    UINT64 timeInStageMs = (now - g_StageState.StageEnterTime) / 10000;

    // Check minimum time in current stage (hysteresis)
    UINT32 minTimeMs = 0;
    switch (g_StageState.CurrentStage) {
        case HV_STAGE_DORMANT: minTimeMs = 0; break;
        case HV_STAGE_WARMING: minTimeMs = g_StageState.Config.MinTimeWarmingMs; break;
        case HV_STAGE_ARMED: minTimeMs = g_StageState.Config.MinTimeArmedMs; break;
        case HV_STAGE_ACTIVE: minTimeMs = g_StageState.Config.MinTimeActiveMs; break;
        case HV_STAGE_LOCKDOWN: minTimeMs = g_StageState.Config.MinTimeLockdownMs; break;
        case HV_STAGE_RECOVERY: minTimeMs = g_StageState.Config.MinTimeRecoveryMs; break;
    }

    if (timeInStageMs < minTimeMs) return;

    // Auto-transition logic based on threat confidence and danger
    switch (g_StageState.CurrentStage) {
        case HV_STAGE_DORMANT:
            if (threatConfidence >= g_StageState.Config.WarmingThreshold) {
                StageTransition(HV_STAGE_WARMING, 1);
                HV_DECOY_CONFIG warmConfig = {0};
                warmConfig.Magic = HV_TACTICAL_MAGIC;
                warmConfig.Version = HV_TACTICAL_VERSION;
                warmConfig.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_TIMING;
                warmConfig.Intensity = 30;
                warmConfig.DurationMs = 0;
                warmConfig.GeographicSpread = 1;
                TacticalDecoyDeploy(&warmConfig);
            }
            break;

        case HV_STAGE_WARMING:
            if (threatConfidence >= g_StageState.Config.ArmedThreshold) {
                StageTransition(HV_STAGE_ARMED, 2);
                HV_DECOY_CONFIG armedConfig = {0};
                armedConfig.Magic = HV_TACTICAL_MAGIC;
                armedConfig.Version = HV_TACTICAL_VERSION;
                armedConfig.ChannelMask = HV_DECOY_CHANNEL_ALL;
                armedConfig.Intensity = 70;
                armedConfig.DurationMs = 0;
                armedConfig.GeographicSpread = 2;
                TacticalDecoyDeploy(&armedConfig);
            } else if (threatConfidence < (g_StageState.Config.WarmingThreshold > g_StageState.Config.HysteresisPercent ? 
                     g_StageState.Config.WarmingThreshold - g_StageState.Config.HysteresisPercent : 0)) {
                StageTransition(HV_STAGE_DORMANT, 3);
            }
            break;

        case HV_STAGE_ARMED:
            if (threatConfidence >= g_StageState.Config.ActiveThreshold) {
                StageTransition(HV_STAGE_ACTIVE, 4);
                HV_FASTPATH_CMD cmd = {0};
                cmd.Magic = HV_FASTPATH_CMD_MAGIC;
                cmd.Version = HV_TACTICAL_VERSION;
                cmd.Priority = HV_CMD_PRIORITY_EMERGENCY;
                cmd.Action = HV_FASTPATH_ACTION_MUTATE_NOW;
                cmd.Timestamp = now;
                cmd.SequenceNumber = InterlockedIncrement(&g_ScannerSequence);
                TacticalFastPathSubmit(&cmd);
            } else if (threatConfidence < (g_StageState.Config.ArmedThreshold > g_StageState.Config.HysteresisPercent ? 
                     g_StageState.Config.ArmedThreshold - g_StageState.Config.HysteresisPercent : 0)) {
                StageTransition(HV_STAGE_WARMING, 5);
            }
            break;

        case HV_STAGE_ACTIVE:
            if (threatConfidence >= g_StageState.Config.LockdownThreshold) {
                StageTransition(HV_STAGE_LOCKDOWN, 6);
                HV_FASTPATH_CMD cmd = {0};
                cmd.Magic = HV_FASTPATH_CMD_MAGIC;
                cmd.Version = HV_TACTICAL_VERSION;
                cmd.Priority = HV_CMD_PRIORITY_EMERGENCY;
                cmd.Action = HV_FASTPATH_ACTION_ENTER_LOCKDOWN;
                cmd.Timestamp = now;
                cmd.SequenceNumber = InterlockedIncrement(&g_ScannerSequence);
                TacticalFastPathSubmit(&cmd);
            } else if (dangerLevel < (g_StageState.Config.ActiveThreshold > g_StageState.Config.HysteresisPercent ? 
                     g_StageState.Config.ActiveThreshold - g_StageState.Config.HysteresisPercent : 0)) {
                StageTransition(HV_STAGE_ARMED, 7);
            }
            break;

        case HV_STAGE_LOCKDOWN:
            if (dangerLevel <= g_StageState.Config.RecoveryThreshold) {
                StageTransition(HV_STAGE_RECOVERY, 8);
            }
            break;

        case HV_STAGE_RECOVERY:
            if (dangerLevel == 0 && threatConfidence < g_StageState.Config.WarmingThreshold) {
                StageTransition(HV_STAGE_DORMANT, 9);
            }
            break;
    }
}

// ---------------------------------------------------------------------------
// Adaptive Decoy Deployment - matching header HV_DECOY_STATE layout
// Matches HV_ACTIVE_DECOY (in HV_DECOY_STATE.ActiveDecoys[]) exactly
// ---------------------------------------------------------------------------
NTSTATUS TacticalDecoyDeploy(const HV_DECOY_CONFIG* config)
{
    if (!config || config->Magic != HV_TACTICAL_MAGIC || config->Version != HV_TACTICAL_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (g_DecoyState.ActiveCount >= HV_DECOY_MAX_ACTIVE) return STATUS_BUFFER_TOO_SMALL;

    UINT32 deployed = 0;
    UINT64 now = TacticalGetTimestamp();

    // Deploy decoys matching header HV_ACTIVE_DECOY layout exactly
    if (config->ChannelMask & HV_DECOY_CHANNEL_MEMORY) {
        for (UINT32 i = 0; i < HV_DECOY_MAX_ACTIVE && deployed < HV_DECOY_MAX_ACTIVE; i++) {
            if (g_DecoyState.ActiveDecoys[i].Active == FALSE) {
                g_DecoyState.ActiveDecoys[i].Magic = HV_TACTICAL_MAGIC;
                g_DecoyState.ActiveDecoys[i].Version = HV_TACTICAL_VERSION;
                g_DecoyState.ActiveDecoys[i].Id = (UINT32)(g_DecoyState.TotalDeployed + deployed);
                g_DecoyState.ActiveDecoys[i].ChannelMask = HV_DECOY_CHANNEL_MEMORY;
                g_DecoyState.ActiveDecoys[i].Intensity = config->Intensity;
                g_DecoyState.ActiveDecoys[i].StartTime = now;
                g_DecoyState.ActiveDecoys[i].DurationMs = config->DurationMs;
                g_DecoyState.ActiveDecoys[i].Active = TRUE;
                deployed++;
                g_DecoyState.ActiveCount++;
            }
        }
    }

    if (config->ChannelMask & HV_DECOY_CHANNEL_TIMING) {
        for (UINT32 i = 0; i < HV_DECOY_MAX_ACTIVE && deployed < HV_DECOY_MAX_ACTIVE; i++) {
            if (g_DecoyState.ActiveDecoys[i].Active == FALSE) {
                g_DecoyState.ActiveDecoys[i].Magic = HV_TACTICAL_MAGIC;
                g_DecoyState.ActiveDecoys[i].Version = HV_TACTICAL_VERSION;
                g_DecoyState.ActiveDecoys[i].Id = (UINT32)(g_DecoyState.TotalDeployed + deployed);
                g_DecoyState.ActiveDecoys[i].ChannelMask = HV_DECOY_CHANNEL_TIMING;
                g_DecoyState.ActiveDecoys[i].Intensity = config->Intensity;
                g_DecoyState.ActiveDecoys[i].StartTime = now;
                g_DecoyState.ActiveDecoys[i].DurationMs = config->DurationMs;
                g_DecoyState.ActiveDecoys[i].Active = TRUE;
                deployed++;
                g_DecoyState.ActiveCount++;
            }
        }
    }

    if (config->ChannelMask & HV_DECOY_CHANNEL_NETWORK) {
        for (UINT32 i = 0; i < HV_DECOY_MAX_ACTIVE && deployed < HV_DECOY_MAX_ACTIVE; i++) {
            if (g_DecoyState.ActiveDecoys[i].Active == FALSE) {
                g_DecoyState.ActiveDecoys[i].Magic = HV_TACTICAL_MAGIC;
                g_DecoyState.ActiveDecoys[i].Version = HV_TACTICAL_VERSION;
                g_DecoyState.ActiveDecoys[i].Id = (UINT32)(g_DecoyState.TotalDeployed + deployed);
                g_DecoyState.ActiveDecoys[i].ChannelMask = HV_DECOY_CHANNEL_NETWORK;
                g_DecoyState.ActiveDecoys[i].Intensity = config->Intensity;
                g_DecoyState.ActiveDecoys[i].StartTime = now;
                g_DecoyState.ActiveDecoys[i].DurationMs = config->DurationMs;
                g_DecoyState.ActiveDecoys[i].Active = TRUE;
                deployed++;
                g_DecoyState.ActiveCount++;
            }
        }
    }

    if (config->ChannelMask & HV_DECOY_CHANNEL_CPU) {
        for (UINT32 i = 0; i < HV_DECOY_MAX_ACTIVE && deployed < HV_DECOY_MAX_ACTIVE; i++) {
            if (g_DecoyState.ActiveDecoys[i].Active == FALSE) {
                g_DecoyState.ActiveDecoys[i].Magic = HV_TACTICAL_MAGIC;
                g_DecoyState.ActiveDecoys[i].Version = HV_TACTICAL_VERSION;
                g_DecoyState.ActiveDecoys[i].Id = (UINT32)(g_DecoyState.TotalDeployed + deployed);
                g_DecoyState.ActiveDecoys[i].ChannelMask = HV_DECOY_CHANNEL_CPU;
                g_DecoyState.ActiveDecoys[i].Intensity = config->Intensity;
                g_DecoyState.ActiveDecoys[i].StartTime = now;
                g_DecoyState.ActiveDecoys[i].DurationMs = config->DurationMs;
                g_DecoyState.ActiveDecoys[i].Active = TRUE;
                deployed++;
                g_DecoyState.ActiveCount++;
            }
        }
    }

    g_DecoyState.TotalDeployed += deployed;
    return STATUS_SUCCESS;
}

VOID TacticalDecoyOrchestrator(UINT32 threatPattern, UINT32 dangerLevel)
{
    if (dangerLevel < 20) return;

    HV_DECOY_CONFIG config = {0};
    config.Magic = HV_TACTICAL_MAGIC;
    config.Version = HV_TACTICAL_VERSION;

    switch (threatPattern) {
        case HV_FINGERPRINT_TYPE_MEMORY_SCAN:
            config.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_TIMING;
            config.Intensity = 50 + (dangerLevel * 50 / 10);
            config.GeographicSpread = 2;
            break;
        case HV_FINGERPRINT_TYPE_SYSCALL_TIMING:
        case HV_FINGERPRINT_TYPE_CACHE_PATTERN:
            config.ChannelMask = HV_DECOY_CHANNEL_TIMING | HV_DECOY_CHANNEL_CPU;
            config.Intensity = 40 + (dangerLevel * 60 / 10);
            config.GeographicSpread = 1;
            break;
        case HV_FINGERPRINT_TYPE_CPUID_ENUM:
        case HV_FINGERPRINT_TYPE_MSR_ENUM:
            config.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_NETWORK;
            config.Intensity = 60;
            config.GeographicSpread = 2;
            break;
        case HV_FINGERPRINT_TYPE_EPT_VIOLATION:
            config.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_CPU;
            config.Intensity = 70;
            config.GeographicSpread = 2;
            break;
        default:
            config.ChannelMask = HV_DECOY_CHANNEL_ALL;
            config.Intensity = 50;
            config.GeographicSpread = 1;
            break;
    }

    config.DurationMs = 60000;
    TacticalDecoyDeploy(&config);
}

// ---------------------------------------------------------------------------
// Fast-Path Command Processing - matching header HV_FASTPATH_CMD layout
// ---------------------------------------------------------------------------
NTSTATUS TacticalFastPathSubmit(const HV_FASTPATH_CMD* cmd)
{
    if (!cmd || cmd->Magic != HV_FASTPATH_CMD_MAGIC || cmd->Priority > HV_CMD_PRIORITY_DIAGNOSTIC)
        return STATUS_INVALID_PARAMETER;
    if (cmd->PayloadSize > 256) return STATUS_BUFFER_TOO_SMALL;

    if (!FastPathQueuePush(cmd)) {
        InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.DroppedCommands);
        return STATUS_BUFFER_OVERFLOW;
    }

    InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.TotalCommands);
    switch (cmd->Priority) {
        case HV_CMD_PRIORITY_EMERGENCY: InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.EmergencyCommands); break;
        case HV_CMD_PRIORITY_TACTICAL: InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.TacticalCommands); break;
        case HV_CMD_PRIORITY_OPERATIONAL: InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.OperationalCommands); break;
        case HV_CMD_PRIORITY_DIAGNOSTIC: InterlockedIncrement64((volatile LONG64*)&g_FastPathStats.DiagnosticCommands); break;
    }

    return STATUS_SUCCESS;
}

VOID TacticalFastPathGetStats(PHV_FASTPATH_STATS out)
{
    if (!out) return;
    *out = g_FastPathStats;
    out->QueueDepth = (g_FastPathHead - g_FastPathTail + HV_FASTPATH_MAX_CMDS) % HV_FASTPATH_MAX_CMDS;
    if (out->QueueDepth > out->QueuePeak) out->QueuePeak = out->QueueDepth;
}

VOID TacticalFastPathProcess(VOID)
{
    HV_FASTPATH_CMD cmd;
    UINT32 processed = 0;

    while (processed < 16 && FastPathQueuePop(&cmd)) {
        UINT64 start = TacticalGetTimestamp();

        switch (cmd.Action) {
            case HV_FASTPATH_ACTION_MUTATE_NOW:
                // Trigger polymorphic engine mutation
                break;
            case HV_FASTPATH_ACTION_DEPLOY_DECOYS:
                break;
            case HV_FASTPATH_ACTION_ROTATE_IDENTITY:
                break;
            case HV_FASTPATH_ACTION_ENTER_LOCKDOWN:
                break;
            case HV_FASTPATH_ACTION_EMERGENCY_EJECT:
                break;
            case HV_FASTPATH_ACTION_CUSTOM:
                break;
        }

        UINT64 latency = TacticalGetTimestamp() - start;
        if (latency > g_FastPathStats.MaxLatencyUs[cmd.Priority]) {
            g_FastPathStats.MaxLatencyUs[cmd.Priority] = latency;
        }

        processed++;
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------


// ---------------------------------------------------------------------------
// Emergency Anomaly Injection (Debug/Brute Force)
// ---------------------------------------------------------------------------
NTSTATUS TacticalInjectAnomaly(UINT32 anomalyType, UINT64 value)
{
    switch (anomalyType) {
        case 0: // EPT Violation injection
            for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
                PVCPU v = g_Hv.Vcpus[i];
                if (v) {
                    // Inject EPT violation counts directly
                    v->ExitCounts[EXIT_REASON_EPT_VIOLATION] += (ULONG)value;
                }
            }
            break;
            
        case 1: // MSR Access injection
            for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
                PVCPU v = g_Hv.Vcpus[i];
                if (v) {
                    v->ExitCounts[EXIT_REASON_RDMSR] += (ULONG)(value / 2);
                    v->ExitCounts[EXIT_REASON_WRMSR] += (ULONG)(value / 2);
                }
            }
            break;
            
        case 2: // CPUID Enum injection
            for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
                PVCPU v = g_Hv.Vcpus[i];
                if (v) {
                    v->ExitCounts[EXIT_REASON_CPUID] += (ULONG)value;
                }
            }
            break;
            
        case 3: // MSR Access injection
            for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
                PVCPU v = g_Hv.Vcpus[i];
                if (v) {
                    v->ExitCounts[EXIT_REASON_RDMSR] += (ULONG)value;
                    v->ExitCounts[EXIT_REASON_WRMSR] += (ULONG)value;
                }
            }
            break;
            
        case 4: // CPUID Enum injection
            for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
                PVCPU v = g_Hv.Vcpus[i];
                if (v) {
                    v->ExitCounts[EXIT_REASON_CPUID] += (ULONG)value;
                }
            }
            break;
            
        case 5: // Force high threat confidence directly
            // Force a fingerprint match by directly manipulating fingerprint state
            if (g_FingerprintState.PatternCount > 0) {
                HV_THREAT_FINGERPRINT* fp = &g_FingerprintState.Patterns[0];
                HV_FINGERPRINT_MATCH match = {0};
                match.Timestamp = TacticalGetTimestamp();
                match.FingerprintIndex = 0;
                match.Confidence = 90;
                match.Occurrences = 5;
                match.WindowStart = TacticalGetTimestamp() - 10000000;
                match.WindowEnd = TacticalGetTimestamp();
                match.TriggeredActions = fp->RecommendedActions;
                
                g_FingerprintState.RecentMatches[g_FingerprintState.MatchesHead] = match;
                g_FingerprintState.MatchesHead = (g_FingerprintState.MatchesHead + 1) % 32;
                if (g_FingerprintState.MatchCount < 32) g_FingerprintState.MatchCount++;
                g_FingerprintState.LastThreatConfidence = 90;
                g_FingerprintState.MatchedCount++;
            }
            break;
            
        default:
            return STATUS_INVALID_PARAMETER;
    }
    
    // Force immediate fingerprint evaluation and stage evaluation
    HV_SCANNER_SNAPSHOT snapshot;
    ScannerCollectSnapshot(&snapshot);
    TacticalFingerprintEvaluate(&snapshot);
    
    return STATUS_SUCCESS;
}

NTSTATUS TacticalGlobalInit(VOID)
{
    RtlZeroMemory(&g_ScannerState, sizeof(g_ScannerState));
    RtlZeroMemory(&g_FingerprintState, sizeof(g_FingerprintState));
    RtlZeroMemory(&g_StageState, sizeof(g_StageState));
    RtlZeroMemory(&g_DecoyState, sizeof(g_DecoyState));
    RtlZeroMemory(&g_FastPathStats, sizeof(g_FastPathStats));
    RtlZeroMemory(g_FastPathQueue, sizeof(g_FastPathQueue));

    g_ScannerState.Magic = HV_TACTICAL_MAGIC;
    g_ScannerState.Version = HV_TACTICAL_VERSION;
    g_ScannerState.Active = FALSE;
    g_ScannerState.IntervalMs = HV_SCANNER_DEFAULT_INTERVAL_MS;
    g_ScannerState.MetricsMask = HV_SCAN_METRIC_ALL;
    g_ScannerState.SampleWindowSize = 10;
    g_ScannerState.TotalScans = 0;
    g_ScannerState.DroppedScans = 0;
    g_ScannerState.HistoryHead = 0;
    g_ScannerState.HistoryCount = 0;

    g_FingerprintState.Magic = HV_TACTICAL_MAGIC;
    g_FingerprintState.Version = HV_TACTICAL_VERSION;
    g_FingerprintState.PatternCount = 0;
    g_FingerprintState.MatchCount = 0;
    g_FingerprintState.MatchesHead = 0;
    FingerprintInitDefault();

    g_StageState.Magic = HV_TACTICAL_MAGIC;
    g_StageState.Version = HV_TACTICAL_VERSION;
    g_StageState.CurrentStage = HV_STAGE_DORMANT;
    g_StageState.PreviousStage = HV_STAGE_DORMANT;
    g_StageState.StageEnterTime = TacticalGetTimestamp();
    g_StageState.LastTransitionTime = g_StageState.StageEnterTime;
    g_StageState.TransitionCount = 0;
    g_StageState.AutoTransitionEnabled = FALSE;
    g_StageState.Config.Magic = HV_TACTICAL_MAGIC;
    g_StageState.Config.Version = HV_TACTICAL_VERSION;
    g_StageState.Config.WarmingThreshold = 30;
    g_StageState.Config.ArmedThreshold = 50;
    g_StageState.Config.ActiveThreshold = 70;
    g_StageState.Config.LockdownThreshold = 85;
    g_StageState.Config.RecoveryThreshold = 10;
    g_StageState.Config.HysteresisPercent = 10;
    g_StageState.Config.MinTimeWarmingMs = 1000;
    g_StageState.Config.MinTimeArmedMs = 500;
    g_StageState.Config.MinTimeActiveMs = 2000;
    g_StageState.Config.MinTimeLockdownMs = 5000;
    g_StageState.Config.MinTimeRecoveryMs = 10000;
    g_StageState.Config.TargetArmedToActiveUs = 50;
    for (int i = 0; i < 6; i++) {
        g_StageState.TimeInStageMs[i] = 0;
        g_StageState.TransitionTrigger[i] = 0;
    }

    g_DecoyState.Magic = HV_TACTICAL_MAGIC;
    g_DecoyState.Version = HV_TACTICAL_VERSION;
    g_DecoyState.ActiveCount = 0;
    g_DecoyState.TotalDeployed = 0;
    g_DecoyState.TemplateCount = 0;
    g_DecoyState.Initialized = TRUE;
    for (int i = 0; i < HV_DECOY_MAX_ACTIVE; i++) {
        RtlZeroMemory(&g_DecoyState.ActiveDecoys[i], sizeof(HV_ACTIVE_DECOY));
    }

    g_FastPathStats.Magic = HV_FASTPATH_CMD_MAGIC;
    g_FastPathStats.Version = HV_TACTICAL_VERSION;

    KeInitializeSpinLock(&g_FastPathLock);

    return STATUS_SUCCESS;
}

VOID TacticalGlobalCleanup(VOID)
{
    if (g_ScannerTimerActive) {
        KeCancelTimer(&g_ScannerTimer);
        g_ScannerTimerActive = FALSE;
    }
    g_ScannerState.Active = FALSE;

    // Expire all decoys - matching header HV_ACTIVE_DECOY layout
    for (UINT32 i = 0; i < HV_DECOY_MAX_ACTIVE; i++) {
        if (g_DecoyState.ActiveDecoys[i].Active) {
            g_DecoyState.ActiveDecoys[i].DurationMs = 0;
            g_DecoyState.ActiveDecoys[i].Active = FALSE;
            g_DecoyState.ActiveCount--;
        }
    }

    g_FastPathHead = 0;
    g_FastPathTail = 0;
}

NTSTATUS TacticalVcpuInit(PVCPU vcpu)
{
    UNREFERENCED_PARAMETER(vcpu);
    return STATUS_SUCCESS;
}

VOID TacticalVcpuCleanup(PVCPU vcpu)
{
    UNREFERENCED_PARAMETER(vcpu);
}

// Scanner
NTSTATUS TacticalScannerConfigure(const HV_SCANNER_CONFIG* config)
{
    if (!config || config->Magic != HV_TACTICAL_MAGIC || config->Version != HV_TACTICAL_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (config->IntervalMs < 10 || config->IntervalMs > 10000) return STATUS_INVALID_PARAMETER;

    g_ScannerState.IntervalMs = config->IntervalMs;
    g_ScannerState.MetricsMask = config->MetricsMask;
    g_ScannerState.SampleWindowSize = config->SampleWindowSize;
    return STATUS_SUCCESS;
}

VOID TacticalScannerGetState(PHV_SCANNER_STATE out)
{
    if (out) *out = g_ScannerState;
}

VOID TacticalScannerStart(VOID)
{
    if (g_ScannerState.IntervalMs == 0) return;
    if (!g_ScannerTimerActive) {
        KeInitializeDpc(&g_ScannerDpc, TacticalScannerDpc, NULL);
        KeInitializeTimer(&g_ScannerTimer);
        g_ScannerTimerActive = TRUE;
    }
    g_ScannerState.Active = TRUE;
    LARGE_INTEGER due;
    due.QuadPart = -((LONGLONG)g_ScannerState.IntervalMs * 10000);
    KeSetTimer(&g_ScannerTimer, due, &g_ScannerDpc);
}

VOID TacticalScannerStop(VOID)
{
    g_ScannerState.Active = FALSE;
    if (g_ScannerTimerActive) {
        KeCancelTimer(&g_ScannerTimer);
        g_ScannerTimerActive = FALSE;
    }
}

// Fingerprints
NTSTATUS TacticalFingerprintAdd(const HV_THREAT_FINGERPRINT* fp)
{
    if (!fp || fp->Magic != HV_TACTICAL_MAGIC || fp->Version != HV_TACTICAL_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (g_FingerprintState.PatternCount >= HV_FINGERPRINT_MAX_PATTERNS)
        return STATUS_BUFFER_OVERFLOW;

    g_FingerprintState.Patterns[g_FingerprintState.PatternCount] = *fp;
    g_FingerprintState.PatternCount++;
    return STATUS_SUCCESS;
}

NTSTATUS TacticalFingerprintRemove(UINT32 index)
{
    if (index >= g_FingerprintState.PatternCount)
        return STATUS_INVALID_PARAMETER;

    for (UINT32 i = index; i < g_FingerprintState.PatternCount - 1; i++) {
        g_FingerprintState.Patterns[i] = g_FingerprintState.Patterns[i + 1];
    }
    g_FingerprintState.PatternCount--;
    return STATUS_SUCCESS;
}

VOID TacticalFingerprintClear(VOID)
{
    g_FingerprintState.PatternCount = 0;
    g_FingerprintState.MatchCount = 0;
    g_FingerprintState.MatchesHead = 0;
}

VOID TacticalFingerprintGetState(PHV_FINGERPRINT_STATE out)
{
    if (out) *out = g_FingerprintState;
}

// Stages
NTSTATUS TacticalStageConfigure(const HV_STAGE_TRANSITION_CONFIG* config)
{
    if (!config || config->Magic != HV_TACTICAL_MAGIC || config->Version != HV_TACTICAL_VERSION)
        return STATUS_INVALID_PARAMETER;

    g_StageState.Config = *config;
    g_StageState.Config.Magic = HV_TACTICAL_MAGIC;
    g_StageState.Config.Version = HV_TACTICAL_VERSION;
    g_StageState.AutoTransitionEnabled = TRUE;
    return STATUS_SUCCESS;
}

VOID TacticalStageGetState(PHV_STAGE_STATE out)
{
    if (out) *out = g_StageState;
}

NTSTATUS TacticalStageForceTransition(UINT32 targetStage)
{
    if (targetStage >= HV_STAGE_MAX) return STATUS_INVALID_PARAMETER;
    if (!StageCanTransition(g_StageState.CurrentStage, targetStage))
        return STATUS_INVALID_DEVICE_STATE;

    StageTransition(targetStage, 0xFFFF);
    return STATUS_SUCCESS;
}

// Decoys
VOID TacticalDecoyGetState(PHV_DECOY_STATE out)
{
    if (out) *out = g_DecoyState;
}

// Consolidated
VOID TacticalGetFullState(PHV_TACTICAL_STATE out)
{
    if (!out) return;
    RtlZeroMemory(out, sizeof(*out));
    out->Magic = HV_TACTICAL_MAGIC;
    out->Version = HV_TACTICAL_VERSION;
    TacticalScannerGetState(&out->Scanner);
    TacticalFingerprintGetState(&out->Fingerprints);
    TacticalStageGetState(&out->Stage);
    TacticalDecoyGetState(&out->Decoys);
    TacticalFastPathGetStats(&out->FastPath);
}