// ============================================================================
// hvstress.cpp — Automated Stress Test & Regression Suite for HvCore (P5d)
// ============================================================================
#include "hvcontrol.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

// ============================================================================
// Stress Test Configuration
// ============================================================================
#define STRESS_TEST_DURATION_SEC 60
#define STRESS_WORKER_THREADS 8
#define STRESS_MEMORY_GB 4
#define STRESS_CPU_ITERATIONS 10000000

// ============================================================================
// Test Results
// ============================================================================
typedef struct _STRESS_TEST_RESULT {
    BOOLEAN Passed;
    double DurationSec;
    double AvgVmExitRate;
    double PeakVmExitRate;
    double AvgVmInstrLatencyUs;
    double PeakVmInstrLatencyUs;
    double AvgEptViolationLatencyUs;
    double PeakEptViolationLatencyUs;
    double AvgNestedEntryLatencyUs;
    double PeakNestedEntryLatencyUs;
    int64_t MaxTscDrift;
    uint64_t ThresholdViolations;
    uint64_t AutoDisableTriggered;
    char FailureReason[256];
} STRESS_TEST_RESULT, *PSTRESS_TEST_RESULT;

// ============================================================================
// Global State
// ============================================================================
HvControl::Controller g_controller;
HvControl::Telemetry g_telemetry;
volatile BOOLEAN g_stopWorkers = FALSE;
STRESS_TEST_RESULT g_result = {0};

// ============================================================================
// Worker Threads
// ============================================================================
DWORD WINAPI CpuStressWorker(LPVOID param) {
    UNREFERENCED_PARAMETER(param);
    
    volatile double sink = 0.0;
    uint64_t iterations = 0;
    
    while (!g_stopWorkers) {
        // CPU-intensive work: floating point math
        for (uint64_t i = 0; i < 10000; i++) {
            sink += sin((double)i) * cos((double)i);
            sink += sqrt((double)i + 1.0);
            sink += log((double)i + 2.0);
        }
        iterations += 10000;
        
        // Yield occasionally
        if ((iterations & 0xFFFF) == 0) {
            SwitchToThread();
        }
    }
    
    return 0;
}

DWORD WINAPI MemoryStressWorker(LPVOID param) {
    UNREFERENCED_PARAMETER(param);
    
    // Allocate memory and touch it
    const size_t chunkSize = 64 * 1024 * 1024; // 64MB chunks
    const size_t numChunks = (STRESS_MEMORY_GB * 1024 * 1024 * 1024) / chunkSize;
    
    void** chunks = (void**)malloc(numChunks * sizeof(void*));
    if (!chunks) return 1;
    
    for (size_t i = 0; i < numChunks; i++) {
        chunks[i] = VirtualAlloc(NULL, chunkSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (chunks[i]) {
            // Touch pages to force commitment
            volatile char* p = (volatile char*)chunks[i];
            for (size_t j = 0; j < chunkSize; j += 4096) {
                p[j] = (char)(i + j);
            }
        }
    }
    
    // Keep memory allocated and periodically touch it
    while (!g_stopWorkers) {
        for (size_t i = 0; i < numChunks; i++) {
            if (chunks[i]) {
                volatile char* p = (volatile char*)chunks[i];
                for (size_t j = 0; j < chunkSize; j += 4096) {
                    p[j] ^= 0xFF; // Flip bits
                }
            }
        }
        Sleep(100);
    }
    
    // Cleanup
    for (size_t i = 0; i < numChunks; i++) {
        if (chunks[i]) VirtualFree(chunks[i], 0, MEM_RELEASE);
    }
    free(chunks);
    
    return 0;
}

DWORD WINAPI EptStressWorker(LPVOID param) {
    UNREFERENCED_PARAMETER(param);
    
    // Generate EPT violations by accessing memory in patterns
    // that trigger our shadow pages
    volatile uint64_t sink = 0;
    
    while (!g_stopWorkers) {
        // Access random memory locations
        for (int i = 0; i < 10000; i++) {
            uint64_t addr = (rand() % (1024 * 1024)) * 4096;
            sink += *(volatile uint64_t*)(addr % 0x100000000);
        }
        SwitchToThread();
    }
    
    return 0;
}

// ============================================================================
// Telemetry Monitor Thread
// ============================================================================
DWORD WINAPI TelemetryMonitor(LPVOID param) {
    STRESS_TEST_RESULT* result = (STRESS_TEST_RESULT*)param;
    
    result->AvgVmExitRate = 0;
    result->PeakVmExitRate = 0;
    result->AvgVmInstrLatencyUs = 0;
    result->PeakVmInstrLatencyUs = 0;
    result->AvgEptViolationLatencyUs = 0;
    result->PeakEptViolationLatencyUs = 0;
    result->AvgNestedEntryLatencyUs = 0;
    result->PeakNestedEntryLatencyUs = 0;
    result->MaxTscDrift = 0;
    result->ThresholdViolations = 0;
    result->AutoDisableTriggered = 0;
    result->Passed = TRUE;
    strcpy_s(result->FailureReason, sizeof(result->FailureReason), "");
    
    uint64_t sampleCount = 0;
    double sumVmExitRate = 0;
    double sumVmInstrLatency = 0;
    double sumEptViolationLatency = 0;
    double sumNestedEntryLatency = 0;
    
    while (!g_stopWorkers) {
        g_telemetry.Refresh();
        g_telemetry.RefreshNested();
        
        // Collect metrics
        double exitRate = g_telemetry.GetVmExitRate();
        double vmInstrLatency = g_telemetry.GetVmInstrAvgUs();
        double eptLatency = g_telemetry.GetEptViolationAvgUs();
        double nestedLatency = g_telemetry.m_nestedTelemetry.NestedEntryAvgUs;
        int64_t tscDrift = g_telemetry.GetTscDrift();
        
        // Update running averages
        sampleCount++;
        sumVmExitRate += exitRate;
        sumVmInstrLatency += vmInstrLatency;
        sumEptViolationLatency += eptLatency;
        sumNestedEntryLatency += nestedLatency;
        
        // Update peaks
        if (exitRate > result->PeakVmExitRate) result->PeakVmExitRate = exitRate;
        if (vmInstrLatency > result->PeakVmInstrLatencyUs) result->PeakVmInstrLatencyUs = vmInstrLatency;
        if (eptLatency > result->PeakEptViolationLatencyUs) result->PeakEptViolationLatencyUs = eptLatency;
        if (nestedLatency > result->PeakNestedEntryLatencyUs) result->PeakNestedEntryLatencyUs = nestedLatency;
        if (llabs(tscDrift) > result->MaxTscDrift) result->MaxTscDrift = llabs(tscDrift);
        
        // Check thresholds
        if (g_telemetry.IsOverThreshold()) {
            result->ThresholdViolations++;
            
            // Check if auto-disable was triggered
            if (g_telemetry.m_telemetry.ThresholdViolations > result->AutoDisableTriggered) {
                result->AutoDisableTriggered = g_telemetry.m_telemetry.ThresholdViolations;
            }
        }
        
        Sleep(1000); // 1 second samples
    }
    
    // Calculate averages
    if (sampleCount > 0) {
        result->AvgVmExitRate = sumVmExitRate / sampleCount;
        result->AvgVmInstrLatencyUs = sumVmInstrLatency / sampleCount;
        result->AvgEptViolationLatencyUs = sumEptViolationLatency / sampleCount;
        result->AvgNestedEntryLatencyUs = sumNestedEntryLatency / sampleCount;
    }
    
    return 0;
}

// ============================================================================
// Threshold Validation
// ============================================================================
BOOLEAN ValidateThresholds(const STRESS_TEST_RESULT* result) {
    // Check if any thresholds were exceeded
    if (result->PeakVmExitRate > 50000) return FALSE;
    if (result->PeakVmInstrLatencyUs > 50.0) return FALSE;
    if (result->PeakEptViolationLatencyUs > 100.0) return FALSE;
    if (result->PeakNestedEntryLatencyUs > 100.0) return FALSE;
    if (result->MaxTscDrift > 1000000) return FALSE;
    
    return TRUE;
}

// ============================================================================
// Post-Test Cleanup Verification
// ============================================================================
BOOLEAN VerifyCleanState() {
    printf("\n=== Post-Test Clean State Verification ===\n");
    
    // 1. Check telemetry is reset
    g_telemetry.Refresh();
    g_telemetry.RefreshNested();
    
    if (g_telemetry.GetVmExitRate() > 100) {
        printf("⚠ VM-Exit rate still elevated: %.2f/sec\n", g_telemetry.GetVmExitRate());
        return FALSE;
    }
    
    // 2. Check no threshold violations remain
    if (g_telemetry.IsOverThreshold()) {
        printf("⚠ System still over threshold\n");
        return FALSE;
    }
    
    // 3. Check TSC drift is minimal
    int64_t drift = g_telemetry.GetTscDrift();
    if (llabs(drift) > 10000) {
        printf("⚠ TSC drift not normalized: %lld cycles\n", drift);
        return FALSE;
    }
    
    // 4. Verify no memory leaks in driver (would need kernel support)
    // 5. Verify all profiles unloaded
    
    printf("✓ Clean state verified\n");
    return TRUE;
}

// ============================================================================
// Print Test Results
// ============================================================================
void PrintResults(const STRESS_TEST_RESULT* result) {
    printf("\n");
    printf("╔══════════════════════════════════════════════════════════════════════════════╗\n");
    printf("║                         STRESS TEST RESULTS                                   ║\n");
    printf("╠══════════════════════════════════════════════════════════════════════════════╣\n");
    printf("║ Overall Result: %-58s ║\n", result->Passed ? "PASSED ✓" : "FAILED ✗");
    printf("║ Duration: %-60.2f ║\n", result->DurationSec);
    printf("╠══════════════════════════════════════════════════════════════════════════════╣\n");
    printf("║ VM-Exit Rate:          Avg: %8.2f/sec  Peak: %8.2f/sec  Limit: 50000/sec     ║\n", 
           result->AvgVmExitRate, result->PeakVmExitRate);
    printf("║ VMX Instruction Latency: Avg: %8.2f µs   Peak: %8.2f µs   Limit: 50.0 µs      ║\n", 
           result->AvgVmInstrLatencyUs, result->PeakVmInstrLatencyUs);
    printf("║ EPT Violation Latency:  Avg: %8.2f µs   Peak: %8.2f µs   Limit: 100.0 µs     ║\n", 
           result->AvgEptViolationLatencyUs, result->PeakEptViolationLatencyUs);
    printf("║ Nested Entry Latency:   Avg: %8.2f µs   Peak: %8.2f µs   Limit: 100.0 µs     ║\n", 
           result->AvgNestedEntryLatencyUs, result->PeakNestedEntryLatencyUs);
    printf("║ TSC Drift:             Max: %8lld cycles  Limit: 1,000,000 cycles            ║\n", 
           result->MaxTscDrift);
    printf("╠══════════════════════════════════════════════════════════════════════════════╣\n");
    printf("║ Threshold Violations:  %llu\n", result->ThresholdViolations);
    printf("║ Auto-Disable Triggered: %llu\n", result->AutoDisableTriggered);
    printf("╠══════════════════════════════════════════════════════════════════════════════╣\n");
    
    if (!result->Passed) {
        printf("║ FAILURE REASON: %-60s ║\n", result->FailureReason);
    }
    
    printf("╚══════════════════════════════════════════════════════════════════════════════╝\n");
}

// ============================================================================
// Main Stress Test
// ============================================================================
int main(int argc, char* argv[]) {
    int durationSec = STRESS_TEST_DURATION_SEC;
    int numCpuThreads = STRESS_WORKER_THREADS;
    int numMemThreads = 2;
    int numEptThreads = 2;
    
    if (argc > 1) durationSec = atoi(argv[1]);
    if (argc > 2) numCpuThreads = atoi(argv[2]);
    
    printf("=== HvCore P5d Stress Test Suite ===\n");
    printf("Duration: %d seconds\n", durationSec);
    printf("CPU Threads: %d, Memory Threads: %d, EPT Threads: %d\n", 
           numCpuThreads, numMemThreads, numEptThreads);
    printf("\n");
    
    // Initialize
    if (!g_controller.Initialize()) {
        printf("Failed to initialize: %s\n", HvcGetLastError());
        return 1;
    }
    
    printf("Connected to HvCore.\n");
    
    // Start hypervisor
    if (!g_controller.Start()) {
        printf("Failed to start hypervisor: %s\n", HvcGetLastError());
        return 1;
    }
    
    printf("Hypervisor started.\n");
    
    // Enable discovery
    g_controller.StartDiscovery();
    
    // Set stress thresholds
    HVC_STRESS_THRESHOLDS thresholds = {
        .MaxVmExitsPerSecond = 50000,
        .MaxVmInstructionLatencyUs = 50.0,
        .MaxEptViolationLatencyUs = 100.0,
        .MaxNestedEntryLatencyUs = 100.0,
        .MaxTscDriftCycles = 1000000,
        .AutoDisableOnThreshold = TRUE
    };
    g_controller.SetThresholds(thresholds);
    
    // Reset telemetry
    HvcResetTelemetry();
    
    // Create worker threads
    HANDLE* threads = (HANDLE*)malloc((numCpuThreads + numMemThreads + numEptThreads + 1) * sizeof(HANDLE));
    int threadIdx = 0;
    
    printf("\nStarting stress workers...\n");
    printf("  CPU Workers: %d\n", numCpuThreads);
    printf("  Memory Workers: %d\n", numMemThreads);
    printf("  EPT Workers: %d\n", numEptThreads);
    
    // CPU stress threads
    for (int i = 0; i < numCpuThreads; i++) {
        threads[threadIdx++] = CreateThread(NULL, 0, CpuStressWorker, NULL, 0, NULL);
    }
    
    // Memory stress threads
    for (int i = 0; i < numMemThreads; i++) {
        threads[threadIdx++] = CreateThread(NULL, 0, MemoryStressWorker, NULL, 0, NULL);
    }
    
    // EPT stress threads
    for (int i = 0; i < numEptThreads; i++) {
        threads[threadIdx++] = CreateThread(NULL, 0, EptStressWorker, NULL, 0, NULL);
    }
    
    // Telemetry monitor thread
    threads[threadIdx++] = CreateThread(NULL, 0, TelemetryMonitor, &g_result, 0, NULL);
    int monitorThreadIdx = threadIdx - 1;
    
    printf("\nRunning stress test for %d seconds...\n\n", durationSec);
    
    // Progress indicator
    clock_t startTime = clock();
    for (int sec = 0; sec < durationSec && !g_stopWorkers; sec++) {
        Sleep(1000);
        
        // Print progress every 10 seconds
        if (sec % 10 == 0) {
            g_telemetry.Refresh();
            g_telemetry.RefreshNested();
            
            double elapsed = (double)(clock() - startTime) / CLOCKS_PER_SEC;
            printf("[%3ds] VM-Exits: %.0f/s | VMX: %.1fµs | EPT: %.1fµs | Nested: %.1fµs | TSC: %lld | Threshold: %s\n",
                   sec,
                   g_telemetry.GetVmExitRate(),
                   g_telemetry.GetVmInstrAvgUs(),
                   g_telemetry.GetEptViolationAvgUs(),
                   g_telemetry.m_nestedTelemetry.NestedEntryAvgUs,
                   g_telemetry.GetTscDrift(),
                   g_telemetry.IsOverThreshold() ? "OVER" : "OK");
        }
    }
    
    // Stop workers
    g_stopWorkers = TRUE;
    
    printf("\nWaiting for threads to complete...\n");
    WaitForMultipleObjects(threadIdx, threads, TRUE, 5000);
    
    // Cleanup threads
    for (int i = 0; i < threadIdx; i++) {
        CloseHandle(threads[i]);
    }
    free(threads);
    
    g_result.DurationSec = (double)(clock() - startTime) / CLOCKS_PER_SEC;
    g_result.Passed = ValidateThresholds(&g_result);
    
    if (!g_result.Passed) {
        snprintf(g_result.FailureReason, sizeof(g_result.FailureReason),
                 "Threshold exceeded: VM-Exits=%.0f/%.0f, VMX=%.1f/50, EPT=%.1f/100, Nested=%.1f/100, TSC=%lld/1M",
                 g_result.PeakVmExitRate, 50000.0,
                 g_result.PeakVmInstrLatencyUs,
                 g_result.PeakEptViolationLatencyUs,
                 g_result.PeakNestedEntryLatencyUs,
                 g_result.MaxTscDrift);
    }
    
    // Print results
    PrintResults(&g_result);
    
    // Stop hypervisor
    printf("\nStopping hypervisor...\n");
    g_controller.Stop();
    
    // Verify clean state
    BOOLEAN cleanState = VerifyCleanState();
    if (!cleanState) {
        g_result.Passed = FALSE;
        snprintf(g_result.FailureReason, sizeof(g_result.FailureReason),
                 "%s; Post-test clean state verification failed", g_result.FailureReason);
    }
    
    // Final result
    printf("\n=== FINAL RESULT: %s ===\n", g_result.Passed ? "PASSED" : "FAILED");
    
    return g_result.Passed ? 0 : 1;
}