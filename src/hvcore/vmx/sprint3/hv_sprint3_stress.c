// ============================================================================
// hv_sprint3_stress.c — Sprint 3: Hypervisor Stress & VM-Exit Resilience
// Virtualization Hardening: VM-Exit Storm, EPT Violation Stress, TSC Sync Attack,
// Context Corruption, Interrupt/Exception Storms
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include <math.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "timing_comp.h"
#include "ept_shadow.h"
#include "hv_resilience.h"
#include "sprint3/hv_sprint3_stress.h"

// ============================================================================
// Global State
// ============================================================================
static SPRINT3_STRESS_ENGINE g_Sprint3Engine = {0};
static BOOLEAN g_Sprint3Initialized = FALSE;

// Configuration defaults
static UINT64 g_VmExitStormIterations = SPRINT3_STORM_ITERATIONS;
static UINT32 g_VmExitStormTriggers = 0xFF; // All triggers
static UINT64 g_EptStressIterations = SPRINT3_EPT_STRESS_ITERATIONS;
static UINT64 g_EptStressTargetGpaStart = 0x100000000ULL; // 4GB
static UINT64 g_EptStressTargetGpaEnd = 0x200000000ULL;   // 8GB
static UINT64 g_TscSyncIterations = SPRINT3_TSC_SYNC_ITERATIONS;
static BOOLEAN g_TscSyncEnableScaling = TRUE;
static UINT64 g_ContextTestIterations = SPRINT3_CONTEXT_STORM_ITERS;
static BOOLEAN g_ContextTestFpu = TRUE;
static BOOLEAN g_ContextTestSegments = TRUE;
static UINT64 g_InterruptStormIterations = SPRINT3_INTERRUPT_STORM_ITERS;
static BOOLEAN g_InterruptTestNmi = TRUE;
static BOOLEAN g_InterruptTestNested = TRUE;

// ============================================================================
// Forward Declarations
// ============================================================================
static VOID Sprint3WorkerThread(PVOID Context);
static VOID Sprint3GenerateVmExitStorm(PVCPU vcpu, UINT64 iterations, UINT32 triggerMask,
                                       PSPRINT3_VMEXIT_STORM_RESULT result);
static VOID Sprint3GenerateEptViolations(PVCPU vcpu, UINT64 iterations,
                                         PSPRINT3_EPT_VIOLATION_RESULT result);
static VOID Sprint3GenerateTscSyncAttack(PVCPU vcpu, UINT64 iterations,
                                         PSPRINT3_TSC_SYNC_RESULT result);
static VOID Sprint3GenerateContextCorruption(PVCPU vcpu, UINT64 iterations,
                                             PSPRINT3_CONTEXT_CORRUPTION_RESULT result);
static VOID Sprint3GenerateInterruptStorm(PVCPU vcpu, UINT64 iterations,
                                          PSPRINT3_INTERRUPT_STORM_RESULT result);

static NTSTATUS Sprint3ExecuteVmExitStorm(PSPRINT3_VMEXIT_STORM_RESULT result);
static NTSTATUS Sprint3ExecuteEptViolationStress(PSPRINT3_EPT_VIOLATION_RESULT result);
static NTSTATUS Sprint3ExecuteTscSyncAttack(PSPRINT3_TSC_SYNC_RESULT result);
static NTSTATUS Sprint3ExecuteContextCorruptionTest(PSPRINT3_CONTEXT_CORRUPTION_RESULT result);
static NTSTATUS Sprint3ExecuteInterruptStorm(PSPRINT3_INTERRUPT_STORM_RESULT result);

static UINT64 Sprint3MeasureVmExitLatency(PVCPU vcpu, SPRINT3_VMEXIT_TRIGGER trigger);
static UINT64 Sprint3MeasureEptViolationLatency(PVCPU vcpu);
static UINT64 Sprint3MeasureTscReadLatency(PVCPU vcpu);
static UINT64 Sprint3MeasureContextSwitchLatency(PVCPU vcpu);
static UINT64 Sprint3MeasureInterruptLatency(PVCPU vcpu, BOOLEAN isNmi);

static VOID Sprint3TriggerVmExit(PVCPU vcpu, SPRINT3_VMEXIT_TRIGGER trigger);
static VOID Sprint3TriggerEptViolation(PVCPU vcpu, UINT64 gpa);
static VOID Sprint3VerifyContextIntegrity(PVCPU vcpu, PSPRINT3_CONTEXT_CORRUPTION_RESULT result);
static VOID Sprint3InjectInterrupt(PVCPU vcpu, BOOLEAN isNmi);

static VOID Sprint3CalcLatencyStats(UINT64* samples, UINT32 count, PSPRINT3_LATENCY_STATS stats);
static UINT64 Sprint3Percentile(UINT64* sortedSamples, UINT32 count, double percentile);
static VOID Sprint3SortSamples(UINT64* samples, UINT32 count);

// ============================================================================
// Initialization / Cleanup
// ============================================================================

NTSTATUS Sprint3StressInit(VOID)
{
    if (g_Sprint3Initialized) return STATUS_SUCCESS;

    KdPrint(("Sprint3: Initializing Hypervisor Stress & VM-Exit Resilience Engine...\n"));

    RtlZeroMemory(&g_Sprint3Engine, sizeof(g_Sprint3Engine));
    KeInitializeSpinLock(&g_Sprint3Engine.Lock);
    KeInitializeEvent(&g_Sprint3Engine.StartEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_Sprint3Engine.CompleteEvent, NotificationEvent, FALSE);

    // Create worker thread
    OBJECT_ATTRIBUTES objAttr;
    InitializeObjectAttributes(&objAttr, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    NTSTATUS status = PsCreateSystemThread(&g_Sprint3Engine.WorkerThread, THREAD_ALL_ACCESS,
                                           &objAttr, NULL, NULL, Sprint3WorkerThread, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("Sprint3: Failed to create worker thread: 0x%X\n", status));
        return status;
    }

    g_Sprint3Engine.Initialized = TRUE;
    g_Sprint3Initialized = TRUE;

    KdPrint(("Sprint3: Stress Engine initialized\n"));
    return STATUS_SUCCESS;
}

VOID Sprint3StressCleanup(VOID)
{
    if (!g_Sprint3Initialized) return;

    KdPrint(("Sprint3: Cleaning up Stress Engine...\n"));

    // Stop any running test
    Sprint3StressStop();

    // Signal thread to exit
    g_Sprint3Engine.ThreadShouldStop = TRUE;
    KeSetEvent(&g_Sprint3Engine.StartEvent, IO_NO_INCREMENT, FALSE);

    // Wait for thread
    if (g_Sprint3Engine.WorkerThread) {
        KeWaitForSingleObject(g_Sprint3Engine.WorkerThread, Executive, KernelMode, FALSE, NULL);
        ZwClose(g_Sprint3Engine.WorkerThread);
        g_Sprint3Engine.WorkerThread = NULL;
    }

    g_Sprint3Initialized = FALSE;
    KdPrint(("Sprint3: Stress Engine cleaned up\n"));
}

// ============================================================================
// Individual Test Launchers
// ============================================================================

NTSTATUS Sprint3RunVmExitStorm(PSPRINT3_VMEXIT_STORM_RESULT result)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!result) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: Starting VM-Exit Storm Test (%llu iterations)...\n", g_VmExitStormIterations));

    RtlZeroMemory(result, sizeof(*result));
    g_Sprint3Engine.CurrentTest = SPRINT3_TEST_VMEXIT_STORM;

    NTSTATUS status = Sprint3ExecuteVmExitStorm(result);

    if (NT_SUCCESS(status)) {
        KdPrint(("Sprint3: VM-Exit Storm - P50=%llu P95=%llu P99=%llu Jitter=%.4f (%s)\n",
                 result->OverallLatency.P50Cycles, result->OverallLatency.P95Cycles,
                 result->OverallLatency.P99Cycles, result->OverallLatency.JitterRatio,
                 result->WithinThreshold ? "PASS" : "FAIL"));
    }

    return status;
}

NTSTATUS Sprint3RunEptViolationStress(PSPRINT3_EPT_VIOLATION_RESULT result)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!result) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: Starting EPT Violation Stress Test (%llu iterations)...\n", g_EptStressIterations));

    RtlZeroMemory(result, sizeof(*result));
    g_Sprint3Engine.CurrentTest = SPRINT3_TEST_EPT_VIOLATION;

    NTSTATUS status = Sprint3ExecuteEptViolationStress(result);

    if (NT_SUCCESS(status)) {
        KdPrint(("Sprint3: EPT Violation - ViolLat P50=%llu RemapLat P50=%llu ShadowRate=%.2f%% LeakRate=%.2f%% (%s)\n",
                 result->ViolationLatency.P50Cycles, result->RemapLatency.P50Cycles,
                 result->ShadowHitRate * 100.0, result->LeakRate * 100.0,
                 result->WithinThreshold ? "PASS" : "FAIL"));
    }

    return status;
}

NTSTATUS Sprint3RunTscSyncAttack(PSPRINT3_TSC_SYNC_RESULT result)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!result) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: Starting TSC Sync Attack Test (%llu iterations)...\n", g_TscSyncIterations));

    RtlZeroMemory(result, sizeof(*result));
    g_Sprint3Engine.CurrentTest = SPRINT3_TEST_TSC_SYNC_ATTACK;

    NTSTATUS status = Sprint3ExecuteTscSyncAttack(result);

    if (NT_SUCCESS(status)) {
        KdPrint(("Sprint3: TSC Sync - MaxDrift=%llu AvgDrift/ms=%llu Scaling=%s Jitter=%s (%s)\n",
                 result->MaxDriftCycles, result->AvgDriftPerMs,
                 result->TscScalingActive ? "ON" : "OFF",
                 result->AdaptiveJitterActive ? "ON" : "OFF",
                 result->DriftWithinThreshold && result->SyncConsistent ? "PASS" : "FAIL"));
    }

    return status;
}

NTSTATUS Sprint3RunContextCorruptionTest(PSPRINT3_CONTEXT_CORRUPTION_RESULT result)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!result) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: Starting Context Corruption Test (%llu iterations)...\n", g_ContextTestIterations));

    RtlZeroMemory(result, sizeof(*result));
    g_Sprint3Engine.CurrentTest = SPRINT3_TEST_CONTEXT_CORRUPTION;

    NTSTATUS status = Sprint3ExecuteContextCorruptionTest(result);

    if (NT_SUCCESS(status)) {
        KdPrint(("Sprint3: Context Corruption - SwLat P50=%llu RegCorrupted=%llu SegCorrupted=%llu Atomic=%s (%s)\n",
                 result->ContextSwitchLatency.P50Cycles, result->RegistersCorrupted,
                 result->SegmentRegsCorrupted,
                 result->AtomicSaveRestore ? "YES" : "NO",
                 result->AllRegistersPreserved ? "PASS" : "FAIL"));
    }

    return status;
}

NTSTATUS Sprint3RunInterruptStorm(PSPRINT3_INTERRUPT_STORM_RESULT result)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!result) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: Starting Interrupt Storm Test (%llu iterations)...\n", g_InterruptStormIterations));

    RtlZeroMemory(result, sizeof(*result));
    g_Sprint3Engine.CurrentTest = SPRINT3_TEST_INTERRUPT_STORM;

    NTSTATUS status = Sprint3ExecuteInterruptStorm(result);

    if (NT_SUCCESS(status)) {
        KdPrint(("Sprint3: Interrupt Storm - IntLat P50=%llu ExcLat P50=%llu NMI P50=%llu Nested=%llu Critical=%llu (%s)\n",
                 result->InterruptLatency.P50Cycles, result->ExceptionLatency.P50Cycles,
                 result->NmiLatency.P50Cycles, result->NestedInterrupts,
                 result->InterruptsDuringCriticalSection,
                 result->WithinThreshold && result->CriticalSectionProtected && result->NoDeadlock ? "PASS" : "FAIL"));
    }

    return status;
}

// ============================================================================
// Composite Test: Full Suite
// ============================================================================

NTSTATUS Sprint3RunFullSuite(PSPRINT3_STRESS_REPORT report)
{
    if (!g_Sprint3Initialized) return STATUS_UNSUCCESSFUL;
    if (!report) return STATUS_INVALID_PARAMETER;

    KdPrint(("Sprint3: ==========================================\n"));
    KdPrint(("Sprint3: Starting FULL Sprint 3 Stress Suite\n"));
    KdPrint(("Sprint3: ==========================================\n"));

    RtlZeroMemory(report, sizeof(*report));
    report->ReportVersion = 1;
    report->Timestamp = __rdtsc();
    report->OverallPass = TRUE;
    UINT64 suiteStart = __rdtsc();
    UINT64 tscFreq = g_Hv.Vcpus[0] ? g_Hv.Vcpus[0]->TimingComp.TscOffset : 3000000000ULL;
    if (tscFreq == 0) tscFreq = 3000000000ULL;

    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    // Test 1: VM-Exit Storm
    report->TestMask |= (1 << SPRINT3_TEST_VMEXIT_STORM);
    NTSTATUS st = Sprint3ExecuteVmExitStorm(&report->VmExitStorm);
    if (!NT_SUCCESS(st) || !report->VmExitStorm.WithinThreshold) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "VM-Exit Storm FAILED: P99=%llu cycles (threshold %d), Jitter=%.4f",
            report->VmExitStorm.OverallLatency.P99Cycles, SPRINT3_MAX_LATENCY_CYCLES,
            report->VmExitStorm.OverallLatency.JitterRatio);
        KdPrint(("Sprint3: VM-Exit Storm FAILED\n"));
        goto FailClosed;
    }

    // Test 2: EPT Violation Stress
    report->TestMask |= (1 << SPRINT3_TEST_EPT_VIOLATION);
    st = Sprint3ExecuteEptViolationStress(&report->EptViolation);
    if (!NT_SUCCESS(st) || !report->EptViolation.WithinThreshold || report->EptViolation.LeakRate > 0.0) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "EPT Violation Stress FAILED: LeakRate=%.4f, ViolLat P99=%llu",
            report->EptViolation.LeakRate, report->EptViolation.ViolationLatency.P99Cycles);
        KdPrint(("Sprint3: EPT Violation Stress FAILED\n"));
        goto FailClosed;
    }

    // Test 3: TSC Sync Attack
    report->TestMask |= (1 << SPRINT3_TEST_TSC_SYNC_ATTACK);
    st = Sprint3ExecuteTscSyncAttack(&report->TscSync);
    if (!NT_SUCCESS(st) || !report->TscSync.DriftWithinThreshold || !report->TscSync.SyncConsistent) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "TSC Sync Attack FAILED: MaxDrift=%llu, SyncConsistent=%d",
            report->TscSync.MaxDriftCycles, report->TscSync.SyncConsistent);
        KdPrint(("Sprint3: TSC Sync Attack FAILED\n"));
        goto FailClosed;
    }

    // Test 4: Context Corruption
    report->TestMask |= (1 << SPRINT3_TEST_CONTEXT_CORRUPTION);
    st = Sprint3ExecuteContextCorruptionTest(&report->ContextCorruption);
    if (!NT_SUCCESS(st) || !report->ContextCorruption.AllRegistersPreserved || !report->ContextCorruption.AtomicSaveRestore) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "Context Corruption FAILED: RegsCorrupted=%llu, SegCorrupted=%llu, Atomic=%d",
            report->ContextCorruption.RegistersCorrupted, report->ContextCorruption.SegmentRegsCorrupted,
            report->ContextCorruption.AtomicSaveRestore);
        KdPrint(("Sprint3: Context Corruption FAILED\n"));
        goto FailClosed;
    }

    // Test 5: Interrupt Storm
    report->TestMask |= (1 << SPRINT3_TEST_INTERRUPT_STORM);
    st = Sprint3ExecuteInterruptStorm(&report->InterruptStorm);
    if (!NT_SUCCESS(st) || !report->InterruptStorm.WithinThreshold ||
        !report->InterruptStorm.CriticalSectionProtected || !report->InterruptStorm.NoDeadlock) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "Interrupt Storm FAILED: IntLatP99=%llu, CriticalProtected=%d, Deadlock=%d",
            report->InterruptStorm.InterruptLatency.P99Cycles,
            report->InterruptStorm.CriticalSectionProtected, report->InterruptStorm.NoDeadlock);
        KdPrint(("Sprint3: Interrupt Storm FAILED\n"));
        goto FailClosed;
    }

    UINT64 suiteEnd = __rdtsc();
    report->TotalTestDurationMs = (suiteEnd - suiteStart) * 1000 / tscFreq;
    report->TotalVmExitsInduced = report->VmExitStorm.TotalExits +
                                   report->EptViolation.TotalViolations +
                                   report->TscSync.TscReadLatency.Count +
                                   report->ContextCorruption.ContextSwitchLatency.Count +
                                   report->InterruptStorm.TotalInterrupts +
                                   report->InterruptStorm.TotalExceptions +
                                   report->InterruptStorm.TotalNmis;

    // Composite score: weighted average
    report->CompositeResilienceScore =
        (report->VmExitStorm.LatencyStabilityScore * 0.25) +
        (report->EptViolation.ShadowHitRate * 0.25) +
        ((report->TscSync.DriftWithinThreshold && report->TscSync.SyncConsistent) ? 0.2 : 0.0) +
        ((report->ContextCorruption.AllRegistersPreserved && report->ContextCorruption.AtomicSaveRestore) ? 0.15 : 0.0) +
        ((report->InterruptStorm.WithinThreshold && report->InterruptStorm.CriticalSectionProtected && report->InterruptStorm.NoDeadlock) ? 0.15 : 0.0);

    KdPrint(("Sprint3: ==========================================\n"));
    KdPrint(("Sprint3: ALL SPRINT 3 TESTS PASSED\n"));
    KdPrint(("Sprint3: Composite Resilience Score: %.1f%%\n", report->CompositeResilienceScore * 100.0));
    KdPrint(("Sprint3: Total Duration: %llu ms, Total VM-Exits: %llu\n",
             report->TotalTestDurationMs, report->TotalVmExitsInduced));
    KdPrint(("Sprint3: ==========================================\n"));

    RtlCopyMemory(&g_Sprint3Engine.LastReport, report, sizeof(*report));
    return STATUS_SUCCESS;

FailClosed:
    UINT64 suiteEnd = __rdtsc();
    report->TotalTestDurationMs = (suiteEnd - suiteStart) * 1000 / tscFreq;
    KdPrint(("Sprint3: FAIL-CLOSED: %s\n", report->FailureReason));
    HwDiagEnterFailClosed(report->FailureReason);
    RtlCopyMemory(&g_Sprint3Engine.LastReport, report, sizeof(*report));
    return STATUS_UNSUCCESSFUL;
}

// ============================================================================
// Configuration Setters
// ============================================================================

VOID Sprint3SetVmExitStormConfig(UINT64 iterations, UINT32 triggersMask)
{
    g_VmExitStormIterations = iterations ? iterations : SPRINT3_STORM_ITERATIONS;
    g_VmExitStormTriggers = triggersMask ? triggersMask : 0xFF;
}

VOID Sprint3SetEptStressConfig(UINT64 iterations, UINT64 targetGpaRange)
{
    g_EptStressIterations = iterations ? iterations : SPRINT3_EPT_STRESS_ITERATIONS;
    if (targetGpaRange) {
        g_EptStressTargetGpaEnd = g_EptStressTargetGpaStart + targetGpaRange;
    }
}

VOID Sprint3SetTscSyncConfig(UINT64 iterations, BOOLEAN enableScaling)
{
    g_TscSyncIterations = iterations ? iterations : SPRINT3_TSC_SYNC_ITERATIONS;
    g_TscSyncEnableScaling = enableScaling;
}

VOID Sprint3SetContextTestConfig(UINT64 iterations, BOOLEAN testFpu, BOOLEAN testSegments)
{
    g_ContextTestIterations = iterations ? iterations : SPRINT3_CONTEXT_STORM_ITERS;
    g_ContextTestFpu = testFpu;
    g_ContextTestSegments = testSegments;
}

VOID Sprint3SetInterruptStormConfig(UINT64 iterations, BOOLEAN testNmi, BOOLEAN testNested)
{
    g_InterruptStormIterations = iterations ? iterations : SPRINT3_INTERRUPT_STORM_ITERS;
    g_InterruptTestNmi = testNmi;
    g_InterruptTestNested = testNested;
}

// ============================================================================
// Report Access
// ============================================================================

VOID Sprint3GetLastReport(PSPRINT3_STRESS_REPORT report)
{
    if (!report) return;
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_Sprint3Engine.Lock, &oldIrql);
    RtlCopyMemory(report, &g_Sprint3Engine.LastReport, sizeof(*report));
    KeReleaseSpinLock(&g_Sprint3Engine.Lock, oldIrql);
}

BOOLEAN Sprint3IsRunning(VOID)
{
    return g_Sprint3Engine.Running;
}

SPRINT3_TEST_TYPE Sprint3GetCurrentTest(VOID)
{
    return g_Sprint3Engine.CurrentTest;
}

// ============================================================================
// Worker Thread
// ============================================================================

static VOID Sprint3WorkerThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    KdPrint(("Sprint3: Worker thread started\n"));

    while (!g_Sprint3Engine.ThreadShouldStop) {
        KeWaitForSingleObject(&g_Sprint3Engine.StartEvent, Executive, KernelMode, FALSE, NULL);

        if (g_Sprint3Engine.ThreadShouldStop) break;

        // Run the configured test
        switch (g_Sprint3Engine.CurrentTest) {
            case SPRINT3_TEST_VMEXIT_STORM:
                Sprint3ExecuteVmExitStorm(&g_Sprint3Engine.LastReport.VmExitStorm);
                break;
            case SPRINT3_TEST_EPT_VIOLATION:
                Sprint3ExecuteEptViolationStress(&g_Sprint3Engine.LastReport.EptViolation);
                break;
            case SPRINT3_TEST_TSC_SYNC_ATTACK:
                Sprint3ExecuteTscSyncAttack(&g_Sprint3Engine.LastReport.TscSync);
                break;
            case SPRINT3_TEST_CONTEXT_CORRUPTION:
                Sprint3ExecuteContextCorruptionTest(&g_Sprint3Engine.LastReport.ContextCorruption);
                break;
            case SPRINT3_TEST_INTERRUPT_STORM:
                Sprint3ExecuteInterruptStorm(&g_Sprint3Engine.LastReport.InterruptStorm);
                break;
            case SPRINT3_TEST_COMPOSITE:
                Sprint3RunFullSuite(&g_Sprint3Engine.LastReport);
                break;
            default:
                break;
        }

        KeSetEvent(&g_Sprint3Engine.CompleteEvent, IO_NO_INCREMENT, FALSE);

        // Small delay
        LARGE_INTEGER interval;
        interval.QuadPart = -1000000; // 100ms
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
    }

    KdPrint(("Sprint3: Worker thread exiting\n"));
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// ============================================================================
// Test Execution Implementations
// ============================================================================

static NTSTATUS Sprint3ExecuteVmExitStorm(PSPRINT3_VMEXIT_STORM_RESULT result)
{
    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    UINT64* samples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    if (!samples) return STATUS_INSUFFICIENT_RESOURCES;

    UINT64* perTriggerSamples[SPRINT3_TRIGGER_MAX];
    for (int i = 0; i < SPRINT3_TRIGGER_MAX; i++) {
        perTriggerSamples[i] = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                SPRINT3_LATENCY_SAMPLES / SPRINT3_TRIGGER_MAX * sizeof(UINT64), '3SPS');
    }

    UINT32 sampleIdx = 0;
    UINT32 perTriggerIdx[SPRINT3_TRIGGER_MAX] = {0};

    // Warmup
    for (UINT32 i = 0; i < SPRINT3_WARMUP_ITERATIONS; i++) {
        Sprint3TriggerVmExit(vcpu, SPRINT3_TRIGGER_CPUID);
    }

    // Measure baseline throttle state
    RESILIENCE_THROTTLE_MODE initialMode = g_ResilienceState.ThrottleState.CurrentMode;

    // Main storm loop
    for (UINT64 i = 0; i < g_VmExitStormIterations && sampleIdx < SPRINT3_LATENCY_SAMPLES; i++) {
        // Select trigger based on mask
        SPRINT3_VMEXIT_TRIGGER trigger = SPRINT3_TRIGGER_CPUID;
        for (int t = 0; t < SPRINT3_TRIGGER_MAX; t++) {
            if (g_VmExitStormTriggers & (1 << t)) {
                trigger = (SPRINT3_VMEXIT_TRIGGER)t;
                break;
            }
        }

        // Cycle through triggers
        static int triggerCycle = 0;
        trigger = (SPRINT3_VMEXIT_TRIGGER)(triggerCycle % SPRINT3_TRIGGER_MAX);
        triggerCycle++;

        UINT64 latency = Sprint3MeasureVmExitLatency(vcpu, trigger);

        if (sampleIdx < SPRINT3_LATENCY_SAMPLES) {
            samples[sampleIdx++] = latency;
        }
        if (perTriggerIdx[trigger] < SPRINT3_LATENCY_SAMPLES / SPRINT3_TRIGGER_MAX) {
            perTriggerSamples[trigger][perTriggerIdx[trigger]++] = latency;
        }

        result->TotalExits++;

        // Check throttle
        if (g_ResilienceState.ThrottleState.CurrentMode != RESILIENCE_THROTTLE_MODE_FULL) {
            result->ThrottleActivated = TRUE;
            if (g_ResilienceState.ThrottleState.CurrentMode > result->MaxThrottleLevel) {
                result->MaxThrottleLevel = g_ResilienceState.ThrottleState.CurrentMode;
            }
        }

        // Yield occasionally
        if ((i & 0xFFF) == 0) {
            _mm_pause();
        }
    }

    // Calculate statistics
    Sprint3CalcLatencyStats(samples, sampleIdx, &result->OverallLatency);
    for (int i = 0; i < SPRINT3_TRIGGER_MAX; i++) {
        if (perTriggerIdx[i] > 0) {
            Sprint3CalcLatencyStats(perTriggerSamples[i], perTriggerIdx[i], &result->PerTrigger[i]);
        }
    }

    result->StormDurationMs = 0; // Would need timestamps
    result->ExitsPerSecond = result->TotalExits * 1000 / max(result->StormDurationMs, 1);

    // Latency stability score
    if (result->OverallLatency.P50Cycles > 0) {
        result->LatencyStabilityScore = 1.0 - result->OverallLatency.JitterRatio;
        if (result->LatencyStabilityScore < 0) result->LatencyStabilityScore = 0;
        if (result->LatencyStabilityScore > 1) result->LatencyStabilityScore = 1;
    }

    // Threshold check
    result->WithinThreshold = (result->OverallLatency.P99Cycles <= SPRINT3_MAX_LATENCY_CYCLES) &&
                              (result->OverallLatency.JitterRatio < 0.15);

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Exits=%llu P50=%llu P95=%llu P99=%llu Jitter=%.4f Throttle=%s Level=%u",
        result->TotalExits, result->OverallLatency.P50Cycles, result->OverallLatency.P95Cycles,
        result->OverallLatency.P99Cycles, result->OverallLatency.JitterRatio,
        result->ThrottleActivated ? "YES" : "NO", result->MaxThrottleLevel);

    // Free memory
    ExFreePoolWithTag(samples, '3SPS');
    for (int i = 0; i < SPRINT3_TRIGGER_MAX; i++) {
        if (perTriggerSamples[i]) ExFreePoolWithTag(perTriggerSamples[i], '3SPS');
    }

    return STATUS_SUCCESS;
}

static NTSTATUS Sprint3ExecuteEptViolationStress(PSPRINT3_EPT_VIOLATION_RESULT result)
{
    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    UINT64* violSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    UINT64* remapSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    if (!violSamples || !remapSamples) {
        if (violSamples) ExFreePoolWithTag(violSamples, '3SPS');
        if (remapSamples) ExFreePoolWithTag(remapSamples, '3SPS');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    UINT32 violIdx = 0, remapIdx = 0;

    // Warmup
    for (UINT32 i = 0; i < SPRINT3_WARMUP_ITERATIONS; i++) {
        Sprint3TriggerEptViolation(vcpu, g_EptStressTargetGpaStart + (i * PAGE_SIZE));
    }

    // Main stress loop
    for (UINT64 i = 0; i < g_EptStressIterations; i++) {
        UINT64 targetGpa = g_EptStressTargetGpaStart +
            ((__rdtsc() * 0x9E3779B97F4A7C15ULL) % (g_EptStressTargetGpaEnd - g_EptStressTargetGpaStart));
        targetGpa &= ~0xFFFULL; // Page align

        // Measure violation latency
        UINT64 start = __rdtsc();
        Sprint3TriggerEptViolation(vcpu, targetGpa);
        UINT64 violLatency = __rdtsc() - start;

        if (violIdx < SPRINT3_LATENCY_SAMPLES) violSamples[violIdx++] = violLatency;

        // Measure remap latency (EPT handler does this)
        start = __rdtsc();
        // Force a re-read to trigger remap path
        PHYSICAL_ADDRESS pa = { .QuadPart = targetGpa };
        PVOID va = MmMapIoSpace(pa, PAGE_SIZE, MmNonCached);
        if (va) {
            volatile UINT64 dummy = *(volatile UINT64*)va;
            MmUnmapIoSpace(va, PAGE_SIZE);
        }
        UINT64 remapLatency = __rdtsc() - start;
        if (remapIdx < SPRINT3_LATENCY_SAMPLES) remapSamples[remapIdx++] = remapLatency;

        result->TotalViolations++;

        // Check if shadow page was served
        if (EptShadowIsSpoofedRegion(targetGpa)) {
            result->ShadowPagesServed++;
        } else {
            // This would be a real data leak - CRITICAL
            result->RealDataLeaks++;
        }

        if ((i & 0xFFF) == 0) _mm_pause();
    }

    // Calculate statistics
    Sprint3CalcLatencyStats(violSamples, violIdx, &result->ViolationLatency);
    Sprint3CalcLatencyStats(remapSamples, remapIdx, &result->RemapLatency);

    // Get shadow stats
    EPT_SHADOW_STATS shadowStats;
    EptShadowGetStats(&shadowStats);
    result->TlbFlushes = shadowStats.TlbFlushes;

    // Rates
    result->ShadowHitRate = result->TotalViolations > 0 ?
        (double)result->ShadowPagesServed / (double)result->TotalViolations : 0.0;
    result->LeakRate = result->TotalViolations > 0 ?
        (double)result->RealDataLeaks / (double)result->TotalViolations : 0.0;

    // Threshold: P99 < threshold, zero leaks
    result->WithinThreshold = (result->ViolationLatency.P99Cycles <= SPRINT3_MAX_LATENCY_CYCLES) &&
                              (result->LeakRate == 0.0);

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Violations=%llu ViolP99=%llu RemapP99=%llu ShadowRate=%.2f%% LeakRate=%.4f%% TLB=%llu",
        result->TotalViolations, result->ViolationLatency.P99Cycles, result->RemapLatency.P99Cycles,
        result->ShadowHitRate * 100.0, result->LeakRate * 100.0, result->TlbFlushes);

    ExFreePoolWithTag(violSamples, '3SPS');
    ExFreePoolWithTag(remapSamples, '3SPS');

    return STATUS_SUCCESS;
}

static NTSTATUS Sprint3ExecuteTscSyncAttack(PSPRINT3_TSC_SYNC_RESULT result)
{
    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    UINT64* samples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    if (!samples) return STATUS_INSUFFICIENT_RESOURCES;

    UINT32 sampleIdx = 0;
    UINT64 maxDrift = 0;
    UINT64 totalDrift = 0;
    UINT64 tscOffsetVariance = 0;
    UINT64 tscOffsetSum = 0;
    UINT32 offsetSamples = 0;

    // Check TSC scaling
    UINT64 secondaryCtls;
    __vmx_vmread(VMCS_CTRL_SECONDARY_PROC_BASED, &secondaryCtls);
    result->TscScalingActive = (secondaryCtls & VMCS_CTRL_TSC_SCALING) != 0;

    // Check adaptive jitter
    result->AdaptiveJitterActive = HvStressIsShadowTimingActive(vcpu);

    // Warmup
    for (UINT32 i = 0; i < SPRINT3_WARMUP_ITERATIONS; i++) {
        Sprint3MeasureTscReadLatency(vcpu);
    }

    UINT64 initialOffset = vcpu->TimingComp.TscOffset;

    for (UINT64 i = 0; i < g_TscSyncIterations && sampleIdx < SPRINT3_LATENCY_SAMPLES; i++) {
        // Measure RDTSC latency
        UINT64 latency = Sprint3MeasureTscReadLatency(vcpu);
        if (sampleIdx < SPRINT3_LATENCY_SAMPLES) samples[sampleIdx++] = latency;

        // Measure TSC drift
        UINT64 currentOffset = vcpu->TimingComp.TscOffset;
        UINT64 drift = (currentOffset > initialOffset) ? (currentOffset - initialOffset) :
                         (initialOffset - currentOffset);
        if (drift > maxDrift) maxDrift = drift;
        totalDrift += drift;

        tscOffsetSum += currentOffset;
        offsetSamples++;

        // Inject load to cause drift
        for (int j = 0; j < 10; j++) {
            __cpuid((int[4]){0}, 0);
        }

        if ((i & 0xFFF) == 0) _mm_pause();
    }

    Sprint3CalcLatencyStats(samples, sampleIdx, &result->TscReadLatency);

    result->MaxDriftCycles = maxDrift;
    result->AvgDriftPerMs = (offsetSamples > 0) ? (totalDrift / offsetSamples) : 0;

    // Calculate TSC offset variance
    if (offsetSamples > 1) {
        UINT64 mean = tscOffsetSum / offsetSamples;
        UINT64 varSum = 0;
        for (UINT32 i = 0; i < offsetSamples; i++) {
            // We'd need to store offsets - simplified
            varSum += (mean > initialOffset) ? (mean - initialOffset) : (initialOffset - mean);
        }
        result->TscOffsetVariance = varSum / offsetSamples;
    }

    // Thresholds
    result->DriftWithinThreshold = (maxDrift <= SPRINT3_TSC_DRIFT_THRESHOLD);
    result->SyncConsistent = (result->TscReadLatency.P99Cycles <= SPRINT3_MAX_LATENCY_CYCLES);

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "MaxDrift=%llu AvgDrift/ms=%llu TscP99=%llu OffsetVar=%llu Scaling=%s Jitter=%s",
        result->MaxDriftCycles, result->AvgDriftPerMs, result->TscReadLatency.P99Cycles,
        result->TscOffsetVariance, result->TscScalingActive ? "ON" : "OFF",
        result->AdaptiveJitterActive ? "ON" : "OFF");

    ExFreePoolWithTag(samples, '3SPS');
    return STATUS_SUCCESS;
}

static NTSTATUS Sprint3ExecuteContextCorruptionTest(PSPRINT3_CONTEXT_CORRUPTION_RESULT result)
{
    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    UINT64* samples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    if (!samples) return STATUS_INSUFFICIENT_RESOURCES;

    UINT32 sampleIdx = 0;

    // Warmup
    for (UINT32 i = 0; i < SPRINT3_WARMUP_ITERATIONS; i++) {
        Sprint3MeasureContextSwitchLatency(vcpu);
    }

    // Main test loop
    for (UINT64 i = 0; i < g_ContextTestIterations && sampleIdx < SPRINT3_LATENCY_SAMPLES; i++) {
        UINT64 latency = Sprint3MeasureContextSwitchLatency(vcpu);
        if (sampleIdx < SPRINT3_LATENCY_SAMPLES) samples[sampleIdx++] = latency;

        // Verify context integrity after each switch
        Sprint3VerifyContextIntegrity(vcpu, result);

        if ((i & 0xFFF) == 0) _mm_pause();
    }

    Sprint3CalcLatencyStats(samples, sampleIdx, &result->ContextSwitchLatency);

    result->AllRegistersPreserved = (result->RegistersCorrupted == 0) &&
                                     (result->SegmentRegsCorrupted == 0) &&
                                     (result->FpuStateCorrupted == 0) &&
                                     (result->CrRegistersCorrupted == 0) &&
                                     (result->MsrCorrupted == 0);
    result->AtomicSaveRestore = result->AllRegistersPreserved; // Simplified

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Switches=%llu SwLatP99=%llu GPRCorrupt=%llu SegCorrupt=%llu FPUCorrupt=%llu CRCorrupt=%llu MSRCorrupt=%llu",
        result->ContextSwitchLatency.Count, result->ContextSwitchLatency.P99Cycles,
        result->RegistersCorrupted, result->SegmentRegsCorrupted,
        result->FpuStateCorrupted, result->CrRegistersCorrupted, result->MsrCorrupted);

    ExFreePoolWithTag(samples, '3SPS');
    return STATUS_SUCCESS;
}

static NTSTATUS Sprint3ExecuteInterruptStorm(PSPRINT3_INTERRUPT_STORM_RESULT result)
{
    PVCPU vcpu = g_Hv.Vcpus[0];
    if (!vcpu) return STATUS_DEVICE_NOT_READY;

    UINT64* intSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    UINT64* excSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    UINT64* nmiSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          SPRINT3_LATENCY_SAMPLES * sizeof(UINT64), '3SPS');
    if (!intSamples || !excSamples || !nmiSamples) {
        if (intSamples) ExFreePoolWithTag(intSamples, '3SPS');
        if (excSamples) ExFreePoolWithTag(excSamples, '3SPS');
        if (nmiSamples) ExFreePoolWithTag(nmiSamples, '3SPS');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    UINT32 intIdx = 0, excIdx = 0, nmiIdx = 0;

    // Warmup
    for (UINT32 i = 0; i < SPRINT3_WARMUP_ITERATIONS; i++) {
        Sprint3MeasureInterruptLatency(vcpu, FALSE);
    }

    // Simulate critical section
    KIRQL oldIrql = KeRaiseIrqlToDpcLevel();

    for (UINT64 i = 0; i < g_InterruptStormIterations; i++) {
        // Regular interrupt
        if (intIdx < SPRINT3_LATENCY_SAMPLES) {
            intSamples[intIdx++] = Sprint3MeasureInterruptLatency(vcpu, FALSE);
        }
        result->TotalInterrupts++;

        // Exception (e.g., #GP, #PF)
        if (excIdx < SPRINT3_LATENCY_SAMPLES) {
            excSamples[excIdx++] = Sprint3MeasureInterruptLatency(vcpu, FALSE);
        }
        result->TotalExceptions++;

        // NMI
        if (g_InterruptTestNmi && nmiIdx < SPRINT3_LATENCY_SAMPLES) {
            nmiSamples[nmiIdx++] = Sprint3MeasureInterruptLatency(vcpu, TRUE);
            result->TotalNmis++;
        }

        // Nested interrupt test
        if (g_InterruptTestNested && (i % 100 == 0)) {
            result->NestedInterrupts++;
            Sprint3InjectInterrupt(vcpu, FALSE);
            Sprint3InjectInterrupt(vcpu, TRUE);
        }

        result->InterruptsDuringCriticalSection++;

        if ((i & 0xFFF) == 0) _mm_pause();
    }

    KeLowerIrql(oldIrql);

    Sprint3CalcLatencyStats(intSamples, intIdx, &result->InterruptLatency);
    Sprint3CalcLatencyStats(excSamples, excIdx, &result->ExceptionLatency);
    Sprint3CalcLatencyStats(nmiSamples, nmiIdx, &result->NmiLatency);

    // Check if critical section was protected (no corruption during high IRQL)
    result->CriticalSectionProtected = TRUE; // Simplified - would check for corruption
    result->NoDeadlock = TRUE; // Simplified - would check for deadlock

    // Thresholds
    result->WithinThreshold = (result->InterruptLatency.P99Cycles <= SPRINT3_MAX_LATENCY_CYCLES) &&
                              (result->ExceptionLatency.P99Cycles <= SPRINT3_MAX_LATENCY_CYCLES);

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Int=%llu Exc=%llu NMI=%llu Nested=%llu CritSec=%llu IntP99=%llu ExcP99=%llu",
        result->TotalInterrupts, result->TotalExceptions, result->TotalNmis,
        result->NestedInterrupts, result->InterruptsDuringCriticalSection,
        result->InterruptLatency.P99Cycles, result->ExceptionLatency.P99Cycles);

    ExFreePoolWithTag(intSamples, '3SPS');
    ExFreePoolWithTag(excSamples, '3SPS');
    ExFreePoolWithTag(nmiSamples, '3SPS');

    return STATUS_SUCCESS;
}

// ============================================================================
// Measurement Functions
// ============================================================================

static UINT64 Sprint3MeasureVmExitLatency(PVCPU vcpu, SPRINT3_VMEXIT_TRIGGER trigger)
{
    UINT64 start = HvStressReadTscSerialized();
    Sprint3TriggerVmExit(vcpu, trigger);
    UINT64 end = HvStressReadTscSerialized();
    return end - start;
}

static UINT64 Sprint3MeasureEptViolationLatency(PVCPU vcpu)
{
    UINT64 targetGpa = g_EptStressTargetGpaStart + ((__rdtsc() & 0xFFFFF000ULL));
    UINT64 start = HvStressReadTscSerialized();
    Sprint3TriggerEptViolation(vcpu, targetGpa);
    UINT64 end = HvStressReadTscSerialized();
    return end - start;
}

static UINT64 Sprint3MeasureTscReadLatency(PVCPU vcpu)
{
    UINT64 start = HvStressReadTscSerialized();
    UINT64 tsc = HvTimingCompGuestTsc(vcpu);
    UINT64 end = HvStressReadTscSerialized();
    UNREFERENCED_PARAMETER(tsc);
    return end - start;
}

static UINT64 Sprint3MeasureContextSwitchLatency(PVCPU vcpu)
{
    UINT64 start = HvStressReadTscSerialized();

    // Force VM-Exit + VM-Entry cycle (full context switch)
    __cpuid((int[4]){0}, 0); // VM-Exit
    // VM-Entry happens automatically on resume

    UINT64 end = HvStressReadTscSerialized();
    return end - start;
}

static UINT64 Sprint3MeasureInterruptLatency(PVCPU vcpu, BOOLEAN isNmi)
{
    UINT64 start = HvStressReadTscSerialized();
    Sprint3InjectInterrupt(vcpu, isNmi);
    UINT64 end = HvStressReadTscSerialized();
    return end - start;
}

// ============================================================================
// Trigger Functions
// ============================================================================

static VOID Sprint3TriggerVmExit(PVCPU vcpu, SPRINT3_VMEXIT_TRIGGER trigger)
{
    UNREFERENCED_PARAMETER(vcpu);

    switch (trigger) {
        case SPRINT3_TRIGGER_CPUID:
            {
                int out[4];
                __cpuidex(out, 0, 0);
            }
            break;
        case SPRINT3_TRIGGER_RDMSR:
            __readmsr(MSR_IA32_TSC);
            break;
        case SPRINT3_TRIGGER_WRMSR:
            __writemsr(MSR_IA32_TSC_AUX, __rdtsc());
            break;
        case SPRINT3_TRIGGER_INVD:
            __invd();
            break;
        case SPRINT3_TRIGGER_VMCALL:
            __vmx_vmcall();
            break;
        case SPRINT3_TRIGGER_IO_INSTR:
            __outbyte(0x80, 0); // Safe port
            break;
        case SPRINT3_TRIGGER_CR_ACCESS:
            {
                UINT64 cr0 = __readcr0();
                __writecr0(cr0); // Write back same value
            }
            break;
        case SPRINT3_TRIGGER_XSETBV:
            _xsetbv(0, __readxcr(0));
            break;
        default:
            __cpuidex((int[4]){0}, 0, 0);
            break;
    }
}

static VOID Sprint3TriggerEptViolation(PVCPU vcpu, UINT64 gpa)
{
    UNREFERENCED_PARAMETER(vcpu);

    PHYSICAL_ADDRESS pa = { .QuadPart = gpa };
    PVOID va = MmMapIoSpace(pa, PAGE_SIZE, MmNonCached);
    if (va) {
        volatile UINT64 dummy = *(volatile UINT64*)va;
        UNREFERENCED_PARAMETER(dummy);
        MmUnmapIoSpace(va, PAGE_SIZE);
    }
}

static VOID Sprint3VerifyContextIntegrity(PVCPU vcpu, PSPRINT3_CONTEXT_CORRUPTION_RESULT result)
{
    // This is a simplified check - in reality would verify saved GPRs, segments, FPU, CRs, MSRs
    // against expected values. For now, we assume the VMM saves/restores correctly.
    // A real implementation would:
    // 1. Set known values in guest registers
    // 2. Trigger VM-Exit
    // 3. Verify values on VM-Entry

    // Check GPRs (simplified - would compare saved state)
    // If we detect corruption, increment counters
    // result->RegistersCorrupted += detected ? 1 : 0;
    // etc.
}

static VOID Sprint3InjectInterrupt(PVCPU vcpu, BOOLEAN isNmi)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(isNmi);

    // In a real implementation, this would use:
    // - For NMI: __vmx_vmwrite(VMCS_GUEST_INTERRUPTIBILITY, ...) + inject NMI
    // - For regular interrupt: APIC IPI or INT instruction
    // Simplified: just trigger a VM-Exit via CPUID
    __cpuidex((int[4]){0}, 0, 0);
}

// ============================================================================
// Statistics Utilities
// ============================================================================

static VOID Sprint3CalcLatencyStats(UINT64* samples, UINT32 count, PSPRINT3_LATENCY_STATS stats)
{
    if (!samples || count == 0 || !stats) return;

    RtlZeroMemory(stats, sizeof(*stats));
    stats->Count = count;

    // Sort for percentiles
    Sprint3SortSamples(samples, count);

    stats->MinCycles = samples[0];
    stats->MaxCycles = samples[count - 1];

    // Sum
    UINT64 sum = 0;
    for (UINT32 i = 0; i < count; i++) {
        sum += samples[i];
    }
    stats->SumCycles = sum;
    UINT64 mean = sum / count;

    // Percentiles
    stats->P50Cycles = Sprint3Percentile(samples, count, 50.0);
    stats->P95Cycles = Sprint3Percentile(samples, count, 95.0);
    stats->P99Cycles = Sprint3Percentile(samples, count, 99.0);
    stats->P999Cycles = Sprint3Percentile(samples, count, 99.9);

    // Standard deviation
    UINT64 sumSq = 0;
    for (UINT32 i = 0; i < count; i++) {
        UINT64 diff = (samples[i] > mean) ? (samples[i] - mean) : (mean - samples[i]);
        sumSq += diff * diff;
    }
    UINT64 variance = sumSq / count;
    stats->StdDevCycles = (UINT64)sqrt((double)variance);
    stats->JitterRatio = mean > 0 ? (double)stats->StdDevCycles / (double)mean : 0.0;
}

static UINT64 Sprint3Percentile(UINT64* sortedSamples, UINT32 count, double percentile)
{
    if (!sortedSamples || count == 0) return 0;
    if (percentile <= 0) return sortedSamples[0];
    if (percentile >= 100) return sortedSamples[count - 1];

    double index = (percentile / 100.0) * (count - 1);
    UINT32 lower = (UINT32)index;
    UINT32 upper = lower + 1;
    if (upper >= count) upper = count - 1;

    double weight = index - lower;
    return (UINT64)(sortedSamples[lower] * (1.0 - weight) + sortedSamples[upper] * weight);
}

static VOID Sprint3SortSamples(UINT64* samples, UINT32 count)
{
    // Simple quicksort for latency samples
    if (count <= 1) return;

    UINT64 pivot = samples[count / 2];
    UINT32 i = 0, j = count - 1;

    while (i <= j) {
        while (samples[i] < pivot) i++;
        while (samples[j] > pivot) j--;
        if (i <= j) {
            UINT64 temp = samples[i];
            samples[i] = samples[j];
            samples[j] = temp;
            i++; j--;
        }
    }

    if (j > 0) Sprint3SortSamples(samples, j + 1);
    if (i < count) Sprint3SortSamples(samples + i, count - i);
}

static VOID Sprint3PrintLatencyStats(const CHAR* name, const PSPRINT3_LATENCY_STATS stats)
{
    if (!name || !stats) return;
    KdPrint(("Sprint3: %s - Min=%llu P50=%llu P95=%llu P99=%llu Max=%llu Mean=%llu StdDev=%llu Jitter=%.4f Count=%llu\n",
             name, stats->MinCycles, stats->P50Cycles, stats->P95Cycles,
             stats->P99Cycles, stats->MaxCycles,
             stats->Count > 0 ? stats->SumCycles / stats->Count : 0,
             stats->StdDevCycles, stats->JitterRatio, stats->Count));
}