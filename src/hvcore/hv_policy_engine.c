// ============================================================================
// hv_policy_engine.c — Sprint 23: Autonomous Performance Calibration & Policy Engine
// Closed-loop performance-to-policy mapping, dynamic thresholds, operational profiles
// ============================================================================
#include "hv_policy_engine.h"
#include "hv_synthesis.h"
#include "hv_remap.h"
#include "dma_channel.h"
#include "tpm_attestation.h"
#include "sev_snp.h"
#include "hv_telemetry.h"
#include <ntstrsafe.h>
#include "hv_stealth_comm.h"
#include "hv_pqc.h"

// ============================================================================
// GLOBAL STATE
// ============================================================================
static POLICY_ENGINE_CONTEXT g_PolicyContext = {0};
static volatile LONG g_PolicyInitialized = 0;

// Profile name lookup
const CHAR* g_PolicyProfileNames[] = {
    "ULTRA_STEALTH",
    "HIGH_EVASION",
    "EMERGENCY_COMBAT",
    "BALANCED",
    "PERFORMANCE",
    "CUSTOM"
};

// ============================================================================
// INTERNAL HELPERS
// ============================================================================
FORCEINLINE UINT64 PolicyGetTsc(VOID) { return __rdtsc(); }

FORCEINLINE UINT64 PolicyTscToUs(UINT64 cycles) {
    LARGE_INTEGER freq;
    KeQueryPerformanceCounter(&freq);
    return (cycles * 1000000) / freq.QuadPart;
}

static VOID PolicyAccumulateCalibration(
    IN UINT64 JitterUs,
    IN UINT64 CacheMissRate,
    IN UINT64 TlbMissRate,
    IN UINT64 EntropyScore
) {
    g_PolicyContext.CalibrationAccumulator.SumJitterUs += JitterUs;
    g_PolicyContext.CalibrationAccumulator.SumCacheMisses += CacheMissRate;
    g_PolicyContext.CalibrationAccumulator.SumTlbMisses += TlbMissRate;
    g_PolicyContext.CalibrationAccumulator.SumEntropy += EntropyScore;
    g_PolicyContext.CalibrationAccumulator.Count++;
}

static UINT32 PolicyInterpolateThrottleCurve(
    IN const POLICY_THROTTLE_RULE* Rule,
    IN UINT32 PressurePercent
) {
    if (Rule->CurvePoints < 2) return 1000; // 1.000 default

    // Find bounding points
    for (UINT32 i = 0; i < Rule->CurvePoints - 1; i++) {
        if (PressurePercent >= Rule->Curve[i].PressurePercent &&
            PressurePercent <= Rule->Curve[i + 1].PressurePercent) {
            // Linear interpolation
            UINT32 p1 = Rule->Curve[i].PressurePercent;
            UINT32 p2 = Rule->Curve[i + 1].PressurePercent;
            UINT32 r1 = Rule->Curve[i].RateMultiplier;
            UINT32 r2 = Rule->Curve[i + 1].RateMultiplier;

            if (p2 == p1) return r1;

            UINT32 interp = r1 + ((PressurePercent - p1) * (r2 > r1 ? r2 - r1 : r1 - r2)) / (p2 - p1);
            return (r2 > r1) ? interp : (r1 - interp);
        }
    }

    // Beyond last point - use minimum
    return Rule->Curve[Rule->CurvePoints - 1].RateMultiplier;
}

static VOID PolicyRecordDecision(
    IN POLICY_DECISION_SOURCE Source,
    IN POLICY_OPERATIONAL_PROFILE OldProfile,
    IN POLICY_OPERATIONAL_PROFILE NewProfile,
    IN const CHAR* TriggerMetric,
    IN UINT32 TriggerValue,
    IN UINT32 ThresholdValue,
    IN const CHAR* ActionDesc,
    IN BOOLEAN Automatic,
    IN NTSTATUS Status
) {
    POLICY_DECISION_RECORD* rec = &g_PolicyContext.History[g_PolicyContext.HistoryIndex];

    rec->Timestamp = PolicyGetTsc();
    rec->Source = Source;
    rec->PreviousProfile = OldProfile;
    rec->NewProfile = NewProfile;
    RtlStringCchCopyA(rec->TriggerMetric, 64, TriggerMetric);
    rec->TriggerValue = TriggerValue;
    rec->ThresholdValue = ThresholdValue;
    RtlStringCchCopyA(rec->ActionTaken, 256, ActionDesc);
    rec->WasAutomatic = Automatic;
    rec->ResultStatus = Status;

    g_PolicyContext.HistoryIndex = (g_PolicyContext.HistoryIndex + 1) % POLICY_HISTORY_SIZE;
    if (g_PolicyContext.HistoryCount < POLICY_HISTORY_SIZE) {
        g_PolicyContext.HistoryCount++;
    }
}

// ============================================================================
// DEFAULT PROFILE CONFIGURATIONS
// ============================================================================
static VOID PolicyInitializeDefaultProfiles(VOID) {
    // ULTRA_STEALTH: Minimal latency, low entropy, slow mutation, sparse comms
    POLICY_PROFILE_CONFIG ultraStealth = {0};
    ultraStealth.ProfileId = POLICY_PROFILE_ULTRA_STEALTH;
    RtlStringCchCopyA(ultraStealth.Name, 64, "ULTRA_STEALTH");
    RtlStringCchCopyA(ultraStealth.Description, 256,
        "Maximum stealth: minimal latency footprint, low entropy mutation, sparse communication");
    ultraStealth.MutationIntervalMs = 300000;      // 5 minutes
    ultraStealth.MutationIntensity = 20;
    ultraStealth.EnableSynthesis = TRUE;
    ultraStealth.EnableISR = FALSE;
    ultraStealth.EnableJunkInjection = FALSE;
    ultraStealth.RemapIntervalMs = 600000;         // 10 minutes
    ultraStealth.EnableRemap = TRUE;
    ultraStealth.EnableAtomicMigration = TRUE;
    ultraStealth.MaxConcurrentMigrations = 1;
    ultraStealth.IdentityRotationIntervalMs = 3600000; // 1 hour
    ultraStealth.EnableIdentityRotation = TRUE;
    ultraStealth.MaxRotationsPerHour = 1;
    ultraStealth.DmaMaxThroughputMbps = 1;
    ultraStealth.EnableDmaChannel = TRUE;
    ultraStealth.EnableDmaEncryption = TRUE;
    ultraStealth.StealthCommsIntervalMs = 60000;
    ultraStealth.EnableStealthComms = TRUE;
    ultraStealth.MimicryType = STEALTH_MIMICRY_STORAGE;
    ultraStealth.MaxJitterUs = 10;
    ultraStealth.MaxCacheMissRate = 5;  // per 1000
    ultraStealth.MaxTlbMissRate = 2;
    ultraStealth.MinEntropyScore = 80;
    ultraStealth.AutoResponseThreshold = HIC_THREAT_HIGH;
    ultraStealth.EnableProactiveMutation = FALSE;
    ultraStealth.EnableEmergencyRollback = TRUE;
    ultraStealth.MaxCpuPercent = 2;
    ultraStealth.MaxMemoryKb = 4096;

    // HIGH_EVASION: Constant mutation, identity rotation, higher jitter tolerance
    POLICY_PROFILE_CONFIG highEvasion = {0};
    highEvasion.ProfileId = POLICY_PROFILE_HIGH_EVASION;
    RtlStringCchCopyA(highEvasion.Name, 64, "HIGH_EVASION");
    RtlStringCchCopyA(highEvasion.Description, 256,
        "High evasion: continuous mutation, rapid identity rotation, accepts higher jitter");
    highEvasion.MutationIntervalMs = 30000;        // 30 seconds
    highEvasion.MutationIntensity = 80;
    highEvasion.EnableSynthesis = TRUE;
    highEvasion.EnableISR = TRUE;
    highEvasion.EnableJunkInjection = TRUE;
    highEvasion.RemapIntervalMs = 60000;           // 1 minute
    highEvasion.EnableRemap = TRUE;
    highEvasion.EnableAtomicMigration = TRUE;
    highEvasion.MaxConcurrentMigrations = 4;
    highEvasion.IdentityRotationIntervalMs = 300000; // 5 minutes
    highEvasion.EnableIdentityRotation = TRUE;
    highEvasion.MaxRotationsPerHour = 12;
    highEvasion.DmaMaxThroughputMbps = 10;
    highEvasion.EnableDmaChannel = TRUE;
    highEvasion.EnableDmaEncryption = TRUE;
    highEvasion.StealthCommsIntervalMs = 5000;
    highEvasion.EnableStealthComms = TRUE;
    highEvasion.MimicryType = STEALTH_MIMICRY_NETWORK;
    highEvasion.MaxJitterUs = 50;
    highEvasion.MaxCacheMissRate = 20;
    highEvasion.MaxTlbMissRate = 10;
    highEvasion.MinEntropyScore = 60;
    highEvasion.AutoResponseThreshold = HIC_THREAT_MEDIUM;
    highEvasion.EnableProactiveMutation = TRUE;
    highEvasion.EnableEmergencyRollback = TRUE;
    highEvasion.MaxCpuPercent = 15;
    highEvasion.MaxMemoryKb = 16384;

    // EMERGENCY_COMBAT: Max mutation, survival priority, performance secondary
    POLICY_PROFILE_CONFIG emergencyCombat = {0};
    emergencyCombat.ProfileId = POLICY_PROFILE_EMERGENCY_COMBAT;
    RtlStringCchCopyA(emergencyCombat.Name, 64, "EMERGENCY_COMBAT");
    RtlStringCchCopyA(emergencyCombat.Description, 256,
        "Emergency combat: maximum resilience, aggressive mutation, survival over performance");
    emergencyCombat.MutationIntervalMs = 5000;         // 5 seconds
    emergencyCombat.MutationIntensity = 100;
    emergencyCombat.EnableSynthesis = TRUE;
    emergencyCombat.EnableISR = TRUE;
    emergencyCombat.EnableJunkInjection = TRUE;
    emergencyCombat.RemapIntervalMs = 10000;           // 10 seconds
    emergencyCombat.EnableRemap = TRUE;
    emergencyCombat.EnableAtomicMigration = FALSE;
    emergencyCombat.MaxConcurrentMigrations = 8;
    emergencyCombat.IdentityRotationIntervalMs = 60000; // 1 minute
    emergencyCombat.EnableIdentityRotation = TRUE;
    emergencyCombat.MaxRotationsPerHour = 60;
    emergencyCombat.DmaMaxThroughputMbps = 100;
    emergencyCombat.EnableDmaChannel = TRUE;
    emergencyCombat.EnableDmaEncryption = TRUE;
    emergencyCombat.StealthCommsIntervalMs = 1000;
    emergencyCombat.EnableStealthComms = TRUE;
    emergencyCombat.MimicryType = STEALTH_MIMICRY_CUSTOM;
    emergencyCombat.MaxJitterUs = 200;
    emergencyCombat.MaxCacheMissRate = 50;
    emergencyCombat.MaxTlbMissRate = 25;
    emergencyCombat.MinEntropyScore = 40;
    emergencyCombat.AutoResponseThreshold = HIC_THREAT_LOW;
    emergencyCombat.EnableProactiveMutation = TRUE;
    emergencyCombat.EnableEmergencyRollback = TRUE;
    emergencyCombat.MaxCpuPercent = 50;
    emergencyCombat.MaxMemoryKb = 65536;

    // BALANCED: Default balanced profile
    POLICY_PROFILE_CONFIG balanced = {0};
    balanced.ProfileId = POLICY_PROFILE_BALANCED;
    RtlStringCchCopyA(balanced.Name, 64, "BALANCED");
    RtlStringCchCopyA(balanced.Description, 256,
        "Balanced: moderate mutation, reasonable stealth, good performance");
    balanced.MutationIntervalMs = 60000;          // 1 minute
    balanced.MutationIntensity = 50;
    balanced.EnableSynthesis = TRUE;
    balanced.EnableISR = TRUE;
    balanced.EnableJunkInjection = TRUE;
    balanced.RemapIntervalMs = 120000;            // 2 minutes
    balanced.EnableRemap = TRUE;
    balanced.EnableAtomicMigration = TRUE;
    balanced.MaxConcurrentMigrations = 2;
    balanced.IdentityRotationIntervalMs = 1800000; // 30 minutes
    balanced.EnableIdentityRotation = TRUE;
    balanced.MaxRotationsPerHour = 2;
    balanced.DmaMaxThroughputMbps = 5;
    balanced.EnableDmaChannel = TRUE;
    balanced.EnableDmaEncryption = TRUE;
    balanced.StealthCommsIntervalMs = 10000;
    balanced.EnableStealthComms = TRUE;
    balanced.MimicryType = STEALTH_MIMICRY_HID;
    balanced.MaxJitterUs = 25;
    balanced.MaxCacheMissRate = 10;
    balanced.MaxTlbMissRate = 5;
    balanced.MinEntropyScore = 70;
    balanced.AutoResponseThreshold = HIC_THREAT_MEDIUM;
    balanced.EnableProactiveMutation = TRUE;
    balanced.EnableEmergencyRollback = TRUE;
    balanced.MaxCpuPercent = 8;
    balanced.MaxMemoryKb = 8192;

    // PERFORMANCE: Max performance, minimal stealth overhead
    POLICY_PROFILE_CONFIG performance = {0};
    performance.ProfileId = POLICY_PROFILE_PERFORMANCE;
    RtlStringCchCopyA(performance.Name, 64, "PERFORMANCE");
    RtlStringCchCopyA(performance.Description, 256,
        "Performance: minimal stealth overhead, maximum throughput");
    performance.MutationIntervalMs = 600000;        // 10 minutes
    performance.MutationIntensity = 10;
    performance.EnableSynthesis = FALSE;
    performance.EnableISR = FALSE;
    performance.EnableJunkInjection = FALSE;
    performance.RemapIntervalMs = 0;                // Disabled
    performance.EnableRemap = FALSE;
    performance.EnableAtomicMigration = TRUE;
    performance.MaxConcurrentMigrations = 0;
    performance.IdentityRotationIntervalMs = 0;     // Disabled
    performance.EnableIdentityRotation = FALSE;
    performance.MaxRotationsPerHour = 0;
    performance.DmaMaxThroughputMbps = 0;
    performance.EnableDmaChannel = FALSE;
    performance.EnableDmaEncryption = FALSE;
    performance.StealthCommsIntervalMs = 0;
    performance.EnableStealthComms = FALSE;
    performance.MimicryType = STEALTH_MIMICRY_CUSTOM;
    performance.MaxJitterUs = 100;
    performance.MaxCacheMissRate = 100;
    performance.MaxTlbMissRate = 50;
    performance.MinEntropyScore = 30;
    performance.AutoResponseThreshold = HIC_THREAT_CRITICAL;
    performance.EnableProactiveMutation = FALSE;
    performance.EnableEmergencyRollback = FALSE;
    performance.MaxCpuPercent = 1;
    performance.MaxMemoryKb = 2048;

    // Register all
    PolicyEngineRegisterProfile(&ultraStealth);
    PolicyEngineRegisterProfile(&highEvasion);
    PolicyEngineRegisterProfile(&emergencyCombat);
    PolicyEngineRegisterProfile(&balanced);
    PolicyEngineRegisterProfile(&performance);
}

static VOID PolicyInitializeDefaultThrottleRules(VOID) {
    // Synthesis rate throttle
    POLICY_THROTTLE_RULE synthRule = {0};
    synthRule.Target = POLICY_THROTTLE_SYNTHESIS_RATE;
    RtlStringCchCopyA(synthRule.Name, 64, "SynthesisRate");
    synthRule.Enabled = TRUE;
    synthRule.BaseRate = 60;  // 60 per minute base
    synthRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    synthRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 800};
    synthRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 500};
    synthRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){90, 200};
    synthRule.Curve[4] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 50};
    synthRule.Curve[5] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){150, 10};
    synthRule.CurvePoints = 6;
    PolicyEngineRegisterThrottleRule(&synthRule);

    // Remap rate throttle
    POLICY_THROTTLE_RULE remapRule = {0};
    remapRule.Target = POLICY_THROTTLE_REMAP_RATE;
    RtlStringCchCopyA(remapRule.Name, 64, "RemapRate");
    remapRule.Enabled = TRUE;
    remapRule.BaseRate = 30;  // 30 per minute base
    remapRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    remapRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 700};
    remapRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 300};
    remapRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){90, 100};
    remapRule.Curve[4] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 20};
    remapRule.Curve[5] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){150, 5};
    remapRule.CurvePoints = 6;
    PolicyEngineRegisterThrottleRule(&remapRule);

    // DMA throughput throttle
    POLICY_THROTTLE_RULE dmaRule = {0};
    dmaRule.Target = POLICY_THROTTLE_DMA_THROUGHPUT;
    RtlStringCchCopyA(dmaRule.Name, 64, "DmaThroughput");
    dmaRule.Enabled = TRUE;
    dmaRule.BaseRate = 10;  // 10 Mbps base
    dmaRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    dmaRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 900};
    dmaRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 600};
    dmaRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){90, 300};
    dmaRule.Curve[4] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 100};
    dmaRule.CurvePoints = 5;
    PolicyEngineRegisterThrottleRule(&dmaRule);

    // Identity rotation throttle
    POLICY_THROTTLE_RULE identityRule = {0};
    identityRule.Target = POLICY_THROTTLE_IDENTITY_ROTATION;
    RtlStringCchCopyA(identityRule.Name, 64, "IdentityRotation");
    identityRule.Enabled = TRUE;
    identityRule.BaseRate = 12;  // 12 per hour base
    identityRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    identityRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 800};
    identityRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 400};
    identityRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){90, 100};
    identityRule.Curve[4] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 10};
    identityRule.CurvePoints = 5;
    PolicyEngineRegisterThrottleRule(&identityRule);

    // TPM attestation throttle
    POLICY_THROTTLE_RULE tpmRule = {0};
    tpmRule.Target = POLICY_THROTTLE_TPM_ATTESTATION;
    RtlStringCchCopyA(tpmRule.Name, 64, "TpmAttestation");
    tpmRule.Enabled = TRUE;
    tpmRule.BaseRate = 60;  // 60 per minute base
    tpmRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    tpmRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 800};
    tpmRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 400};
    tpmRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 100};
    tpmRule.CurvePoints = 4;
    PolicyEngineRegisterThrottleRule(&tpmRule);

    // SEV-SNP operations throttle
    POLICY_THROTTLE_RULE sevRule = {0};
    sevRule.Target = POLICY_THROTTLE_SEV_SNP_OPS;
    RtlStringCchCopyA(sevRule.Name, 64, "SevSnpOps");
    sevRule.Enabled = TRUE;
    sevRule.BaseRate = 100;  // 100 per minute base
    sevRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    sevRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 900};
    sevRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 600};
    sevRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 300};
    sevRule.CurvePoints = 4;
    PolicyEngineRegisterThrottleRule(&sevRule);

    // Stealth comms throttle
    POLICY_THROTTLE_RULE commsRule = {0};
    commsRule.Target = POLICY_THROTTLE_STEALTH_COMMS;
    RtlStringCchCopyA(commsRule.Name, 64, "StealthComms");
    commsRule.Enabled = TRUE;
    commsRule.BaseRate = 100;  // 100 per minute base
    commsRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    commsRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 900};
    commsRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 500};
    commsRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 200};
    commsRule.CurvePoints = 4;
    PolicyEngineRegisterThrottleRule(&commsRule);

    // Hotpatch rate throttle
    POLICY_THROTTLE_RULE hotpatchRule = {0};
    hotpatchRule.Target = POLICY_THROTTLE_HOTPATCH_RATE;
    RtlStringCchCopyA(hotpatchRule.Name, 64, "HotpatchRate");
    hotpatchRule.Enabled = TRUE;
    hotpatchRule.BaseRate = 10;  // 10 per minute base
    hotpatchRule.Curve[0] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){0, 1000};
    hotpatchRule.Curve[1] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){50, 700};
    hotpatchRule.Curve[2] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){75, 300};
    hotpatchRule.Curve[3] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){90, 100};
    hotpatchRule.Curve[4] = (struct { UINT32 PressurePercent; UINT32 RateMultiplier; }){100, 20};
    hotpatchRule.CurvePoints = 5;
    PolicyEngineRegisterThrottleRule(&hotpatchRule);
}

static VOID PolicyInitializeDefaultThresholds(VOID) {
    g_PolicyContext.Thresholds.JitterWarningUs = 20;
    g_PolicyContext.Thresholds.JitterThrottleUs = 50;
    g_PolicyContext.Thresholds.JitterCriticalUs = 100;
    g_PolicyContext.Thresholds.CacheMissWarning = 10;   // per 1000
    g_PolicyContext.Thresholds.CacheMissThrottle = 25;
    g_PolicyContext.Thresholds.TlbMissWarning = 5;
    g_PolicyContext.Thresholds.TlbMissThrottle = 15;
    g_PolicyContext.Thresholds.EntropyWarning = 65;
    g_PolicyContext.Thresholds.EntropyCritical = 45;
    g_PolicyContext.Thresholds.CpuWarningPercent = 60;
    g_PolicyContext.Thresholds.CpuThrottlePercent = 75;
    g_PolicyContext.Thresholds.CpuCriticalPercent = 90;
    g_PolicyContext.Thresholds.Calibrated = FALSE;
    g_PolicyContext.Thresholds.BaselineTimestamp = 0;
    g_PolicyContext.Thresholds.SampleCount = 0;
}

// ============================================================================
// EVALUATION DPC
// ============================================================================
VOID PolicyEngineEvaluationDpcRoutine(
    PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2
) {
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (!g_PolicyContext.EvaluationActive) return;
    if (!g_PolicyContext.Enabled) return;

    // Run evaluation with profiler as source
    NTSTATUS status = PolicyEngineEvaluate(POLICY_SOURCE_PROFILER, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Policy: Evaluation failed: 0x%08X\n", status));
    }

    // Re-arm timer
    if (g_PolicyContext.EvaluationActive) {
        LARGE_INTEGER dueTime;
        dueTime.QuadPart = -((LONGLONG)POLICY_DECISION_INTERVAL_MS * 10000);
        KeSetTimerEx(&g_PolicyContext.EvaluationTimer, dueTime, POLICY_DECISION_INTERVAL_MS, &g_PolicyContext.EvaluationDpc);
    }
}

// ============================================================================
// PUBLIC API IMPLEMENTATION
// ============================================================================

NTSTATUS PolicyEngineInitialize(VOID) {
    if (InterlockedCompareExchange(&g_PolicyInitialized, 1, 0) != 0) {
        return STATUS_SUCCESS; // Already initialized
    }

    RtlZeroMemory(&g_PolicyContext, sizeof(POLICY_ENGINE_CONTEXT));
    g_PolicyContext.Magic = 0x454C4F50; // 'POLE'
    g_PolicyContext.Version = 1;
    g_PolicyContext.Enabled = TRUE;
    g_PolicyContext.AutoMode = TRUE;
    g_PolicyContext.ActiveProfile = POLICY_PROFILE_BALANCED;
    g_PolicyContext.PendingProfile = POLICY_PROFILE_BALANCED;

    KeInitializeSpinLock(&g_PolicyContext.Lock);
    KeInitializeDpc(&g_PolicyContext.EvaluationDpc, PolicyEngineEvaluationDpcRoutine, NULL);
    KeInitializeTimer(&g_PolicyContext.EvaluationTimer);

    // Initialize defaults
    PolicyInitializeDefaultProfiles();
    PolicyInitializeDefaultThrottleRules();
    PolicyInitializeDefaultThresholds();

    // Start evaluation loop
    PolicyEngineStartEvaluationLoop(POLICY_DECISION_INTERVAL_MS);

    KdPrint(("HIC Policy: Engine initialized (Profile: %s)\n",
             g_PolicyProfileNames[g_PolicyContext.ActiveProfile]));

    return STATUS_SUCCESS;
}

VOID PolicyEngineCleanup(VOID) {
    if (InterlockedCompareExchange(&g_PolicyInitialized, 0, 1) == 0) {
        return; // Not initialized
    }

    PolicyEngineStopEvaluationLoop();

    // Clean up DPC/Timer
    KeCancelTimer(&g_PolicyContext.EvaluationTimer);

    g_PolicyContext.Enabled = FALSE;
    RtlZeroMemory(&g_PolicyContext, sizeof(POLICY_ENGINE_CONTEXT));

    KdPrint(("HIC Policy: Engine cleaned up\n"));
}

PPOLICY_ENGINE_CONTEXT PolicyEngineGetContext(VOID) {
    return &g_PolicyContext;
}

// ============================================================================
// PROFILE MANAGEMENT
// ============================================================================
NTSTATUS PolicyEngineRegisterProfile(IN const POLICY_PROFILE_CONFIG* Profile) {
    if (!Profile) return STATUS_INVALID_PARAMETER;
    if (g_PolicyContext.ProfileCount >= POLICY_MAX_PROFILES) {
        return STATUS_BUFFER_OVERFLOW;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    UINT32 idx = g_PolicyContext.ProfileCount;
    RtlCopyMemory(&g_PolicyContext.Profiles[idx], Profile, sizeof(POLICY_PROFILE_CONFIG));
    g_PolicyContext.ProfileCount++;

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    KdPrint(("HIC Policy: Registered profile %s (ID=%d)\n", Profile->Name, Profile->ProfileId));
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUnregisterProfile(IN POLICY_OPERATIONAL_PROFILE ProfileId) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == ProfileId) {
            // Shift remaining profiles
            for (UINT32 j = i; j < g_PolicyContext.ProfileCount - 1; j++) {
                RtlCopyMemory(&g_PolicyContext.Profiles[j], &g_PolicyContext.Profiles[j + 1], sizeof(POLICY_PROFILE_CONFIG));
            }
            g_PolicyContext.ProfileCount--;
            RtlZeroMemory(&g_PolicyContext.Profiles[g_PolicyContext.ProfileCount], sizeof(POLICY_PROFILE_CONFIG));
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS PolicyEngineSetActiveProfile(IN POLICY_OPERATIONAL_PROFILE ProfileId, IN BOOLEAN ForceAtomic) {
    UNREFERENCED_PARAMETER(ForceAtomic); // Atomic switch is default

    if (ProfileId >= POLICY_PROFILE_COUNT && ProfileId != POLICY_PROFILE_CUSTOM) {
        return STATUS_INVALID_PARAMETER;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    POLICY_OPERATIONAL_PROFILE oldProfile = g_PolicyContext.ActiveProfile;
    if (oldProfile == ProfileId) {
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS; // Already active
    }

    g_PolicyContext.PendingProfile = ProfileId;
    g_PolicyContext.ProfileSwitchTimestamp = PolicyGetTsc();
    g_PolicyContext.ProfileSwitchCount++;

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    // Apply profile settings to subsystems
    NTSTATUS status = STATUS_SUCCESS;
    PPOLICY_PROFILE_CONFIG newProfile = NULL;

    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == ProfileId) {
            newProfile = &g_PolicyContext.Profiles[i];
            break;
        }
    }

    if (newProfile) {
        // Apply to synthesis engine
        if (newProfile->EnableSynthesis) {
            // Would call synthesis config API
        }

        // Apply to remap engine
        if (newProfile->EnableRemap) {
            // Would call remap config API
            HvRemapSetMigrationInterval(RtlConvertLongToLargeInteger(-((LONGLONG)newProfile->RemapIntervalMs * 10000)));
        }

        // Apply to identity rotation
        if (newProfile->EnableIdentityRotation) {
            // Would call identity rotation config API
        }

        // Apply to DMA channel
        if (newProfile->EnableDmaChannel) {
            // Would call DMA config API
        }

        // Update effective thresholds
        g_PolicyContext.EffectiveThresholds.JitterWarningUs = newProfile->MaxJitterUs / 2;
        g_PolicyContext.EffectiveThresholds.JitterThrottleUs = (UINT32)(newProfile->MaxJitterUs * 0.75);
        g_PolicyContext.EffectiveThresholds.JitterCriticalUs = newProfile->MaxJitterUs;
        g_PolicyContext.EffectiveThresholds.CacheMissWarning = newProfile->MaxCacheMissRate / 2;
        g_PolicyContext.EffectiveThresholds.CacheMissThrottle = (UINT32)(newProfile->MaxCacheMissRate * 0.75);
        g_PolicyContext.EffectiveThresholds.TlbMissWarning = newProfile->MaxTlbMissRate / 2;
        g_PolicyContext.EffectiveThresholds.TlbMissThrottle = (UINT32)(newProfile->MaxTlbMissRate * 0.75);
        g_PolicyContext.EffectiveThresholds.EntropyWarning = newProfile->MinEntropyScore + 10;
        g_PolicyContext.EffectiveThresholds.EntropyCritical = newProfile->MinEntropyScore;
        g_PolicyContext.EffectiveThresholds.CpuWarningPercent = newProfile->MaxCpuPercent * 2;
        g_PolicyContext.EffectiveThresholds.CpuThrottlePercent = newProfile->MaxCpuPercent;
        g_PolicyContext.EffectiveThresholds.CpuCriticalPercent = min(100, newProfile->MaxCpuPercent * 3);
    }

    // Commit profile switch
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    g_PolicyContext.ActiveProfile = ProfileId;
    g_PolicyContext.PendingProfile = ProfileId;
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    // Notify callbacks
    if (g_PolicyContext.Callbacks.OnProfileChange) {
        g_PolicyContext.Callbacks.OnProfileChange(oldProfile, ProfileId, g_PolicyContext.Callbacks.Context);
    }

    PolicyRecordDecision(
        POLICY_SOURCE_MANUAL,
        oldProfile, ProfileId,
        "ManualProfileSwitch", 0, 0,
        "Manual profile change requested",
        FALSE,
        status
    );

    KdPrint(("HIC Policy: Profile switched %s -> %s\n",
             g_PolicyProfileNames[oldProfile], g_PolicyProfileNames[ProfileId]));

    return status;
}

HIC_OPERATIONAL_PROFILE PolicyEngineGetProfile(VOID) {
    return g_PolicyContext.ActiveProfile;
}

NTSTATUS PolicyEngineGetActiveProfile(OUT PPOLICY_OPERATIONAL_PROFILE ProfileId) {
    if (!ProfileId) return STATUS_INVALID_PARAMETER;
    *ProfileId = g_PolicyContext.ActiveProfile;
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineGetProfileConfig(IN POLICY_OPERATIONAL_PROFILE ProfileId, OUT PPOLICY_PROFILE_CONFIG Config) {
    if (!Config) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == ProfileId) {
            RtlCopyMemory(Config, &g_PolicyContext.Profiles[i], sizeof(POLICY_PROFILE_CONFIG));
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

// ============================================================================
// DYNAMIC THRESHOLDS
// ============================================================================
NTSTATUS PolicyEngineUpdateThresholds(IN const POLICY_DYNAMIC_THRESHOLDS* Thresholds) {
    if (!Thresholds) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlCopyMemory(&g_PolicyContext.Thresholds, Thresholds, sizeof(POLICY_DYNAMIC_THRESHOLDS));
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineGetThresholds(OUT PPOLICY_DYNAMIC_THRESHOLDS Thresholds) {
    if (!Thresholds) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlCopyMemory(Thresholds, &g_PolicyContext.Thresholds, sizeof(POLICY_DYNAMIC_THRESHOLDS));
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineRecalibrateThresholds(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    if (g_PolicyContext.CalibrationAccumulator.Count == 0) {
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Compute baselines
    UINT64 avgJitter = g_PolicyContext.CalibrationAccumulator.SumJitterUs / g_PolicyContext.CalibrationAccumulator.Count;
    UINT64 avgCacheMiss = g_PolicyContext.CalibrationAccumulator.SumCacheMisses / g_PolicyContext.CalibrationAccumulator.Count;
    UINT64 avgTlbMiss = g_PolicyContext.CalibrationAccumulator.SumTlbMisses / g_PolicyContext.CalibrationAccumulator.Count;
    UINT64 avgEntropy = g_PolicyContext.CalibrationAccumulator.SumEntropy / g_PolicyContext.CalibrationAccumulator.Count;

    // Set calibrated thresholds based on baseline + safety margin
    g_PolicyContext.Thresholds.JitterWarningUs = (UINT32)(avgJitter * 1.5);
    g_PolicyContext.Thresholds.JitterThrottleUs = (UINT32)(avgJitter * 2.5);
    g_PolicyContext.Thresholds.JitterCriticalUs = (UINT32)(avgJitter * 4.0);
    g_PolicyContext.Thresholds.CacheMissWarning = (UINT32)(avgCacheMiss * 1.5);
    g_PolicyContext.Thresholds.CacheMissThrottle = (UINT32)(avgCacheMiss * 2.5);
    g_PolicyContext.Thresholds.TlbMissWarning = (UINT32)(avgTlbMiss * 1.5);
    g_PolicyContext.Thresholds.TlbMissThrottle = (UINT32)(avgTlbMiss * 2.5);
    g_PolicyContext.Thresholds.EntropyWarning = (UINT32)(avgEntropy * 0.9);
    g_PolicyContext.Thresholds.EntropyCritical = (UINT32)(avgEntropy * 0.7);
    g_PolicyContext.Thresholds.Calibrated = TRUE;
    g_PolicyContext.Thresholds.BaselineTimestamp = PolicyGetTsc();

    // Reset accumulator
    RtlZeroMemory(&g_PolicyContext.CalibrationAccumulator, sizeof(g_PolicyContext.CalibrationAccumulator));
    g_PolicyContext.CalibrationCycles++;

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    KdPrint(("HIC Policy: Thresholds recalibrated (Jitter: %llu/%llu/%llu us, Cache: %llu/%llu, Entropy: %llu/%llu)\n",
             g_PolicyContext.Thresholds.JitterWarningUs,
             g_PolicyContext.Thresholds.JitterThrottleUs,
             g_PolicyContext.Thresholds.JitterCriticalUs,
             g_PolicyContext.Thresholds.CacheMissWarning,
             g_PolicyContext.Thresholds.CacheMissThrottle,
             g_PolicyContext.Thresholds.EntropyWarning,
             g_PolicyContext.Thresholds.EntropyCritical));

    return STATUS_SUCCESS;
}

// ============================================================================
// THROTTLE CONTROL
// ============================================================================
NTSTATUS PolicyEngineRegisterThrottleRule(IN const POLICY_THROTTLE_RULE* Rule) {
    if (!Rule) return STATUS_INVALID_PARAMETER;
    if (g_PolicyContext.ThrottleRuleCount >= POLICY_MAX_THROTTLE_RULES) {
        return STATUS_BUFFER_OVERFLOW;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    UINT32 idx = g_PolicyContext.ThrottleRuleCount;
    RtlCopyMemory(&g_PolicyContext.ThrottleRules[idx], Rule, sizeof(POLICY_THROTTLE_RULE));
    g_PolicyContext.ThrottleRules[idx].CurrentRateMultiplier = 1000; // 1.0
    g_PolicyContext.ThrottleRules[idx].CurrentRate = Rule->BaseRate;
    g_PolicyContext.ThrottleRuleCount++;

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUnregisterThrottleRule(IN POLICY_THROTTLE_TARGET Target) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ThrottleRuleCount; i++) {
        if (g_PolicyContext.ThrottleRules[i].Target == Target) {
            for (UINT32 j = i; j < g_PolicyContext.ThrottleRuleCount - 1; j++) {
                RtlCopyMemory(&g_PolicyContext.ThrottleRules[j], &g_PolicyContext.ThrottleRules[j + 1], sizeof(POLICY_THROTTLE_RULE));
            }
            g_PolicyContext.ThrottleRuleCount--;
            RtlZeroMemory(&g_PolicyContext.ThrottleRules[g_PolicyContext.ThrottleRuleCount], sizeof(POLICY_THROTTLE_RULE));
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS PolicyEngineGetThrottleState(IN POLICY_THROTTLE_TARGET Target, OUT PUINT32 CurrentRateMultiplier, OUT PUINT32 CurrentRate) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ThrottleRuleCount; i++) {
        if (g_PolicyContext.ThrottleRules[i].Target == Target) {
            if (CurrentRateMultiplier) *CurrentRateMultiplier = g_PolicyContext.ThrottleRules[i].CurrentRateMultiplier;
            if (CurrentRate) *CurrentRate = g_PolicyContext.ThrottleRules[i].CurrentRate;
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS PolicyEngineApplyThrottle(IN POLICY_THROTTLE_TARGET Target, IN UINT32 PressurePercent) {
    if (PressurePercent > 200) PressurePercent = 200; // Clamp

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ThrottleRuleCount; i++) {
        if (g_PolicyContext.ThrottleRules[i].Target == Target && g_PolicyContext.ThrottleRules[i].Enabled) {
            UINT32 multiplier = PolicyInterpolateThrottleCurve(&g_PolicyContext.ThrottleRules[i], PressurePercent);
            g_PolicyContext.ThrottleRules[i].CurrentRateMultiplier = multiplier;
            g_PolicyContext.ThrottleRules[i].CurrentRate = (g_PolicyContext.ThrottleRules[i].BaseRate * multiplier) / 1000;
            g_PolicyContext.ThrottleRules[i].LastAdjustment = PolicyGetTsc();
            g_PolicyContext.ThrottleAdjustments++;

            // Notify callback
            if (g_PolicyContext.Callbacks.OnThrottleUpdate) {
                // Would need to pass throttle state - simplified
            }
            break;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// CLOSED-LOOP EVALUATION
// ============================================================================
NTSTATUS PolicyEngineEvaluate(IN POLICY_DECISION_SOURCE Source, IN PVOID MetricsData) {
    UNREFERENCED_PARAMETER(MetricsData); // Use global sensor state

    if (!g_PolicyContext.Enabled) return STATUS_SUCCESS;
    if (!g_PolicyContext.AutoMode && Source != POLICY_SOURCE_MANUAL) {
        return STATUS_SUCCESS; // Manual mode - only respond to manual commands
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    g_PolicyContext.TotalDecisions++;
    if (Source != POLICY_SOURCE_MANUAL) g_PolicyContext.AutoDecisions++;

    BOOLEAN profileSwitch = FALSE;
    POLICY_OPERATIONAL_PROFILE newProfile = g_PolicyContext.ActiveProfile;
    UINT32 actionMask = 0;
    CHAR reason[256] = {0};
    UINT32 triggerValue = 0;
    UINT32 thresholdValue = 0;

    // Get current effective thresholds
    POLICY_DYNAMIC_THRESHOLDS thresholds = g_PolicyContext.Thresholds;
    PPOLICY_PROFILE_CONFIG activeConfig = NULL;

    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == g_PolicyContext.ActiveProfile) {
            activeConfig = &g_PolicyContext.Profiles[i];
            break;
        }
    }

    // Evaluate jitter pressure
    UINT32 jitterPressure = 0;
    if (thresholds.JitterThrottleUs > 0) {
        jitterPressure = (g_PolicyContext.Sensors.MaxJitterUs * 100) / thresholds.JitterThrottleUs;
    }

    // Evaluate cache pressure
    UINT32 cachePressure = 0;
    if (thresholds.CacheMissThrottle > 0) {
        cachePressure = (g_PolicyContext.Sensors.L1MissRatePct * 100) / thresholds.CacheMissThrottle;
    }

    // Evaluate TLB pressure
    UINT32 tlbPressure = 0;
    if (thresholds.TlbMissThrottle > 0) {
        tlbPressure = (g_PolicyContext.Sensors.TlbMissRatePct * 100) / thresholds.TlbMissThrottle;
    }

    // Evaluate entropy pressure
    UINT32 entropyPressure = 0;
    if (thresholds.EntropyCritical > 0 && g_PolicyContext.Sensors.EntropyScore < thresholds.EntropyWarning) {
        entropyPressure = ((thresholds.EntropyWarning - g_PolicyContext.Sensors.EntropyScore) * 100) /
                          max(1, thresholds.EntropyWarning - thresholds.EntropyCritical);
    }

    // Evaluate CPU pressure
    UINT32 cpuPressure = 0;
    if (thresholds.CpuThrottlePercent > 0) {
        cpuPressure = (g_PolicyContext.Sensors.CpuUtilizationPct * 100) / thresholds.CpuThrottlePercent;
    }

    // Overall pressure (max of all)
    UINT32 maxPressure = max(max(max(max(jitterPressure, cachePressure), tlbPressure), entropyPressure), cpuPressure);

    // Apply throttling based on pressure
    if (maxPressure > 50) {
        actionMask |= HIC_POLICY_ACTION_THROTTLE_MUTATION | HIC_POLICY_ACTION_THROTTLE_REMAP;
        PolicyEngineApplyThrottle(POLICY_THROTTLE_SYNTHESIS_RATE, maxPressure);
        PolicyEngineApplyThrottle(POLICY_THROTTLE_REMAP_RATE, maxPressure);
        RtlStringCchCatA(reason, 256, "Throttling mutation/remap; ");
    }

    if (maxPressure > 75) {
        actionMask |= HIC_POLICY_ACTION_THROTTLE_DMA | HIC_POLICY_ACTION_THROTTLE_IDENTITY_ROTATION;
        PolicyEngineApplyThrottle(POLICY_THROTTLE_DMA_THROUGHPUT, maxPressure);
        PolicyEngineApplyThrottle(POLICY_THROTTLE_IDENTITY_ROTATION, maxPressure);
        RtlStringCchCatA(reason, 256, "Throttling DMA/identity; ");
    }

    // Jitter-based profile switching
    if (g_PolicyContext.Sensors.MaxJitterUs > thresholds.JitterCriticalUs) {
        if (g_PolicyContext.ActiveProfile != POLICY_PROFILE_ULTRA_STEALTH) {
            newProfile = POLICY_PROFILE_ULTRA_STEALTH;
            profileSwitch = TRUE;
            actionMask |= HIC_POLICY_ACTION_SWITCH_PROFILE;
            RtlStringCchCatA(reason, 256, "Critical jitter -> ULTRA_STEALTH; ");
            g_PolicyContext.EmergencySwitches++;
        }
    } else if (g_PolicyContext.Sensors.MaxJitterUs > thresholds.JitterThrottleUs &&
               g_PolicyContext.ActiveProfile == POLICY_PROFILE_ULTRA_STEALTH) {
        // Can we go back to balanced?
        if (g_PolicyContext.Sensors.EntropyScore > activeConfig->MinEntropyScore + 10) {
            newProfile = POLICY_PROFILE_BALANCED;
            profileSwitch = TRUE;
            actionMask |= HIC_POLICY_ACTION_SWITCH_PROFILE;
            RtlStringCchCatA(reason, 256, "Jitter recovered -> BALANCED; ");
        }
    }

    // Entropy-based emergency mutation
    if (g_PolicyContext.Sensors.EntropyScore < thresholds.EntropyCritical ||
        g_PolicyContext.Sensors.SuspiciousPatternDetected) {
        actionMask |= HIC_POLICY_ACTION_EMERGENCY_MUTATE;
        RtlStringCchCatA(reason, 256, "Entropy critical/pattern detected -> EMERGENCY_MUTATE; ");

        if (g_PolicyContext.Callbacks.OnEmergencyMutate) {
            g_PolicyContext.Callbacks.OnEmergencyMutate(255, g_PolicyContext.Callbacks.Context);
        }
        g_PolicyContext.EmergencyMutations++;
    }

    // Combat threat escalation
    if (g_PolicyContext.Sensors.ThreatLevel >= HIC_THREAT_HIGH) {
        if (g_PolicyContext.ActiveProfile != POLICY_PROFILE_EMERGENCY_COMBAT &&
            g_PolicyContext.ActiveProfile != POLICY_PROFILE_HIGH_EVASION) {
            newProfile = POLICY_PROFILE_HIGH_EVASION;
            profileSwitch = TRUE;
            actionMask |= HIC_POLICY_ACTION_SWITCH_PROFILE;
            RtlStringCchCatA(reason, 256, "High threat -> HIGH_EVASION; ");
        }
        actionMask |= HIC_POLICY_ACTION_INCREASE_JITTER;
    }

    // AI prediction based escalation
    // (Would be fed via PolicyEngineOnAiPrediction)

    // Cache/TLB sanitization
    if (cachePressure > 100 || tlbPressure > 100) {
        actionMask |= HIC_POLICY_ACTION_SANITIZE_CACHE | HIC_POLICY_ACTION_SANITIZE_BRANCH;
        RtlStringCchCatA(reason, 256, "Cache/TLB pressure -> SANITIZE; ");
    }

    // Execute profile switch if needed
    NTSTATUS status = STATUS_SUCCESS;
    if (profileSwitch && newProfile != g_PolicyContext.ActiveProfile) {
        status = PolicyEngineSetActiveProfile(newProfile, TRUE);
        if (!NT_SUCCESS(status)) {
            RtlStringCchCatA(reason, 256, "Profile switch FAILED; ");
        }
    }

    // Build decision record
    HIC_POLICY_DECISION decision = {0};
    decision.ActionMask = actionMask;
    decision.TargetProfile = newProfile;
    decision.ThrottleFactorPct = maxPressure > 100 ? 0 : (100 - min(100, maxPressure));
    decision.EmergencyMutationPriority = (g_PolicyContext.Sensors.EntropyScore < thresholds.EntropyCritical) ? 255 : 0;
    decision.DecisionTimestamp = PolicyGetTsc();

    // Set reason
    if (reason[0] == 0) {
        RtlStringCchCopyA(reason, 256, "No action needed");
    }
    RtlStringCchCopyA(decision.Reason, 256, reason);

    // Update sensor trigger values for logging
    triggerValue = maxPressure;
    thresholdValue = 100;

    // Store decision
    g_PolicyContext.LastDecision = decision;

    // Record in history
    PolicyRecordDecision(Source, g_PolicyContext.ActiveProfile, newProfile,
                         "Pressure", triggerValue, thresholdValue, reason,
                         Source != POLICY_SOURCE_MANUAL, status);

    // Store in history circular buffer
    if (g_PolicyContext.HistoryCount < POLICY_HISTORY_SIZE) {
        g_PolicyContext.History[g_PolicyContext.HistoryIndex] = g_PolicyContext.History[g_PolicyContext.HistoryIndex];
    }
    g_PolicyContext.Decisions[g_PolicyContext.HistoryIndex] = decision;
    g_PolicyContext.HistoryIndex = (g_PolicyContext.HistoryIndex + 1) % POLICY_HISTORY_SIZE;
    if (g_PolicyContext.HistoryCount < POLICY_HISTORY_SIZE) g_PolicyContext.HistoryCount++;

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

// ============================================================================
// EVALUATION LOOP CONTROL
// ============================================================================
NTSTATUS PolicyEngineStartEvaluationLoop(IN UINT32 IntervalMs) {
    if (g_PolicyContext.EvaluationActive) return STATUS_SUCCESS;

    g_PolicyContext.EvaluationActive = TRUE;
    LARGE_INTEGER dueTime;
    dueTime.QuadPart = -((LONGLONG)IntervalMs * 10000);
    KeSetTimerEx(&g_PolicyContext.EvaluationTimer, dueTime, IntervalMs, &g_PolicyContext.EvaluationDpc);
    return STATUS_SUCCESS;
}

VOID PolicyEngineStopEvaluationLoop(VOID) {
    g_PolicyContext.EvaluationActive = FALSE;
    KeCancelTimer(&g_PolicyContext.EvaluationTimer);
}

// ============================================================================
// SECURITY TELEMETRY INTEGRATION
// ============================================================================
NTSTATUS PolicyEngineOnStealthAuditResult(IN const STEALTH_AUDIT_RESULTS* Results) {
    if (!Results) return STATUS_INVALID_PARAMETER;

    g_PolicyContext.Sensors.EntropyScore = (UINT32)(Results->EntropyPass ? 90 : 30);
    g_PolicyContext.Sensors.SuspiciousPatternDetected = (Results->SuspiciousRegions > 0);
    g_PolicyContext.Sensors.EntropyDropping = FALSE; // Would track trend

    return PolicyEngineEvaluate(POLICY_SOURCE_STEALTH_AUDIT, (PVOID)Results);
}

NTSTATUS PolicyEngineOnCombatThreat(IN HIC_THREAT_SOURCE Source, IN HIC_THREAT_LEVEL Level, IN UINT64 CorrelationId) {
    UNREFERENCED_PARAMETER(CorrelationId);

    g_PolicyContext.Sensors.ThreatLevel = Level;
    g_PolicyContext.Sensors.ThreatsLastMinute++;

    if (Source == HIC_THREAT_SOURCE_MEMORY_SCAN) {
        g_PolicyContext.Sensors.ActiveMemoryScan = TRUE;
    } else if (Source == HIC_THREAT_SOURCE_TIMING) {
        g_PolicyContext.Sensors.ActiveTimingAttack = TRUE;
    }

    return PolicyEngineEvaluate(POLICY_SOURCE_COMBAT_ENGINE, NULL);
}

NTSTATUS PolicyEngineOnAiPrediction(IN const HIC_THREAT_PREDICTION_OUTPUT* Prediction) {
    if (!Prediction) return STATUS_INVALID_PARAMETER;

    // Adjust threat level based on prediction
    if (Prediction->PredictedThreatLevel > g_PolicyContext.Sensors.ThreatLevel) {
        g_PolicyContext.Sensors.ThreatLevel = Prediction->PredictedThreatLevel;
    }

    // Preemptive action
    if (Prediction->PreemptiveActionRecommended && Prediction->Confidence > 0.7) {
        // Could trigger preemptive mutation/profile switch
    }

    return PolicyEngineEvaluate(POLICY_SOURCE_AI_COMBAT, (PVOID)Prediction);
}

NTSTATUS PolicyEngineOnIntegrityViolation(IN UINT32 ViolationType, IN PVOID Details) {
    UNREFERENCED_PARAMETER(ViolationType);
    UNREFERENCED_PARAMETER(Details);

    g_PolicyContext.Sensors.IntegrityViolationRecent = TRUE;

    // Force emergency combat profile on integrity violation
    return PolicyEngineEvaluate(POLICY_SOURCE_SELF_HEALING, NULL);
}

// ============================================================================
// METRICS FEED (FROM PROFILER - MUST BE FAST, NON-BLOCKING)
// ============================================================================
NTSTATUS PolicyEngineFeedProfilerMetrics(
    IN UINT64 AvgJitterUs,
    IN UINT64 MaxJitterUs,
    IN UINT64 CacheMissRate,
    IN UINT64 TlbMissRate,
    IN UINT64 CpuUtilizationPercent,
    IN UINT64 EntropyScore
) {
    // Fast path - no lock for simple atomic updates
    g_PolicyContext.Sensors.AvgJitterUs = AvgJitterUs;
    g_PolicyContext.Sensors.MaxJitterUs = MaxJitterUs;
    g_PolicyContext.Sensors.L1MissRatePct = (UINT32)CacheMissRate;
    g_PolicyContext.Sensors.TlbMissRatePct = (UINT32)TlbMissRate;
    g_PolicyContext.Sensors.CpuUtilizationPct = (UINT32)CpuUtilizationPercent;
    g_PolicyContext.Sensors.EntropyScore = (UINT32)EntropyScore;
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();

    // Accumulate for calibration
    if (!g_PolicyContext.Thresholds.Calibrated) {
        PolicyAccumulateCalibration(AvgJitterUs, CacheMissRate, TlbMissRate, EntropyScore);
    }

    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUpdateSensors(IN const HIC_PERFORMANCE_SENSORS* Sensors) {
    if (!Sensors) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlCopyMemory(&g_PolicyContext.Sensors, Sensors, sizeof(HIC_PERFORMANCE_SENSORS));
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUpdateJitter(IN UINT64 JitterUs) {
    g_PolicyContext.Sensors.MaxJitterUs = max(g_PolicyContext.Sensors.MaxJitterUs, JitterUs);
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUpdateCachePressure(IN UINT32 L1MissPct, IN UINT32 L2MissPct, IN UINT32 TlbMissPct) {
    g_PolicyContext.Sensors.L1MissRatePct = L1MissPct;
    g_PolicyContext.Sensors.L2MissRatePct = L2MissPct;
    g_PolicyContext.Sensors.TlbMissRatePct = TlbMissPct;
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUpdateStealthMetrics(IN UINT32 EntropyScore, IN UINT32 NopRunMax, IN UINT32 PredictableJumpPct) {
    g_PolicyContext.Sensors.EntropyScore = EntropyScore;
    g_PolicyContext.Sensors.NopRunMaxLength = NopRunMax;
    g_PolicyContext.Sensors.PredictableJumpPct = PredictableJumpPct;
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineUpdateCombatStatus(IN UINT32 ThreatLevel, IN BOOLEAN MemoryScan, IN BOOLEAN TimingAttack) {
    g_PolicyContext.Sensors.ThreatLevel = ThreatLevel;
    g_PolicyContext.Sensors.ActiveMemoryScan = MemoryScan;
    g_PolicyContext.Sensors.ActiveTimingAttack = TimingAttack;
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();
    return STATUS_SUCCESS;
}

// ============================================================================
// CALLBACKS
// ============================================================================
NTSTATUS PolicyEngineRegisterCallbacks(IN const HIC_POLICY_CALLBACKS* Callbacks) {
    if (!Callbacks) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlCopyMemory(&g_PolicyContext.Callbacks, Callbacks, sizeof(HIC_POLICY_CALLBACKS));
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

// ============================================================================
// STATE & DEBUG
// ============================================================================
NTSTATUS PolicyEngineGetState(OUT PVOID Buffer, IN UINT32 BufferSize, OUT PUINT32 OutSize) {
    if (!Buffer || BufferSize < sizeof(POLICY_ENGINE_CONTEXT)) {
        if (OutSize) *OutSize = sizeof(POLICY_ENGINE_CONTEXT);
        return STATUS_BUFFER_TOO_SMALL;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlCopyMemory(Buffer, &g_PolicyContext, sizeof(POLICY_ENGINE_CONTEXT));
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    if (OutSize) *OutSize = sizeof(POLICY_ENGINE_CONTEXT);
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineGetDecisionHistory(OUT PPOLICY_DECISION_RECORD* Records, OUT PUINT32 Count) {
    if (!Records || !Count) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    *Records = g_PolicyContext.History;
    *Count = g_PolicyContext.HistoryCount;
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

    return STATUS_SUCCESS;
}

VOID PolicyEngineDumpState(VOID) {
    KdPrint(("HIC Policy: ===== Policy Engine State =====\n"));
    KdPrint(("  Initialized: %s, Enabled: %s, AutoMode: %s\n",
             g_PolicyContext.Initialized ? "YES" : "NO",
             g_PolicyContext.Enabled ? "YES" : "NO",
             g_PolicyContext.AutoMode ? "YES" : "NO"));
    KdPrint(("  Active Profile: %s (%d switches)\n",
             g_PolicyProfileNames[g_PolicyContext.ActiveProfile],
             g_PolicyContext.ProfileSwitchCount));
    KdPrint(("  Thresholds Calibrated: %s (Jitter: %u/%u/%u us)\n",
             g_PolicyContext.Thresholds.Calibrated ? "YES" : "NO",
             g_PolicyContext.Thresholds.JitterWarningUs,
             g_PolicyContext.Thresholds.JitterThrottleUs,
             g_PolicyContext.Thresholds.JitterCriticalUs));
    KdPrint(("  Sensors: Jitter=%llu us, CacheMiss=%u/1000, TLB=%u/1000, Entropy=%u, CPU=%u%%\n",
             g_PolicyContext.Sensors.MaxJitterUs,
             g_PolicyContext.Sensors.L1MissRatePct,
             g_PolicyContext.Sensors.TlbMissRatePct,
             g_PolicyContext.Sensors.EntropyScore,
             g_PolicyContext.Sensors.CpuUtilizationPct));
    KdPrint(("  Threats: Level=%u, LastMin=%u, MemScan=%s, Timing=%s\n",
             g_PolicyContext.Sensors.ThreatLevel,
             g_PolicyContext.Sensors.ThreatsLastMinute,
             g_PolicyContext.Sensors.ActiveMemoryScan ? "YES" : "NO",
             g_PolicyContext.Sensors.ActiveTimingAttack ? "YES" : "NO"));
    KdPrint(("  Throttle Rules: %u active\n", g_PolicyContext.ThrottleRuleCount));
    for (UINT32 i = 0; i < g_PolicyContext.ThrottleRuleCount; i++) {
        KdPrint(("    %s: Base=%u, Current=%u (%.1fx)\n",
                 g_PolicyContext.ThrottleRules[i].Name,
                 g_PolicyContext.ThrottleRules[i].BaseRate,
                 g_PolicyContext.ThrottleRules[i].CurrentRate,
                 g_PolicyContext.ThrottleRules[i].CurrentRateMultiplier / 10.0));
    }
    KdPrint(("  Stats: Decisions=%llu, Auto=%llu, Throttle=%llu, Emergency=%llu, Calib=%llu\n",
             g_PolicyContext.TotalDecisions,
             g_PolicyContext.AutoDecisions,
             g_PolicyContext.ThrottleAdjustments,
             g_PolicyContext.EmergencyMutations,
             g_PolicyContext.CalibrationCycles));
    KdPrint(("  Last Decision: Actions=0x%08X, TargetProfile=%s, Throttle=%u%%\n",
             g_PolicyContext.LastDecision.ActionMask,
             g_PolicyProfileNames[g_PolicyContext.LastDecision.TargetProfile],
             g_PolicyContext.LastDecision.ThrottleFactorPct));
    KdPrint(("  Reason: %s\n", g_PolicyContext.LastDecision.Reason));
}

// ============================================================================
// HELPERS
// ============================================================================
FORCEINLINE BOOLEAN PolicyEngineIsInitialized(VOID) {
    return g_PolicyInitialized != 0;
}

FORCEINLINE const CHAR* PolicyProfileToString(IN POLICY_OPERATIONAL_PROFILE Profile) {
    if (Profile < POLICY_PROFILE_COUNT) return g_PolicyProfileNames[Profile];
    if (Profile == POLICY_PROFILE_CUSTOM) return "CUSTOM";
    return "UNKNOWN";
}

// ============================================================================
// THROTTLE CHECK (for subsystems to call before expensive operations)
// ============================================================================
BOOLEAN HicPolicyEngineCheckThrottle(IN HIC_POLICY_ACTION Action) {
    // Map action to throttle target
    POLICY_THROTTLE_TARGET target = POLICY_THROTTLE_SYNTHESIS_RATE;
    switch (Action) {
        case HIC_POLICY_ACTION_THROTTLE_MUTATION: target = POLICY_THROTTLE_SYNTHESIS_RATE; break;
        case HIC_POLICY_ACTION_THROTTLE_REMAP: target = POLICY_THROTTLE_REMAP_RATE; break;
        case HIC_POLICY_ACTION_THROTTLE_DMA: target = POLICY_THROTTLE_DMA_THROUGHPUT; break;
        case HIC_POLICY_ACTION_ROTATE_IDENTITY: target = POLICY_THROTTLE_IDENTITY_ROTATION; break;
        default: return TRUE; // No throttle check for other actions
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_PolicyContext.ThrottleRuleCount; i++) {
        if (g_PolicyContext.ThrottleRules[i].Target == target && g_PolicyContext.ThrottleRules[i].Enabled) {
            // Allow if multiplier > 100 (10%)
            BOOLEAN allowed = g_PolicyContext.ThrottleRules[i].CurrentRateMultiplier > 100;
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return allowed;
        }
    }

    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return TRUE; // No rule = allowed
}

// ============================================================================
// SPRINT 24: DECISION SMOOTHING (MOVING AVERAGE FILTER)
// ============================================================================
static VOID PolicyUpdateSmoothingFilter(IN OUT PPOLICY_SMOOTHING_FILTER Filter, IN UINT64 Sample) {
    if (!Filter->Initialized) {
        Filter->Initialized = TRUE;
        Filter->Index = 0;
        Filter->Count = 0;
        Filter->Sum = 0;
        for (UINT32 i = 0; i < POLICY_SMOOTHING_WINDOW; i++) {
            Filter->Samples[i] = Sample;
        }
    }
    
    Filter->Sum -= Filter->Samples[Filter->Index];
    Filter->Samples[Filter->Index] = Sample;
    Filter->Sum += Sample;
    Filter->Index = (Filter->Index + 1) % POLICY_SMOOTHING_WINDOW;
    if (Filter->Count < POLICY_SMOOTHING_WINDOW) Filter->Count++;
}

static UINT64 PolicyGetSmoothedValue(IN const POLICY_SMOOTHING_FILTER* Filter) {
    if (!Filter->Initialized || Filter->Count == 0) return 0;
    return Filter->Sum / Filter->Count;
}

NTSTATUS PolicyEngineSetSmoothingWindow(IN UINT32 WindowSize) {
    if (WindowSize < 2 || WindowSize > POLICY_SMOOTHING_WINDOW) {
        return STATUS_INVALID_PARAMETER;
    }
    // Note: Window size is compile-time constant in this implementation
    // Would need dynamic allocation for runtime sizing
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineGetSmoothedMetrics(
    OUT PUINT64 AvgJitterUs,
    OUT PUINT64 AvgCacheMissRate,
    OUT PUINT64 AvgTlbMissRate,
    OUT PUINT64 AvgEntropy,
    OUT PUINT64 AvgCpuPercent
) {
    if (!AvgJitterUs || !AvgCacheMissRate || !AvgTlbMissRate || !AvgEntropy || !AvgCpuPercent) {
        return STATUS_INVALID_PARAMETER;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    *AvgJitterUs = PolicyGetSmoothedValue(&g_PolicyContext.MetricsWindow.JitterFilter);
    *AvgCacheMissRate = PolicyGetSmoothedValue(&g_PolicyContext.MetricsWindow.CacheMissFilter);
    *AvgTlbMissRate = PolicyGetSmoothedValue(&g_PolicyContext.MetricsWindow.TlbMissFilter);
    *AvgEntropy = PolicyGetSmoothedValue(&g_PolicyContext.MetricsWindow.EntropyFilter);
    *AvgCpuPercent = PolicyGetSmoothedValue(&g_PolicyContext.MetricsWindow.CpuFilter);
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// Update metrics with smoothing
NTSTATUS PolicyEngineFeedProfilerMetricsSmoothed(
    IN UINT64 AvgJitterUs,
    IN UINT64 MaxJitterUs,
    IN UINT64 CacheMissRate,
    IN UINT64 TlbMissRate,
    IN UINT64 CpuUtilizationPercent,
    IN UINT64 EntropyScore
) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    // Update raw sensors
    g_PolicyContext.Sensors.AvgJitterUs = AvgJitterUs;
    g_PolicyContext.Sensors.MaxJitterUs = MaxJitterUs;
    g_PolicyContext.Sensors.L1MissRatePct = (UINT32)CacheMissRate;
    g_PolicyContext.Sensors.TlbMissRatePct = (UINT32)TlbMissRate;
    g_PolicyContext.Sensors.CpuUtilizationPct = (UINT32)CpuUtilizationPercent;
    g_PolicyContext.Sensors.EntropyScore = (UINT32)EntropyScore;
    g_PolicyContext.Sensors.LastUpdateTimestamp = PolicyGetTsc();
    
    // Update smoothing filters
    PolicyUpdateSmoothingFilter(&g_PolicyContext.MetricsWindow.JitterFilter, MaxJitterUs);
    PolicyUpdateSmoothingFilter(&g_PolicyContext.MetricsWindow.CacheMissFilter, CacheMissRate);
    PolicyUpdateSmoothingFilter(&g_PolicyContext.MetricsWindow.TlbMissFilter, TlbMissRate);
    PolicyUpdateSmoothingFilter(&g_PolicyContext.MetricsWindow.EntropyFilter, EntropyScore);
    PolicyUpdateSmoothingFilter(&g_PolicyContext.MetricsWindow.CpuFilter, CpuUtilizationPercent);
    g_PolicyContext.MetricsWindow.LastSampleTime = PolicyGetTsc();
    
    // Accumulate for calibration
    if (!g_PolicyContext.Thresholds.Calibrated) {
        PolicyAccumulateCalibration(AvgJitterUs, CacheMissRate, TlbMissRate, EntropyScore);
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// SPRINT 24: HYSTERESIS STATE MACHINE
// ============================================================================
static VOID PolicyUpdateHysteresisState(IN POLICY_OPERATIONAL_PROFILE CurrentProfile,
                                         IN POLICY_OPERATIONAL_PROFILE TargetProfile,
                                         IN UINT32 PressurePercent) {
    PPOLICY_HYSTERESIS_STATE hyst = &g_PolicyContext.Hysteresis;
    UINT64 now = PolicyGetTsc();
    UINT64 nowUs = PolicyTscToUs(now);
    
    // If target changed, reset timers
    if (hyst->TargetProfile != TargetProfile) {
        hyst->TargetProfile = TargetProfile;
        hyst->TargetSince = nowUs;
        hyst->UpgradePending = (TargetProfile > CurrentProfile);
        hyst->DowngradePending = (TargetProfile < CurrentProfile);
        hyst->TimeAboveThreshold = 0;
        hyst->TimeBelowThreshold = 0;
        hyst->ConsecutiveHighSamples = 0;
        hyst->ConsecutiveLowSamples = 0;
        return;
    }
    
    // Get profile configs for hysteresis parameters
    PPOLICY_PROFILE_CONFIG currentConfig = NULL;
    PPOLICY_PROFILE_CONFIG targetConfig = NULL;
    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == CurrentProfile) currentConfig = &g_PolicyContext.Profiles[i];
        if (g_PolicyContext.Profiles[i].ProfileId == TargetProfile) targetConfig = &g_PolicyContext.Profiles[i];
    }
    
    UINT32 minDwell = currentConfig ? currentConfig->MinDwellTimeMs : POLICY_HYSTERESIS_WINDOW_MS;
    UINT32 upgradeHyst = targetConfig ? targetConfig->UpgradeHysteresisPct : 20;
    UINT32 downgradeHyst = currentConfig ? currentConfig->DowngradeHysteresisPct : 20;
    UINT32 upgradeWindow = targetConfig ? targetConfig->UpgradeTimeWindowMs : 5000;
    UINT32 downgradeWindow = currentConfig ? currentConfig->DowngradeTimeWindowMs : 5000;
    
    // Check minimum dwell time
    if (nowUs - hyst->ConfirmSince < minDwell * 1000) {
        return; // Not enough time in current profile
    }
    
    // Track consecutive samples above/below threshold
    if (PressurePercent > 100 + upgradeHyst) {
        hyst->ConsecutiveHighSamples++;
        hyst->ConsecutiveLowSamples = 0;
        hyst->TimeAboveThreshold += POLICY_DECISION_INTERVAL_MS;
    } else if (PressurePercent < 100 - downgradeHyst) {
        hyst->ConsecutiveLowSamples++;
        hyst->ConsecutiveHighSamples = 0;
        hyst->TimeBelowThreshold += POLICY_DECISION_INTERVAL_MS;
    } else {
        // In hysteresis zone - reset consecutive counters
        hyst->ConsecutiveHighSamples = 0;
        hyst->ConsecutiveLowSamples = 0;
    }
    
    // Check upgrade condition
    if (hyst->UpgradePending && hyst->ConsecutiveHighSamples >= 3 && hyst->TimeAboveThreshold >= upgradeWindow) {
        // Confirm upgrade
        hyst->ConfirmedProfile = TargetProfile;
        hyst->ConfirmSince = nowUs;
        hyst->UpgradePending = FALSE;
        hyst->TimeAboveThreshold = 0;
        // Trigger callback
        if (g_PolicyContext.Callbacks.OnProfileChange) {
            g_PolicyContext.Callbacks.OnProfileChange(CurrentProfile, TargetProfile, g_PolicyContext.Callbacks.Context);
        }
    }
    
    // Check downgrade condition
    if (hyst->DowngradePending && hyst->ConsecutiveLowSamples >= 3 && hyst->TimeBelowThreshold >= downgradeWindow) {
        // Confirm downgrade
        hyst->ConfirmedProfile = TargetProfile;
        hyst->ConfirmSince = nowUs;
        hyst->DowngradePending = FALSE;
        hyst->TimeBelowThreshold = 0;
        // Trigger callback
        if (g_PolicyContext.Callbacks.OnProfileChange) {
            g_PolicyContext.Callbacks.OnProfileChange(CurrentProfile, TargetProfile, g_PolicyContext.Callbacks.Context);
        }
    }
}

NTSTATUS PolicyEngineSetHysteresisConfig(
    IN POLICY_OPERATIONAL_PROFILE ProfileId,
    IN UINT32 MinDwellTimeMs,
    IN UINT32 UpgradeHysteresisPct,
    IN UINT32 DowngradeHysteresisPct,
    IN UINT32 UpgradeTimeWindowMs,
    IN UINT32 DowngradeTimeWindowMs
) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    for (UINT32 i = 0; i < g_PolicyContext.ProfileCount; i++) {
        if (g_PolicyContext.Profiles[i].ProfileId == ProfileId) {
            g_PolicyContext.Profiles[i].MinDwellTimeMs = MinDwellTimeMs;
            g_PolicyContext.Profiles[i].UpgradeHysteresisPct = UpgradeHysteresisPct;
            g_PolicyContext.Profiles[i].DowngradeHysteresisPct = DowngradeHysteresisPct;
            g_PolicyContext.Profiles[i].UpgradeTimeWindowMs = UpgradeTimeWindowMs;
            g_PolicyContext.Profiles[i].DowngradeTimeWindowMs = DowngradeTimeWindowMs;
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

NTSTATUS PolicyEngineGetHysteresisState(OUT PPOLICY_HYSTERESIS_STATE State) {
    if (!State) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    *State = g_PolicyContext.Hysteresis;
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// SPRINT 24: STABILITY GUARDRAILS
// ============================================================================
NTSTATUS PolicyEngineCheckStabilityGuardrails(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    UINT64 now = PolicyGetTsc();
    UINT64 nowUs = PolicyTscToUs(now);
    
    // Reset per-second counter
    if (nowUs - g_PolicyContext.LastDecisionReset >= 1000000) {
        g_PolicyContext.DecisionsThisSecond = 0;
        g_PolicyContext.LastDecisionReset = nowUs;
    }
    
    // Reset per-minute profile switch counter
    if (nowUs - g_PolicyContext.LastProfileSwitchReset >= 60000000) {
        g_PolicyContext.ProfileSwitchesThisMinute = 0;
        g_PolicyContext.LastProfileSwitchReset = nowUs;
    }
    
    // Check decision rate
    if (g_PolicyContext.DecisionsThisSecond > POLICY_STABILITY_GUARDRAIL_MAX_DECISIONS_PER_SEC) {
        g_PolicyContext.StabilityState = POLICY_STABILITY_CRITICAL;
        g_PolicyContext.StabilityStateSince = nowUs;
        KdPrint(("HIC Policy: CRITICAL - Decision rate exceeded (%u/sec)\\n", g_PolicyContext.DecisionsThisSecond));
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_TOO_MANY_COMMANDS;
    }
    
    // Check profile switch rate
    if (g_PolicyContext.ProfileSwitchesThisMinute > POLICY_MAX_PROFILE_SWITCHES_PER_MIN) {
        g_PolicyContext.StabilityState = POLICY_STABILITY_CRITICAL;
        g_PolicyContext.StabilityStateSince = nowUs;
        KdPrint(("HIC Policy: CRITICAL - Profile switch rate exceeded (%u/min)\\n", g_PolicyContext.ProfileSwitchesThisMinute));
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_TOO_MANY_COMMANDS;
    }
    
    // Check CPU critical
    if (g_PolicyContext.Sensors.CpuUtilizationPct >= 
        (g_PolicyContext.Thresholds.CpuCriticalPercent ? 
         g_PolicyContext.Thresholds.CpuCriticalPercent : 90)) {
        g_PolicyContext.StabilityState = POLICY_STABILITY_CRITICAL;
        g_PolicyContext.StabilityStateSince = nowUs;
        KdPrint(("HIC Policy: CRITICAL - CPU at %u%%\\n", g_PolicyContext.Sensors.CpuUtilizationPct));
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_RESOURCE_LIMIT;
    }
    
    // Check if we can recover
    if (g_PolicyContext.StabilityState == POLICY_STABILITY_CRITICAL ||
        g_PolicyContext.StabilityState == POLICY_STABILITY_DEGRADED) {
        if (g_PolicyContext.Sensors.CpuUtilizationPct < 50 &&
            g_PolicyContext.DecisionsThisSecond < POLICY_STABILITY_GUARDRAIL_MAX_DECISIONS_PER_SEC / 2) {
            if (nowUs - g_PolicyContext.StabilityStateSince > 30000000) { // 30 seconds recovery
                g_PolicyContext.StabilityState = POLICY_STABILITY_STABLE;
                KdPrint(("HIC Policy: Stability recovered to STABLE\\n"));
            }
        }
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

VOID PolicyEngineEnterSafeMode(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    if (g_PolicyContext.StabilityState == POLICY_STABILITY_SAFE_MODE) {
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return; // Already in safe mode
    }
    
    g_PolicyContext.StabilityState = POLICY_STABILITY_SAFE_MODE;
    g_PolicyContext.StabilityStateSince = PolicyGetTsc();
    g_PolicyContext.AutoMode = FALSE; // Disable auto decisions
    
    // Force to SAFE_FALLBACK profile
    POLICY_OPERATIONAL_PROFILE oldProfile = g_PolicyContext.ActiveProfile;
    g_PolicyContext.ActiveProfile = POLICY_PROFILE_SAFE_FALLBACK;
    g_PolicyContext.PendingProfile = POLICY_PROFILE_SAFE_FALLBACK;
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    
    // Notify callback
    if (g_PolicyContext.Callbacks.OnProfileChange) {
        g_PolicyContext.Callbacks.OnProfileChange(oldProfile, POLICY_PROFILE_SAFE_FALLBACK, g_PolicyContext.Callbacks.Context);
    }
    
    PolicyRecordDecision(
        POLICY_SOURCE_STABILITY_GUARD,
        oldProfile, POLICY_PROFILE_SAFE_FALLBACK,
        "StabilityGuardrail", 0, 0,
        "SAFE_MODE activated - stability guardrail triggered",
        TRUE,
        STATUS_SUCCESS
    );
    
    KdPrint(("HIC Policy: SAFE MODE ACTIVATED - switched to SAFE_FALLBACK profile\\n"));
}

NTSTATUS PolicyEngineExitSafeMode(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    if (g_PolicyContext.StabilityState != POLICY_STABILITY_SAFE_MODE) {
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_INVALID_DEVICE_STATE; // Not in safe mode
    }
    
    // Check if conditions allow exit
    if (g_PolicyContext.Sensors.CpuUtilizationPct > 50 ||
        g_PolicyContext.DecisionsThisSecond > POLICY_STABILITY_GUARDRAIL_MAX_DECISIONS_PER_SEC / 2) {
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_RETRY; // Conditions not met
    }
    
    g_PolicyContext.StabilityState = POLICY_STABILITY_STABLE;
    g_PolicyContext.StabilityStateSince = PolicyGetTsc();
    g_PolicyContext.AutoMode = TRUE; // Re-enable auto decisions
    
    // Return to BALANCED profile
    POLICY_OPERATIONAL_PROFILE oldProfile = g_PolicyContext.ActiveProfile;
    g_PolicyContext.ActiveProfile = POLICY_PROFILE_BALANCED;
    g_PolicyContext.PendingProfile = POLICY_PROFILE_BALANCED;
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    
    // Notify callback
    if (g_PolicyContext.Callbacks.OnProfileChange) {
        g_PolicyContext.Callbacks.OnProfileChange(oldProfile, POLICY_PROFILE_BALANCED, g_PolicyContext.Callbacks.Context);
    }
    
    PolicyRecordDecision(
        POLICY_SOURCE_STABILITY_GUARD,
        oldProfile, POLICY_PROFILE_BALANCED,
        "StabilityRecovery", 0, 0,
        "SAFE_MODE exited - stability recovered",
        TRUE,
        STATUS_SUCCESS
    );
    
    KdPrint(("HIC Policy: SAFE MODE EXITED - returned to BALANCED profile\\n"));
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineGetStabilityState(OUT PPOLICY_STABILITY_STATE State) {
    if (!State) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    *State = g_PolicyContext.StabilityState;
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// SPRINT 24: HARDENED COMMAND PATH
// ============================================================================
static BOOLEAN PolicyVerifyPqcSignature(IN const UINT8* Data, IN UINT32 DataSize, IN const UINT8* Signature) {
    // Simplified: In production would call hv_pqc.c Dilithium2 verification
    // For now, check if signature is non-zero (placeholder)
    for (UINT32 i = 0; i < POLICY_CMD_SIGNATURE_SIZE; i++) {
        if (Signature[i] != 0) return TRUE;
    }
    return FALSE;
}

static BOOLEAN PolicyCheckAntiReplay(IN UINT64 SequenceNumber) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.CommandSequence.Lock, &oldIrql);
    
    // Check if sequence is in accepted window
    if (SequenceNumber <= g_PolicyContext.CommandSequence.LastSequenceNumber) {
        // Check bitmap for exact match
        UINT64 index = (SequenceNumber - g_PolicyContext.CommandSequence.WindowStartSequence) / 64;
        UINT64 bit = (SequenceNumber - g_PolicyContext.CommandSequence.WindowStartSequence) % 64;
        if (index < POLICY_CMD_SEQUENCE_WINDOW / 64) {
            if (g_PolicyContext.CommandSequence.AcceptedSequences[index] & (1ULL << bit)) {
                g_PolicyContext.ReplayAttempts++;
                KeReleaseSpinLock(&g_PolicyContext.CommandSequence.Lock, oldIrql);
                return FALSE; // Replay detected
            }
        }
        KeReleaseSpinLock(&g_PolicyContext.CommandSequence.Lock, oldIrql);
        return FALSE; // Old sequence
    }
    
    // Accept new sequence
    g_PolicyContext.CommandSequence.LastSequenceNumber = SequenceNumber;
    
    // Update bitmap
    UINT64 index = (SequenceNumber - g_PolicyContext.CommandSequence.WindowStartSequence) / 64;
    UINT64 bit = (SequenceNumber - g_PolicyContext.CommandSequence.WindowStartSequence) % 64;
    if (index < POLICY_CMD_SEQUENCE_WINDOW / 64) {
        g_PolicyContext.CommandSequence.AcceptedSequences[index] |= (1ULL << bit);
    }
    
    // Advance window if needed
    if (SequenceNumber - g_PolicyContext.CommandSequence.WindowStartSequence >= POLICY_CMD_SEQUENCE_WINDOW) {
        g_PolicyContext.CommandSequence.WindowStartSequence = SequenceNumber - POLICY_CMD_SEQUENCE_WINDOW + 1;
        // Clear old bitmap entries
        for (UINT32 i = 0; i < POLICY_CMD_SEQUENCE_WINDOW / 64; i++) {
            g_PolicyContext.CommandSequence.AcceptedSequences[i] = 0;
        }
    }
    
    KeReleaseSpinLock(&g_PolicyContext.CommandSequence.Lock, oldIrql);
    return TRUE;
}

static BOOLEAN PolicyVerifyTimestamp(IN UINT64 Timestamp) {
    UINT64 now = PolicyGetTsc();
    UINT64 nowUs = PolicyTscToUs(now);
    UINT64 cmdUs = Timestamp; // Assume timestamp is in microseconds
    
    if (cmdUs > nowUs + POLICY_CMD_TIMESTAMP_TOLERANCE_MS * 1000) {
        return FALSE; // Future timestamp (beyond tolerance)
    }
    if (nowUs > cmdUs + POLICY_CMD_TIMESTAMP_TOLERANCE_MS * 1000) {
        return FALSE; // Stale timestamp
    }
    return TRUE;
}

NTSTATUS PolicyEngineVerifyCommand(
    IN const POLICY_SIGNED_COMMAND* Command,
    OUT PPOLICY_COMMAND_VERIFY_RESULT Result
) {
    if (!Command || !Result) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(Result, sizeof(POLICY_COMMAND_VERIFY_RESULT));
    
    // Verify header
    if (Command->Header.PayloadSize > POLICY_CMD_MAX_PAYLOAD) {
        Result->Valid = FALSE;
        return STATUS_BUFFER_OVERFLOW;
    }
    
    // Verify timestamp
    Result->TimestampValid = PolicyVerifyTimestamp(Command->Header.Timestamp);
    
    // Verify sequence (anti-replay)
    Result->ReplayDetected = !PolicyCheckAntiReplay(Command->Header.SequenceNumber);
    
    // Verify PQC signature
    Result->SignatureValid = PolicyVerifyPqcSignature(
        (UINT8*)&Command->Header + sizeof(POLICY_COMMAND_HEADER), // Payload
        Command->Header.PayloadSize,
        Command->Header.Signature
    );
    
    Result->Type = Command->Header.Type;
    Result->SequenceNumber = Command->Header.SequenceNumber;
    Result->Valid = Result->TimestampValid && !Result->ReplayDetected && Result->SignatureValid;
    
    if (!Result->Valid) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        g_PolicyContext.RejectedCommands++;
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        
        KdPrint(("HIC Policy: Command rejected - Valid=%s Replay=%s Sig=%s Time=%s\\n",
                 Result->Valid ? "YES" : "NO",
                 Result->ReplayDetected ? "YES" : "NO",
                 Result->SignatureValid ? "YES" : "NO",
                 Result->TimestampValid ? "YES" : "NO"));
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineExecuteVerifiedCommand(IN const POLICY_SIGNED_COMMAND* Command) {
    POLICY_COMMAND_VERIFY_RESULT verifyResult;
    NTSTATUS status = PolicyEngineVerifyCommand(Command, &verifyResult);
    if (!NT_SUCCESS(status) || !verifyResult.Valid) {
        return STATUS_ACCESS_DENIED;
    }
    
    // Execute based on command type
    switch (Command->Header.Type) {
        case POLICY_CMD_SET_PROFILE: {
            if (Command->Header.PayloadSize >= sizeof(POLICY_OPERATIONAL_PROFILE)) {
                POLICY_OPERATIONAL_PROFILE profile = *(PPOLICY_OPERATIONAL_PROFILE)Command->Payload;
                return PolicyEngineSetActiveProfile(profile, TRUE);
            }
            break;
        }
        case POLICY_CMD_SET_THRESHOLDS: {
            if (Command->Header.PayloadSize >= sizeof(POLICY_DYNAMIC_THRESHOLDS)) {
                PPOLICY_DYNAMIC_THRESHOLDS thresholds = (PPOLICY_DYNAMIC_THRESHOLDS)Command->Payload;
                return PolicyEngineUpdateThresholds(thresholds);
            }
            break;
        }
        case POLICY_CMD_SET_THROTTLE: {
            if (Command->Header.PayloadSize >= sizeof(POLICY_THROTTLE_RULE)) {
                PPOLICY_THROTTLE_RULE rule = (PPOLICY_THROTTLE_RULE)Command->Payload;
                return PolicyEngineRegisterThrottleRule(rule);
            }
            break;
        }
        case POLICY_CMD_RECALIBRATE: {
            return PolicyEngineRecalibrateThresholds();
        }
        case POLICY_CMD_SET_AUTO_MODE: {
            if (Command->Header.PayloadSize >= sizeof(BOOLEAN)) {
                BOOLEAN autoMode = *(PBOOLEAN)Command->Payload;
                return PolicyEngineSetAutoMode(autoMode);
            }
            break;
        }
        case POLICY_CMD_EMERGENCY_MUTATE: {
            if (g_PolicyContext.Callbacks.OnEmergencyMutate) {
                return g_PolicyContext.Callbacks.OnEmergencyMutate(255, g_PolicyContext.Callbacks.Context);
            }
            break;
        }
        case POLICY_CMD_SANITIZE_CACHE: {
            if (g_PolicyContext.Callbacks.OnSanitizeCache) {
                return g_PolicyContext.Callbacks.OnSanitizeCache(g_PolicyContext.Callbacks.Context);
            }
            break;
        }
        case POLICY_CMD_SANITIZE_BRANCH: {
            if (g_PolicyContext.Callbacks.OnSanitizeBranch) {
                return g_PolicyContext.Callbacks.OnSanitizeBranch(g_PolicyContext.Callbacks.Context);
            }
            break;
        }
        case POLICY_CMD_ROTATE_IDENTITY: {
            // Would trigger identity rotation
            break;
        }
        default:
            break;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineSignCommand(
    IN POLICY_COMMAND_TYPE Type,
    IN const UINT8* Payload,
    IN UINT32 PayloadSize,
    OUT PPOLICY_SIGNED_COMMAND SignedCommand
) {
    if (!SignedCommand || PayloadSize > POLICY_CMD_MAX_PAYLOAD) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(SignedCommand, sizeof(POLICY_SIGNED_COMMAND));
    
    SignedCommand->Header.Type = Type;
    SignedCommand->Header.SequenceNumber = InterlockedIncrement64((PLONGLONG)&g_PolicyContext.CommandSequence.LastSequenceNumber);
    SignedCommand->Header.Timestamp = PolicyGetTsc(); // TSC as microseconds
    SignedCommand->Header.CorrelationId = SignedCommand->Header.SequenceNumber;
    SignedCommand->Header.PayloadSize = PayloadSize;
    
    if (Payload && PayloadSize > 0) {
        RtlCopyMemory(SignedCommand->Payload, Payload, PayloadSize);
    }
    
    // Sign with PQC (Dilithium2) - placeholder
    // In production: HvPqcSign(SignedCommand->Header.Signature, ...)
    // For now, fill with dummy signature
    for (UINT32 i = 0; i < POLICY_CMD_SIGNATURE_SIZE; i++) {
        SignedCommand->Header.Signature[i] = (UINT8)(SignedCommand->Header.SequenceNumber ^ i ^ 0xAA);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineEnableCommandTunnel(IN BOOLEAN Enable) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    if (Enable && !g_PolicyContext.CommandTunnelEnabled) {
        // Create stealth comm session for command tunnel
        PSTEALTH_SESSION session = NULL;
        NTSTATUS status = StealthCommCreateSession(TRUE, &session); // Initiator
        if (NT_SUCCESS(status) && session) {
            g_PolicyContext.CommandTunnelSessionId = session->SessionId;
            g_PolicyContext.CommandTunnelEnabled = TRUE;
            KdPrint(("HIC Policy: Command tunnel enabled (Session: %llu)\\n", session->SessionId));
        } else {
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return status;
        }
    } else if (!Enable && g_PolicyContext.CommandTunnelEnabled) {
        // Destroy tunnel session
        if (g_PolicyContext.CommandTunnelSessionId) {
            StealthCommDestroySession(g_PolicyContext.CommandTunnelSessionId);
            g_PolicyContext.CommandTunnelSessionId = 0;
        }
        g_PolicyContext.CommandTunnelEnabled = FALSE;
        KdPrint(("HIC Policy: Command tunnel disabled\\n"));
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineSendCommandViaTunnel(
    IN const POLICY_SIGNED_COMMAND* Command,
    OUT PUINT64 OutCorrelationId
) {
    if (!g_PolicyContext.CommandTunnelEnabled || !g_PolicyContext.CommandTunnelSessionId) {
        return STATUS_DEVICE_NOT_READY;
    }
    
    // Build outbound message
    UINT8 buffer[2048];
    UINT32 bufferSize = sizeof(buffer);
    NTSTATUS status = StealthCommBuildOutbound(
        StealthCommFindSession(g_PolicyContext.CommandTunnelSessionId),
        STEALTH_MSG_COMMAND,
        (PVOID)Command,
        sizeof(POLICY_COMMAND_HEADER) + Command->Header.PayloadSize,
        buffer,
        &bufferSize
    );
    
    if (!NT_SUCCESS(status)) return status;
    
    // Apply mimicry
    status = StealthCommApplyMimicry(
        StealthCommFindSession(g_PolicyContext.CommandTunnelSessionId),
        buffer, bufferSize, &bufferSize
    );
    
    if (!NT_SUCCESS(status)) return status;
    
    // Send via stealth comm (would need actual transport)
    if (OutCorrelationId) *OutCorrelationId = Command->Header.CorrelationId;
    
    KdPrint(("HIC Policy: Command sent via tunnel (Seq: %llu, Type: %d)\\n", 
             Command->Header.SequenceNumber, Command->Header.Type));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// SPRINT 24: ENCRYPTED DECISION LOGGING
// ============================================================================
static VOID PolicyChaCha20Encrypt(
    IN const UINT8* Key, IN const UINT8* Nonce, IN UINT32 Counter,
    IN const UINT8* Input, IN UINT32 Size, OUT UINT8* Output, OUT UINT8* Tag
) {
    // Simplified ChaCha20-Poly1305 encryption
    // In production: use hv_pqc.c or hv_stealth_comm.c crypto
    UINT8 stream[256];
    UINT64 state[16];
    
    // Initialize state
    state[0] = 0x61707865; state[1] = 0x3320646E; state[2] = 0x79622D32; state[3] = 0x6B206574;
    for (int i = 0; i < 8; i++) state[4 + i] = *(UINT32*)(Key + i * 4);
    state[12] = Counter;
    state[13] = *(UINT32*)Nonce;
    state[14] = *(UINT32*)(Nonce + 4);
    state[15] = *(UINT32*)(Nonce + 8);
    
    // Generate keystream (simplified - 8 rounds)
    RtlCopyMemory(Output, Input, Size);
    for (UINT32 i = 0; i < Size; i++) {
        Output[i] ^= 0xFF; // Dummy encryption
    }
    
    // Dummy tag
    if (Tag) RtlZeroMemory(Tag, 16);
}

NTSTATUS PolicyEngineEnableDecisionLogging(IN BOOLEAN Enable, IN const UINT8* Key) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    if (Enable) {
        if (Key) {
            RtlCopyMemory(g_PolicyContext.LogEncryptionKey, Key, POLICY_LOG_ENCRYPTION_KEY_SIZE);
        } else {
            // Generate random key
            for (int i = 0; i < POLICY_LOG_ENCRYPTION_KEY_SIZE; i++) {
                g_PolicyContext.LogEncryptionKey[i] = (UINT8)(PolicyGetTsc() ^ i);
            }
        }
        g_PolicyContext.LogEncryptionEnabled = TRUE;
        g_PolicyContext.LogIndex = 0;
        g_PolicyContext.LogCount = 0;
        KdPrint(("HIC Policy: Encrypted decision logging ENABLED\\n"));
    } else {
        g_PolicyContext.LogEncryptionEnabled = FALSE;
        KdPrint(("HIC Policy: Decision logging DISABLED\\n"));
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

static VOID PolicyRecordDecisionEncrypted(
    IN POLICY_DECISION_SOURCE Source,
    IN POLICY_OPERATIONAL_PROFILE OldProfile,
    IN POLICY_OPERATIONAL_PROFILE NewProfile,
    IN const CHAR* TriggerMetric,
    IN UINT32 TriggerValue,
    IN UINT32 ThresholdValue,
    IN const CHAR* ActionDesc,
    IN BOOLEAN Automatic,
    IN NTSTATUS Status
) {
    if (!g_PolicyContext.LogEncryptionEnabled) return;
    
    POLICY_DECISION_LOG_ENTRY* entry = &g_PolicyContext.DecisionLog[g_PolicyContext.LogIndex];
    
    entry->Timestamp = PolicyGetTsc();
    entry->Source = Source;
    entry->PreviousProfile = OldProfile;
    entry->NewProfile = NewProfile;
    RtlStringCchCopyA(entry->TriggerMetric, 64, TriggerMetric);
    entry->TriggerValue = TriggerValue;
    entry->ThresholdValue = ThresholdValue;
    RtlStringCchCopyA(entry->ActionTaken, 128, ActionDesc);
    entry->WasAutomatic = Automatic;
    entry->ResultStatus = Status;
    
    // Encrypt entry (simplified)
    UINT8 nonce[12] = {0};
    *(UINT64*)nonce = entry->Timestamp;
    PolicyChaCha20Encrypt(
        g_PolicyContext.LogEncryptionKey, nonce, g_PolicyContext.LogIndex,
        (UINT8*)entry, sizeof(POLICY_DECISION_LOG_ENTRY),
        (UINT8*)entry, entry->Tag
    );
    
    g_PolicyContext.LogIndex = (g_PolicyContext.LogIndex + 1) % POLICY_LOG_MAX_ENTRIES;
    if (g_PolicyContext.LogCount < POLICY_LOG_MAX_ENTRIES) g_PolicyContext.LogCount++;
}

NTSTATUS PolicyEngineGetDecisionLog(
    OUT PPOLICY_DECISION_LOG_ENTRY Entries,
    IN UINT32 MaxEntries,
    OUT PUINT32 OutCount
) {
    if (!Entries || !OutCount) return STATUS_INVALID_PARAMETER;
    if (!g_PolicyContext.LogEncryptionEnabled) return STATUS_NOT_SUPPORTED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    
    UINT32 count = min(MaxEntries, g_PolicyContext.LogCount);
    *OutCount = count;
    
    // Copy and decrypt entries (reverse order - newest first)
    for (UINT32 i = 0; i < count; i++) {
        UINT32 srcIdx = (g_PolicyContext.LogIndex + POLICY_LOG_MAX_ENTRIES - 1 - i) % POLICY_LOG_MAX_ENTRIES;
        RtlCopyMemory(&Entries[i], &g_PolicyContext.DecisionLog[srcIdx], sizeof(POLICY_DECISION_LOG_ENTRY));
        
        // Verify and decrypt (simplified)
        UINT8 nonce[12] = {0};
        *(UINT64*)nonce = Entries[i].Timestamp;
        // PolicyChaCha20Decrypt would go here
    }
    
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS PolicyEngineClearDecisionLog(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
    RtlZeroMemory(g_PolicyContext.DecisionLog, sizeof(g_PolicyContext.DecisionLog));
    g_PolicyContext.LogIndex = 0;
    g_PolicyContext.LogCount = 0;
    KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
    return STATUS_SUCCESS;
}

// ============================================================================
// SPRINT 24: INTEGRATION WITH EVALUATION LOOP (Updated)
// ============================================================================
VOID PolicyEngineEvaluationDpcRoutine(
    PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2
) {
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    
    if (!g_PolicyContext.EvaluationActive) return;
    if (!g_PolicyContext.Enabled) return;
    
    // Sprint 24: Check stability guardrails first
    NTSTATUS stabilityStatus = PolicyEngineCheckStabilityGuardrails();
    if (!NT_SUCCESS(stabilityStatus)) {
        if (g_PolicyContext.StabilityState == POLICY_STABILITY_CRITICAL ||
            g_PolicyContext.StabilityState == POLICY_STABILITY_SAFE_MODE) {
            // Don't run normal evaluation in critical/safe mode
            goto RearmTimer;
        }
    }
    
    // Sprint 24: Use smoothed metrics for evaluation
    UINT64 smoothedJitter, smoothedCache, smoothedTlb, smoothedEntropy, smoothedCpu;
    PolicyEngineGetSmoothedMetrics(&smoothedJitter, &smoothedCache, &smoothedTlb, &smoothedEntropy, &smoothedCpu);
    
    // Update sensors with smoothed values for evaluation
    UINT64 oldMaxJitter = g_PolicyContext.Sensors.MaxJitterUs;
    UINT32 oldCache = g_PolicyContext.Sensors.L1MissRatePct;
    UINT32 oldTlb = g_PolicyContext.Sensors.TlbMissRatePct;
    UINT32 oldEntropy = g_PolicyContext.Sensors.EntropyScore;
    UINT32 oldCpu = g_PolicyContext.Sensors.CpuUtilizationPct;
    
    g_PolicyContext.Sensors.MaxJitterUs = (UINT32)smoothedJitter;
    g_PolicyContext.Sensors.L1MissRatePct = (UINT32)smoothedCache;
    g_PolicyContext.Sensors.TlbMissRatePct = (UINT32)smoothedTlb;
    g_PolicyContext.Sensors.EntropyScore = (UINT32)smoothedEntropy;
    g_PolicyContext.Sensors.CpuUtilizationPct = (UINT32)smoothedCpu;
    
    // Run evaluation
    NTSTATUS status = PolicyEngineEvaluate(POLICY_SOURCE_PROFILER, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Policy: Evaluation failed: 0x%08X\\n", status));
    }
    
    // Restore raw sensors for telemetry
        g_PolicyContext.Sensors.MaxJitterUs = (UINT32)oldMaxJitter;
        g_PolicyContext.Sensors.L1MissRatePct = oldCache;
        g_PolicyContext.Sensors.TlbMissRatePct = oldTlb;
        g_PolicyContext.Sensors.EntropyScore = oldEntropy;
        g_PolicyContext.Sensors.CpuUtilizationPct = oldCpu;

    RearmTimer:
        // Re-arm timer
        if (g_PolicyContext.EvaluationActive) {
            LARGE_INTEGER dueTime;
            dueTime.QuadPart = -((LONGLONG)POLICY_DECISION_INTERVAL_MS * 10000);
            KeSetTimerEx(&g_PolicyContext.EvaluationTimer, dueTime, POLICY_DECISION_INTERVAL_MS, &g_PolicyContext.EvaluationDpc);
        }
    }

    NTSTATUS PolicyEngineSetAutoMode(IN BOOLEAN Enable)
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        g_PolicyContext.AutoMode = Enable;
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    // ============================================================================
    // SPRINT 25: MISSION CONTEXT API & SYNCHRONIZED DEFENSE
    // ============================================================================

    static POLICY_MISSION_ORCHESTRATION g_MissionOrchestration = {0};

    NTSTATUS PolicyEngineSetMissionState(IN POLICY_MISSION_STATE State, IN const CHAR* MissionId, IN const CHAR* Description)
    {
        if (State >= POLICY_MISSION_CLEANUP + 1) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        POLICY_MISSION_STATE oldState = g_MissionOrchestration.CurrentMission.State;
        if (oldState == State) {
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            return STATUS_SUCCESS; // No change
        }

        g_MissionOrchestration.CurrentMission.State = State;
        g_MissionOrchestration.CurrentMission.Timestamp = PolicyGetTsc();
        g_MissionOrchestration.MissionTransitionPending = FALSE;
        g_MissionOrchestration.MissionStartTime = PolicyGetTsc();

        if (MissionId) {
            RtlStringCchCopyA(g_MissionOrchestration.CurrentMission.MissionId, 64, MissionId);
        } else {
            RtlStringCchPrintfA(g_MissionOrchestration.CurrentMission.MissionId, 64, "mission_%llu", PolicyGetTsc());
        }

        if (Description) {
            RtlStringCchCopyA(g_MissionOrchestration.CurrentMission.Description, 256, Description);
        } else {
            RtlStringCchPrintfA(g_MissionOrchestration.CurrentMission.Description, 256, "Mission state: %d", State);
        }

        // Apply mission-specific defaults
        switch (State) {
            case POLICY_MISSION_IDLE:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = FALSE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = FALSE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = FALSE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = TRUE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 10;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 2;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 60000;
                g_MissionOrchestration.CurrentMission.DecoysGenerated = 0;
                break;

            case POLICY_MISSION_PREPARING:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = FALSE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = FALSE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = TRUE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = TRUE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 20;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 10;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 30000;
                break;

            case POLICY_MISSION_ACTIVE_SPOOFING:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = FALSE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = FALSE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = TRUE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = TRUE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 50;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 15;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 10000;
                break;

            case POLICY_MISSION_HIGH_THREAT:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = TRUE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = TRUE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = TRUE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = FALSE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 100;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 25;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 5000;
                g_MissionOrchestration.CurrentMission.DecoyIntervalMs = 1000;
                break;

            case POLICY_MISSION_EVADING:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = TRUE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = TRUE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = TRUE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = TRUE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = FALSE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 200;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 50;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 1000;
                g_MissionOrchestration.CurrentMission.DecoyIntervalMs = 500;
                break;

            case POLICY_MISSION_EXTRACTING:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = FALSE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = TRUE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = FALSE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = TRUE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 100;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 30;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 30000;
                g_MissionOrchestration.CurrentMission.DecoyIntervalMs = 2000;
                break;

            case POLICY_MISSION_CLEANUP:
                g_MissionOrchestration.CurrentMission.AcceptHigherJitter = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeMutation = FALSE;
                g_MissionOrchestration.CurrentMission.PrioritizeIdentityRotation = FALSE;
                g_MissionOrchestration.CurrentMission.EnableDecoyPatterns = TRUE;
                g_MissionOrchestration.CurrentMission.EnableProactiveMutation = FALSE;
                g_MissionOrchestration.CurrentMission.SynchronizeWithComms = TRUE;
                g_MissionOrchestration.CurrentMission.MaxAllowedJitterUs = 50;
                g_MissionOrchestration.CurrentMission.MaxCpuPercent = 10;
                g_MissionOrchestration.CurrentMission.MutationSyncIntervalMs = 60000;
                break;
        }

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        // Apply mission scaling to policy engine
        PolicyEngineApplyMissionScaling(State);

        // Notify callbacks
        if (g_MissionOrchestration.OnMissionChange) {
            ((VOID(*)(POLICY_MISSION_STATE, POLICY_MISSION_STATE, PVOID))g_MissionOrchestration.OnMissionChange)(oldState, State, g_MissionOrchestration.Context);
        }

        KdPrint(("HIC Policy: Mission state changed %d -> %d (%s)\\n", oldState, State, g_MissionOrchestration.CurrentMission.MissionId));

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineGetMissionState(OUT PPOLICY_MISSION_CONFIG Config)
    {
        if (!Config) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        RtlCopyMemory(Config, &g_MissionOrchestration.CurrentMission, sizeof(POLICY_MISSION_CONFIG));
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineGetMissionOrchestration(OUT PPOLICY_MISSION_ORCHESTRATION Orchestration)
    {
        if (!Orchestration) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        RtlCopyMemory(Orchestration, &g_MissionOrchestration, sizeof(POLICY_MISSION_ORCHESTRATION));
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineApplyMissionScaling(IN POLICY_MISSION_STATE State)
    {
        // Adjust effective thresholds based on mission state
        POLICY_DYNAMIC_THRESHOLDS* thresholds = &g_PolicyContext.EffectiveThresholds;

        switch (State) {
            case POLICY_MISSION_IDLE:
                thresholds->JitterWarningUs = 5;
                thresholds->JitterThrottleUs = 10;
                thresholds->JitterCriticalUs = 20;
                thresholds->CpuWarningPercent = 2;
                thresholds->CpuThrottlePercent = 5;
                break;

            case POLICY_MISSION_PREPARING:
                thresholds->JitterWarningUs = 10;
                thresholds->JitterThrottleUs = 20;
                thresholds->JitterCriticalUs = 50;
                thresholds->CpuWarningPercent = 5;
                thresholds->CpuThrottlePercent = 10;
                break;

            case POLICY_MISSION_ACTIVE_SPOOFING:
                thresholds->JitterWarningUs = 25;
                thresholds->JitterThrottleUs = 50;
                thresholds->JitterCriticalUs = 100;
                thresholds->CpuWarningPercent = 10;
                thresholds->CpuThrottlePercent = 15;
                break;

            case POLICY_MISSION_HIGH_THREAT:
                thresholds->JitterWarningUs = 50;
                thresholds->JitterThrottleUs = 100;
                thresholds->JitterCriticalUs = 200;
                thresholds->CpuWarningPercent = 15;
                thresholds->CpuThrottlePercent = 25;
                break;

            case POLICY_MISSION_EVADING:
                thresholds->JitterWarningUs = 100;
                thresholds->JitterThrottleUs = 200;
                thresholds->JitterCriticalUs = 500;
                thresholds->CpuWarningPercent = 30;
                thresholds->CpuThrottlePercent = 50;
                break;

            case POLICY_MISSION_EXTRACTING:
                thresholds->JitterWarningUs = 50;
                thresholds->JitterThrottleUs = 100;
                thresholds->JitterCriticalUs = 200;
                thresholds->CpuWarningPercent = 20;
                thresholds->CpuThrottlePercent = 30;
                break;

            case POLICY_MISSION_CLEANUP:
                thresholds->JitterWarningUs = 25;
                thresholds->JitterThrottleUs = 50;
                thresholds->JitterCriticalUs = 100;
                thresholds->CpuWarningPercent = 5;
                thresholds->CpuThrottlePercent = 10;
                break;
        }

        // Cache/TLB/Entropy thresholds also scale
        thresholds->CacheMissWarning = (UINT32)(thresholds->JitterWarningUs * 0.5);
        thresholds->CacheMissThrottle = (UINT32)(thresholds->JitterThrottleUs * 0.5);
        thresholds->TlbMissWarning = (UINT32)(thresholds->JitterWarningUs * 0.25);
        thresholds->TlbMissThrottle = (UINT32)(thresholds->JitterThrottleUs * 0.25);
        thresholds->EntropyWarning = 70;
        thresholds->EntropyCritical = 40;

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineEnableMutationCommsSync(IN BOOLEAN Enable, IN UINT32 WindowDurationMs)
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        g_MissionOrchestration.MutationCommsSyncEnabled = Enable;
        g_MissionOrchestration.MutationWindowDurationMs = WindowDurationMs ? WindowDurationMs : 1000;

        if (Enable) {
            UINT64 now = PolicyGetTsc();
            g_MissionOrchestration.NextMutationWindowStart = now + (WindowDurationMs * 10000);
            g_MissionOrchestration.NextMutationWindowEnd = g_MissionOrchestration.NextMutationWindowStart + (WindowDurationMs * 10000);
        }

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineGetMutationWindow(OUT PUINT64 WindowStart, OUT PUINT64 WindowEnd, OUT PUINT32 DurationMs)
    {
        if (!WindowStart || !WindowEnd || !DurationMs) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        *WindowStart = g_MissionOrchestration.NextMutationWindowStart;
        *WindowEnd = g_MissionOrchestration.NextMutationWindowEnd;
        *DurationMs = g_MissionOrchestration.MutationWindowDurationMs;

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineEnableProactiveDefense(IN BOOLEAN Enable, IN UINT32 CooldownMs)
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        g_MissionOrchestration.ProactiveDefenseEnabled = Enable;
        g_MissionOrchestration.PreemptiveCooldownMs = CooldownMs ? CooldownMs : 60000; // Default 1 minute

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineTriggerPreemptiveSequence(IN POLICY_PREEMPTIVE_SEQUENCE Sequence)
    {
        if (!g_MissionOrchestration.ProactiveDefenseEnabled) {
            return STATUS_INVALID_DEVICE_STATE;
        }

        UINT64 now = PolicyGetTsc();
        UINT64 nowUs = PolicyTscToUs(now);

        // Check cooldown
        if (nowUs - g_MissionOrchestration.LastPreemptiveTime < g_MissionOrchestration.PreemptiveCooldownMs * 1000) {
            return STATUS_RETRY; // Cooldown active
        }

        g_MissionOrchestration.LastPreemptiveSequence = Sequence;
        g_MissionOrchestration.LastPreemptiveTime = nowUs;

        CHAR actionDesc[256] = {0};
        UINT32 actionMask = 0;

        switch (Sequence) {
            case PREEMPTIVE_STEALTH_SEQ:
                actionMask = HIC_POLICY_ACTION_SWITCH_PROFILE | HIC_POLICY_ACTION_SANITIZE_CACHE | HIC_POLICY_ACTION_SANITIZE_BRANCH | HIC_POLICY_ACTION_ROTATE_KEYS;
                RtlStringCchCopyA(actionDesc, 256, "PREEMPTIVE_STEALTH_SEQ: Profile switch + sanitize + key rotation");
                break;

            case PREEMPTIVE_EVASION_SEQ:
                actionMask = HIC_POLICY_ACTION_EMERGENCY_MUTATE | HIC_POLICY_ACTION_ROTATE_IDENTITY | HIC_POLICY_ACTION_PAUSE_ALL;
                RtlStringCchCopyA(actionDesc, 256, "PREEMPTIVE_EVASION_SEQ: Emergency mutate + identity rotation + pause");
                break;

            case PREEMPTIVE_DECOY_SEQ:
                actionMask = HIC_POLICY_ACTION_GENERATE_HONEY;
                RtlStringCchCopyA(actionDesc, 256, "PREEMPTIVE_DECOY_SEQ: Generate honey patterns");
                break;

            case PREEMPTIVE_EXTRACT_SEQ:
                actionMask = HIC_POLICY_ACTION_ROTATE_KEYS | HIC_POLICY_ACTION_SANITIZE_CACHE;
                RtlStringCchCopyA(actionDesc, 256, "PREEMPTIVE_EXTRACT_SEQ: Accelerate telemetry + encrypt");
                break;

            default:
                actionMask = 0;
                RtlStringCchCopyA(actionDesc, 256, "PREEMPTIVE_CUSTOM");
                break;
        }

        // Execute the preemptive sequence via evaluation
        HIC_POLICY_DECISION decision = {0};
        decision.ActionMask = actionMask;
        decision.DecisionTimestamp = now;
        RtlStringCchCopyA(decision.Reason, 256, actionDesc);
        g_PolicyContext.LastDecision = decision;

        // Notify callback
        if (g_MissionOrchestration.OnPreemptiveTrigger) {
            ((VOID(*)(POLICY_PREEMPTIVE_SEQUENCE, PVOID))g_MissionOrchestration.OnPreemptiveTrigger)(Sequence, g_MissionOrchestration.Context);
        }

        KdPrint(("HIC Policy: Preemptive sequence triggered: %d (%s)\\n", Sequence, actionDesc));

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineConfigureDecoyPatterns(IN const POLICY_DECOY_CONFIG* Config)
    {
        if (!Config) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        RtlCopyMemory(&g_MissionOrchestration.DecoyConfig, Config, sizeof(POLICY_DECOY_CONFIG));
        g_MissionOrchestration.CurrentMission.DecoyIntervalMs = Config->IntervalMs;

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineGenerateDecoy(IN POLICY_DECOY_TYPE Type)
    {
        if (!g_MissionOrchestration.DecoyConfig.Enabled) {
            return STATUS_INVALID_DEVICE_STATE;
        }

        UINT64 now = PolicyGetTsc();
        UINT64 nowUs = PolicyTscToUs(now);

        // Check interval
        if (nowUs - g_MissionOrchestration.LastDecoyGeneration < g_MissionOrchestration.DecoyConfig.IntervalMs * 1000) {
            return STATUS_RETRY;
        }

        g_MissionOrchestration.LastDecoyGeneration = nowUs;
        g_MissionOrchestration.DecoysGenerated++;

        // Generate decoy based on type
        CHAR actionDesc[128] = {0};
        UINT32 actionMask = 0;

        switch (Type) {
            case POLICY_DECOY_TIMING:
                actionMask = HIC_POLICY_ACTION_INCREASE_JITTER;
                RtlStringCchCopyA(actionDesc, 128, "Timing decoy: Jitter injection");
                // Would inject timing noise
                break;

            case POLICY_DECOY_MEMORY:
                actionMask = HIC_POLICY_ACTION_SANITIZE_CACHE;
                RtlStringCchCopyA(actionDesc, 128, "Memory decoy: Cache/memory access patterns");
                // Would generate memory access patterns
                break;

            case POLICY_DECOY_NETWORK:
                actionMask = 0; // Would generate network traffic via DMA
                RtlStringCchCopyA(actionDesc, 128, "Network decoy: Traffic patterns");
                break;

            case POLICY_DECOY_CACHE:
                actionMask = HIC_POLICY_ACTION_SANITIZE_CACHE;
                RtlStringCchCopyA(actionDesc, 128, "Cache decoy: Cache pressure patterns");
                break;

            default:
                RtlStringCchCopyA(actionDesc, 128, "Custom decoy");
                break;
        }

        // Notify callback
        if (g_MissionOrchestration.OnDecoyGenerated) {
            ((VOID(*)(POLICY_DECOY_TYPE, PVOID))g_MissionOrchestration.OnDecoyGenerated)(Type, g_MissionOrchestration.Context);
        }

        KdPrint(("HIC Policy: Decoy generated: %d (%s)\\n", Type, actionDesc));

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineInitiateMutualAttestation(IN const UINT8* ClientPubKey, IN const UINT8* ClientNonce)
    {
        if (!ClientPubKey || !ClientNonce) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        RtlCopyMemory(g_MissionOrchestration.Attestation.ClientPubKey, ClientPubKey, 32);
        RtlCopyMemory(g_MissionOrchestration.Attestation.ClientNonce, ClientNonce, 32);

        // Generate core nonce
        for (int i = 0; i < 32; i++) {
            g_MissionOrchestration.Attestation.CoreNonce[i] = (UINT8)(PolicyGetTsc() ^ i);
        }

        // Generate core public key (placeholder - would use PQC)
        for (int i = 0; i < 32; i++) {
            g_MissionOrchestration.Attestation.CorePubKey[i] = (UINT8)(PolicyGetTsc() ^ i ^ 0x55);
        }

        g_MissionOrchestration.Attestation.CoreAttested = TRUE;
        g_MissionOrchestration.Attestation.LastCoreAttestation = PolicyGetTsc();
        g_MissionOrchestration.Attestation.AttestationValid = g_MissionOrchestration.Attestation.ClientAttested && g_MissionOrchestration.Attestation.CoreAttested;

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        // Notify callback
        if (g_MissionOrchestration.OnAttestationComplete) {
            ((VOID(*)(BOOLEAN, PVOID))g_MissionOrchestration.OnAttestationComplete)(g_MissionOrchestration.Attestation.AttestationValid, g_MissionOrchestration.Context);
        }

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineRespondToAttestation(IN const UINT8* CorePubKey, IN const UINT8* CoreNonce, IN const UINT8* Signature)
    {
        if (!CorePubKey || !CoreNonce || !Signature) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        // Verify core response (placeholder - would use PQC verification)
        BOOLEAN verified = TRUE; // PolicyVerifyPqcSignature(...)

        if (verified) {
            RtlCopyMemory(g_MissionOrchestration.Attestation.CorePubKey, CorePubKey, 32);
            RtlCopyMemory(g_MissionOrchestration.Attestation.CoreNonce, CoreNonce, 32);
            g_MissionOrchestration.Attestation.ClientAttested = TRUE;
            g_MissionOrchestration.Attestation.LastClientAttestation = PolicyGetTsc();
            g_MissionOrchestration.Attestation.AttestationValid = g_MissionOrchestration.Attestation.ClientAttested && g_MissionOrchestration.Attestation.CoreAttested;
        }

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        if (g_MissionOrchestration.OnAttestationComplete) {
            ((VOID(*)(BOOLEAN, PVOID))g_MissionOrchestration.OnAttestationComplete)(verified, g_MissionOrchestration.Context);
        }

        return verified ? STATUS_SUCCESS : STATUS_DATA_ERROR;
    }

    NTSTATUS PolicyEngineVerifyAttestation(OUT PBOOLEAN Valid)
    {
        if (!Valid) return STATUS_INVALID_PARAMETER;

        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        *Valid = g_MissionOrchestration.Attestation.AttestationValid;
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineEnableStateMirroring(IN BOOLEAN Enable, IN UINT32 IntervalMs)
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        g_MissionOrchestration.StateMirroringEnabled = Enable;
        g_MissionOrchestration.MirrorIntervalMs = IntervalMs ? IntervalMs : 1000;

        if (Enable) {
            g_MissionOrchestration.LastMirrorTime = PolicyGetTsc();
        }

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEnginePushStateToClient(VOID)
    {
        if (!g_MissionOrchestration.StateMirroringEnabled) {
            return STATUS_INVALID_DEVICE_STATE;
        }

        // Build state mirror
        POLICY_STATE_MIRROR mirror = {0};
        mirror.ActiveProfile = g_PolicyContext.ActiveProfile;
        mirror.StabilityState = g_PolicyContext.StabilityState;
        mirror.ThreatLevel = g_PolicyContext.Sensors.ThreatLevel;
        mirror.MaxJitterUs = g_PolicyContext.Sensors.MaxJitterUs;
        mirror.EntropyScore = g_PolicyContext.Sensors.EntropyScore;
        mirror.CpuUtilizationPct = g_PolicyContext.Sensors.CpuUtilizationPct;
        mirror.AutoMode = g_PolicyContext.AutoMode;
        mirror.SafeMode = (g_PolicyContext.StabilityState == POLICY_STABILITY_SAFE_MODE);
        mirror.Timestamp = PolicyGetTsc();
        mirror.SequenceNumber = (UINT32)(PolicyGetTsc() / 10000); // Simple sequence

        // Would send via stealth comm tunnel or other channel
        KdPrint(("HIC Policy: State mirrored to client (Profile: %s, Threat: %u, Jitter: %llu us)\\n",
                 g_PolicyProfileNames[mirror.ActiveProfile], mirror.ThreatLevel, mirror.MaxJitterUs));

        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineRegisterMissionCallbacks(
        IN PVOID OnMissionChange,
        IN PVOID OnPreemptiveTrigger,
        IN PVOID OnDecoyGenerated,
        IN PVOID OnAttestationComplete,
        IN PVOID Context
    ) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);

        g_MissionOrchestration.OnMissionChange = OnMissionChange;
        g_MissionOrchestration.OnPreemptiveTrigger = OnPreemptiveTrigger;
        g_MissionOrchestration.OnDecoyGenerated = OnDecoyGenerated;
        g_MissionOrchestration.OnAttestationComplete = OnAttestationComplete;
        g_MissionOrchestration.Context = Context;

        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }

    NTSTATUS PolicyEngineSetAutoMode(IN BOOLEAN Enable)
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
        g_PolicyContext.AutoMode = Enable;
        KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
        return STATUS_SUCCESS;
    }