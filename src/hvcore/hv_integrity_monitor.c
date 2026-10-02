// ============================================================================
// hv_integrity_monitor.c — Sprint 10: Anti-Tamper & Integrity Guard
// Self-checksum, structure validation, config HMAC verification
// ============================================================================
#include "hv_integrity_monitor.h"
#include "hvcore.h"
#include "hv_mission.h"
#include "hv_telemetry.h"
#include "ept_shadow.h"
#include "vmm_transparency.h"
#include "hv_gatekeeper.h"

#include <ntstrsafe.h>

// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
static INTEGRITY_MONITOR_STATE g_IntegrityMonitor = {0};

// -----------------------------------------------------------------------------
// SHA-256 Implementation (simplified - in production use BCrypt)
// -----------------------------------------------------------------------------
// Simple SHA-256 for kernel mode (using built-in Rtl functions where available)
// For production, link against bcrypt.lib and use BCryptHash

#define ROTRIGHT(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
#define CH(x,y,z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x,y,z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTRIGHT(x,2) ^ ROTRIGHT(x,13) ^ ROTRIGHT(x,22))
#define EP1(x) (ROTRIGHT(x,6) ^ ROTRIGHT(x,11) ^ ROTRIGHT(x,25))
#define SIG0(x) (ROTRIGHT(x,7) ^ ROTRIGHT(x,18) ^ ((x) >> 3))
#define SIG1(x) (ROTRIGHT(x,17) ^ ROTRIGHT(x,19) ^ ((x) >> 10))

static const UINT32 K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static VOID Sha256Transform(UINT32 state[8], const UINT8 data[64]) {
    UINT32 a, b, c, d, e, f, g, h, i, j, t1, t2, m[64];
    
    for (i = 0, j = 0; i < 16; ++i, j += 4) {
        m[i] = ((UINT32)data[j] << 24) | ((UINT32)data[j+1] << 16) | ((UINT32)data[j+2] << 8) | (UINT32)data[j+3];
    }
    for (; i < 64; ++i) {
        m[i] = SIG1(m[i-2]) + m[i-7] + SIG0(m[i-15]) + m[i-16];
    }
    
    a = state[0]; b = state[1]; c = state[2]; d = state[3];
    e = state[4]; f = state[5]; g = state[6]; h = state[7];
    
    for (i = 0; i < 64; ++i) {
        t1 = h + EP1(e) + CH(e,f,g) + K[i] + m[i];
        t2 = EP0(a) + MAJ(a,b,c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static BOOLEAN HicIntegritySha256(PVOID base, SIZE_T size, UINT8* outHash) {
    if (!base || !outHash || size == 0) return FALSE;
    
    UINT32 state[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    
    PUCHAR data = (PUCHAR)base;
    SIZE_T remaining = size;
    UINT64 totalBits = (UINT64)size * 8;
    UINT8 block[64];
    
    while (remaining >= 64) {
        Sha256Transform(state, data);
        data += 64;
        remaining -= 64;
    }
    
    // Last block
    RtlZeroMemory(block, 64);
    if (remaining > 0) {
        RtlCopyMemory(block, data, remaining);
    }
    block[remaining] = 0x80;
    
    if (remaining > 55) {
        Sha256Transform(state, block);
        RtlZeroMemory(block, 64);
    }
    
    // Append length in bits (big-endian)
    block[63] = (UCHAR)(totalBits & 0xFF);
    block[62] = (UCHAR)((totalBits >> 8) & 0xFF);
    block[61] = (UCHAR)((totalBits >> 16) & 0xFF);
    block[60] = (UCHAR)((totalBits >> 24) & 0xFF);
    block[59] = (UCHAR)((totalBits >> 32) & 0xFF);
    block[58] = (UCHAR)((totalBits >> 40) & 0xFF);
    block[57] = (UCHAR)((totalBits >> 48) & 0xFF);
    block[56] = (UCHAR)((totalBits >> 56) & 0xFF);
    
    Sha256Transform(state, block);
    
    // Output hash (big-endian)
    for (i = 0; i < 8; i++) {
        outHash[i*4]   = (UCHAR)(state[i] >> 24);
        outHash[i*4+1] = (UCHAR)(state[i] >> 16);
        outHash[i*4+2] = (UCHAR)(state[i] >> 8);
        outHash[i*4+3] = (UCHAR)state[i];
    }
    
    return TRUE;
}

// HMAC-SHA256
static BOOLEAN HicIntegrityHmacSha256(const UINT8* key, SIZE_T keyLen, PCSTR data, SIZE_T dataLen, UINT8* outHmac) {
    if (!key || !data || !outHmac) return FALSE;
    
    UINT8 kPrime[64] = {0};
    if (keyLen > 64) {
        HicIntegritySha256((PVOID)key, keyLen, kPrime);
    } else {
        RtlCopyMemory(kPrime, key, keyLen);
    }
    
    // ipad = 0x36, opad = 0x5c
    for (int i = 0; i < 64; i++) {
        kPrime[i] ^= 0x36;
    }
    
    // Inner hash
    UINT8 innerData[64 + 1024]; // Stack allocation
    if (dataLen > 1024) return FALSE;
    RtlCopyMemory(innerData, kPrime, 64);
    RtlCopyMemory(innerData + 64, data, dataLen);
    
    UINT8 innerHash[32];
    HicIntegritySha256(innerData, 64 + dataLen, innerHash);
    
    // opad
    for (int i = 0; i < 64; i++) {
        kPrime[i] = (kPrime[i] ^ 0x36) ^ 0x5c; // key ^ ipad ^ opad = key ^ (ipad ^ opad)
    }
    
    // Outer hash
    UINT8 outerData[64 + 32];
    RtlCopyMemory(outerData, kPrime, 64);
    RtlCopyMemory(outerData + 64, innerHash, 32);
    
    HicIntegritySha256(outerData, 64 + 32, outHmac);
    return TRUE;
}

// -----------------------------------------------------------------------------
// Integrity Monitor Implementation
// -----------------------------------------------------------------------------

NTSTATUS HicIntegrityMonitorInit(VOID) {
    if (g_IntegrityMonitor.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_IntegrityMonitor.Lock);
    KeInitializeEvent(&g_IntegrityMonitor.StopEvent, NotificationEvent, FALSE);
    g_IntegrityMonitor.Initialized = TRUE;
    g_IntegrityMonitor.MonitoringActive = FALSE;
    g_IntegrityMonitor.CheckIntervalMs = INTEGRITY_CHECK_INTERVAL_MS;
    g_IntegrityMonitor.RegionCount = 0;
    g_IntegrityMonitor.HmacKeySet = FALSE;
    RtlZeroMemory(g_IntegrityMonitor.HmacKey, INTEGRITY_HMAC_KEY_SIZE);
    
    KdPrint(("HIC Integrity Monitor: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicIntegrityMonitorCleanup(VOID) {
    if (!g_IntegrityMonitor.Initialized) return;
    
    HicIntegrityMonitorStop();
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    g_IntegrityMonitor.Initialized = FALSE;
    g_IntegrityMonitor.RegionCount = 0;
    RtlZeroMemory(g_IntegrityMonitor.Regions, sizeof(g_IntegrityMonitor.Regions));
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    
    KdPrint(("HIC Integrity Monitor: Cleaned up\n"));
}

NTSTATUS HicIntegrityMonitorStart(ULONG checkIntervalMs) {
    if (!g_IntegrityMonitor.Initialized) return STATUS_NOT_INITIALIZED;
    if (g_IntegrityMonitor.MonitoringActive) return STATUS_SUCCESS;
    
    if (checkIntervalMs > 0) {
        g_IntegrityMonitor.CheckIntervalMs = checkIntervalMs;
    }
    
    KeClearEvent(&g_IntegrityMonitor.StopEvent);
    g_IntegrityMonitor.MonitoringActive = TRUE;
    
    HANDLE threadHandle;
    NTSTATUS status = PsCreateSystemThread(
        &threadHandle,
        THREAD_ALL_ACCESS,
        NULL,
        NULL,
        NULL,
        NULL,
        HicIntegrityMonitorWorkerThread,
        NULL
    );
    
    if (NT_SUCCESS(status)) {
        g_IntegrityMonitor.MonitorThread = threadHandle;
        KdPrint(("HIC Integrity Monitor: Started (interval=%u ms)\n", g_IntegrityMonitor.CheckIntervalMs));
    } else {
        g_IntegrityMonitor.MonitoringActive = FALSE;
        KdPrint(("HIC Integrity Monitor: Failed to start thread: 0x%X\n", status));
    }
    
    return status;
}

VOID HicIntegrityMonitorStop(VOID) {
    if (!g_IntegrityMonitor.Initialized || !g_IntegrityMonitor.MonitoringActive) return;
    
    g_IntegrityMonitor.MonitoringActive = FALSE;
    KeSetEvent(&g_IntegrityMonitor.StopEvent, IO_NO_INCREMENT, FALSE);
    
    if (g_IntegrityMonitor.MonitorThread) {
        KeWaitForSingleObject(g_IntegrityMonitor.MonitorThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_IntegrityMonitor.MonitorThread);
        g_IntegrityMonitor.MonitorThread = NULL;
    }
    
    KdPrint(("HIC Integrity Monitor: Stopped\n"));
}

NTSTATUS HicIntegrityRegisterRegion(
    INTEGRITY_REGION_TYPE type,
    PVOID baseAddress,
    SIZE_T size,
    BOOLEAN critical,
    INTEGRITY_ACTION actionOnMismatch
) {
    if (!g_IntegrityMonitor.Initialized || !baseAddress || size == 0) return STATUS_INVALID_PARAMETER;
    if (type >= INTEGRITY_REGION_MAX) return STATUS_INVALID_PARAMETER;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    
    // Check if already registered
    for (UINT32 i = 0; i < g_IntegrityMonitor.RegionCount; i++) {
        if (g_IntegrityMonitor.Regions[i].Type == type) {
            // Update existing
            PINTEGRITY_WATCHED_REGION region = &g_IntegrityMonitor.Regions[i];
            region->BaseAddress = baseAddress;
            region->Size = size;
            region->Critical = critical;
            region->ActionOnMismatch = actionOnMismatch;
            region->Active = TRUE;
            
            // Recompute baseline hash
            HicIntegrityComputeHash(baseAddress, size, region->BaselineHash);
            RtlCopyMemory(region->CurrentHash, region->BaselineHash, INTEGRITY_SHA256_DIGEST_SIZE);
            region->MismatchCount = 0;
            
            KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    
    // Add new region
    if (g_IntegrityMonitor.RegionCount >= INTEGRITY_MAX_WATCHED_REGIONS) {
        KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    PINTEGRITY_WATCHED_REGION region = &g_IntegrityMonitor.Regions[g_IntegrityMonitor.RegionCount++];
    region->Type = type;
    region->BaseAddress = baseAddress;
    region->Size = size;
    region->Critical = critical;
    region->ActionOnMismatch = actionOnMismatch;
    region->Active = TRUE;
    region->MismatchCount = 0;
    region->LastCheckTimestamp = 0;
    
    // Compute baseline hash
    HicIntegrityComputeHash(baseAddress, size, region->BaselineHash);
    RtlCopyMemory(region->CurrentHash, region->BaselineHash, INTEGRITY_SHA256_DIGEST_SIZE);
    
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    KdPrint(("HIC Integrity: Registered region type %u at %p (size=%zu, critical=%d)\n", 
             type, baseAddress, size, critical));
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityUnregisterRegion(INTEGRITY_REGION_TYPE type) {
    if (!g_IntegrityMonitor.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    
    for (UINT32 i = 0; i < g_IntegrityMonitor.RegionCount; i++) {
        if (g_IntegrityMonitor.Regions[i].Type == type) {
            // Shift remaining
            for (UINT32 j = i; j < g_IntegrityMonitor.RegionCount - 1; j++) {
                g_IntegrityMonitor.Regions[j] = g_IntegrityMonitor.Regions[j + 1];
            }
            RtlZeroMemory(&g_IntegrityMonitor.Regions[g_IntegrityMonitor.RegionCount - 1], sizeof(INTEGRITY_WATCHED_REGION));
            g_IntegrityMonitor.RegionCount--;
            KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    return STATUS_NOT_FOUND;
}

NTSTATUS HicIntegritySetHmacKey(const UINT8* key, SIZE_T keyLen) {
    if (!g_IntegrityMonitor.Initialized || !key || keyLen != INTEGRITY_HMAC_KEY_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    RtlCopyMemory(g_IntegrityMonitor.HmacKey, key, INTEGRITY_HMAC_KEY_SIZE);
    g_IntegrityMonitor.HmacKeySet = TRUE;
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityValidateConfig(PCSTR policyJson, SIZE_T jsonLen, const UINT8* hmac, SIZE_T hmacLen) {
    if (!g_IntegrityMonitor.Initialized || !g_IntegrityMonitor.HmacKeySet) {
        return STATUS_NOT_INITIALIZED;
    }
    if (!policyJson || !hmac || hmacLen != INTEGRITY_SHA256_DIGEST_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }
    
    UINT8 computedHmac[INTEGRITY_SHA256_DIGEST_SIZE];
    BOOLEAN valid = HicIntegrityHmacSha256(
        g_IntegrityMonitor.HmacKey, INTEGRITY_HMAC_KEY_SIZE,
        policyJson, jsonLen,
        computedHmac
    );
    
    if (!valid || RtlCompareMemory(computedHmac, hmac, INTEGRITY_SHA256_DIGEST_SIZE) != INTEGRITY_SHA256_DIGEST_SIZE) {
        KdPrint(("HIC Integrity: Config HMAC validation FAILED\n"));
        return STATUS_DATA_ERROR;
    }
    
    return STATUS_SUCCESS;
}

BOOLEAN HicIntegrityComputeHash(PVOID base, SIZE_T size, UINT8* outHash) {
    if (!base || size == 0 || !outHash) return FALSE;
    
    // Need to be at PASSIVE_LEVEL for memory access
    // For kernel memory, we can use direct access at any IRQL if MmIsAddressValid
    return HicIntegritySha256(base, size, outHash);
}

BOOLEAN HicIntegrityVerifyHmac(PCSTR data, SIZE_T dataLen, const UINT8* hmac, SIZE_T hmacLen, const UINT8* key, SIZE_T keyLen) {
    if (!data || !hmac || !key || hmacLen != INTEGRITY_SHA256_DIGEST_SIZE || keyLen != INTEGRITY_HMAC_KEY_SIZE) {
        return FALSE;
    }
    
    UINT8 computed[INTEGRITY_SHA256_DIGEST_SIZE];
    return HicIntegrityHmacSha256(key, keyLen, data, dataLen, computed) &&
           RtlCompareMemory(computed, hmac, INTEGRITY_SHA256_DIGEST_SIZE) == INTEGRITY_SHA256_DIGEST_SIZE;
}

NTSTATUS HicIntegrityRunFullCheck(PINTEGRITY_REPORT outReport) {
    if (!g_IntegrityMonitor.Initialized || !outReport) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outReport, sizeof(INTEGRITY_REPORT));
    outReport->Timestamp = __rdtsc();
    outReport->OverallIntegrity = TRUE;
    outReport->HighestActionTriggered = INTEGRITY_ACTION_LOG_ONLY;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    
    for (UINT32 i = 0; i < g_IntegrityMonitor.RegionCount; i++) {
        PINTEGRITY_WATCHED_REGION region = &g_IntegrityMonitor.Regions[i];
        if (!region->Active) continue;
        
        outReport->RegionsChecked++;
        
        // Compute current hash
        UINT8 currentHash[INTEGRITY_SHA256_DIGEST_SIZE];
        if (!HicIntegrityComputeHash(region->BaseAddress, region->Size, currentHash)) {
            outReport->RegionsFailed++;
            outReport->OverallIntegrity = FALSE;
            region->MismatchCount++;
            region->LastMismatchTimestamp = __rdtsc();
            
            KdPrint(("HIC Integrity: FAILED to compute hash for region %u\n", region->Type));
            continue;
        }
        
        RtlCopyMemory(region->CurrentHash, currentHash, INTEGRITY_SHA256_DIGEST_SIZE);
        region->LastCheckTimestamp = __rdtsc();
        
        // Compare with baseline
        if (RtlCompareMemory(currentHash, region->BaselineHash, INTEGRITY_SHA256_DIGEST_SIZE) == INTEGRITY_SHA256_DIGEST_SIZE) {
            outReport->RegionsPassed++;
        } else {
            outReport->RegionsFailed++;
            outReport->OverallIntegrity = FALSE;
            region->MismatchCount++;
            region->LastMismatchTimestamp = __rdtsc();
            
            g_IntegrityMonitor.TotalMismatches++;
            g_IntegrityMonitor.LastMismatchTimestamp = __rdtsc();
            g_IntegrityMonitor.LastMismatchRegion = region->Type;
            
            // Update highest action
            if (region->ActionOnMismatch > outReport->HighestActionTriggered) {
                outReport->HighestActionTriggered = region->ActionOnMismatch;
            }
            
            RtlStringCchPrintfA(outReport->Details, sizeof(outReport->Details),
                "Region %u (%p-%p) MISMATCH! Count=%u Action=%u",
                region->Type, region->BaseAddress, 
                (PUCHAR)region->BaseAddress + region->Size,
                region->MismatchCount, region->ActionOnMismatch);
            
            KdPrint(("HIC Integrity: MISMATCH region %u action=%u count=%u\n", 
                     region->Type, region->ActionOnMismatch, region->MismatchCount));
            
            // Trigger action immediately for critical regions
            if (region->Critical && region->ActionOnMismatch >= INTEGRITY_ACTION_EMERGENCY_ROLLBACK) {
                HicIntegrityTriggerAction(region->Type, region->ActionOnMismatch);
            }
        }
    }
    
    g_IntegrityMonitor.TotalChecks++;
    g_IntegrityMonitor.LastCheckTimestamp = __rdtsc();
    
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS HicIntegrityGetState(PINTEGRITY_MONITOR_STATE outState) {
    if (!outState) return STATUS_INVALID_PARAMETER;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_IntegrityMonitor.Lock, &irql);
    RtlCopyMemory(outState, &g_IntegrityMonitor, sizeof(INTEGRITY_MONITOR_STATE));
    KeReleaseSpinLock(&g_IntegrityMonitor.Lock, irql);
    return STATUS_SUCCESS;
}

VOID HicIntegrityTriggerAction(INTEGRITY_REGION_TYPE region, INTEGRITY_ACTION action) {
    KdPrint(("HIC Integrity: Triggering action %u for region %u\n", action, region));
    
    switch (action) {
        case INTEGRITY_ACTION_LOG_ONLY:
        case INTEGRITY_ACTION_ALERT:
            // Log to telemetry
            HicTelemetryRecordEvent(NULL, HIC_TELEMETRY_OP_INTEGRITY_ALERT, region, 
                                   __rdtsc(), __rdtsc(), STATUS_SUCCESS);
            break;
            
        case INTEGRITY_ACTION_DISABLE_COMPONENT: {

            switch (region) {
                case INTEGRITY_REGION_MSR_BITMAP:
                    SpoofingDisableMsrIntercepts();
                    break;
                case INTEGRITY_REGION_EPT_ROOT:
                case INTEGRITY_REGION_SHADOW_HOOKS:
                    SpoofingDisableEptShadow();
                    break;
                case INTEGRITY_REGION_POLICY_CONFIG:
                    // Disable policy engine
                    break;
                case INTEGRITY_REGION_PROFILE_DATA:

                    break;
            }
            KdPrint(("HIC Integrity: Disabled component for region %u\n", region));
            break;
        }
            
        case INTEGRITY_ACTION_EMERGENCY_ROLLBACK: {
            // Submit emergency rollback mission
            HIC_MISSION_REQUEST req = {0};
            req.Type = HIC_MISSION_EMERGENCY_ROLLBACK;
            req.CorrelationId = __rdtsc();
            req.Priority = HIC_PRIORITY_CRITICAL;
            req.TotalTimeoutMs = 5000;
            
            UINT64 missionId = 0;
            HicMissionSubmit(&req, &missionId);
            KdPrint(("HIC Integrity: Emergency rollback mission %llu submitted\n", missionId));
            break;
        }
            
        case INTEGRITY_ACTION_FAIL_CLOSED: {
            // Trigger global fail-closed
            HwDiagEnterFailClosed("Integrity violation detected");
            break;
        }
    }
}

VOID HicIntegrityMonitorWorkerThread(PVOID context) {
    UNREFERENCED_PARAMETER(context);
    
    LARGE_INTEGER interval;
    interval.QuadPart = -((LONGLONG)g_IntegrityMonitor.CheckIntervalMs * 10000); // 100ns units
    
    while (g_IntegrityMonitor.MonitoringActive) {
        NTSTATUS waitStatus = KeWaitForSingleObject(
            &g_IntegrityMonitor.StopEvent,
            Executive,
            KernelMode,
            FALSE,
            &interval
        );
        
        if (waitStatus == STATUS_SUCCESS) {
            break; // Stop event signaled
        }
        
        // Timeout - run integrity check
        INTEGRITY_REPORT report = {0};
        NTSTATUS status = HicIntegrityRunFullCheck(&report);
        
        if (NT_SUCCESS(status)) {
            // Log to telemetry
            HicTelemetryRecordEvent(NULL, HIC_TELEMETRY_OP_INTEGRITY_CHECK, 
                                   (report.OverallIntegrity ? 0 : 1), 
                                   __rdtsc(), __rdtsc(), status);
            
            if (!report.OverallIntegrity) {
                KdPrint(("HIC Integrity: Check failed - %u/%u regions passed\n", 
                         report.RegionsPassed, report.RegionsChecked));
            }
        }
    }
    
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// -----------------------------------------------------------------------------
// Public API: Register default critical regions
// -----------------------------------------------------------------------------

NTSTATUS HicIntegrityRegisterDefaults(VOID) {
    NTSTATUS status;
    
    // Register driver .text section
    extern UCHAR _text_start, _text_end;
    SIZE_T textSize = (SIZE_T)&_text_end - (SIZE_T)&_text_start;
    status = HicIntegrityRegisterRegion(
        INTEGRITY_REGION_DRIVER_TEXT,
        &_text_start,
        textSize,
        TRUE, // Critical
        INTEGRITY_ACTION_FAIL_CLOSED
    );
    if (!NT_SUCCESS(status)) return status;
    
    // Register MSR bitmaps (per vCPU, register vCPU 0 as representative)
    if (g_Hv.Vcpus[0] && g_Hv.Vcpus[0]->BackendPrivate) {
        PVMX_VCPU vcpu = (PVMX_VCPU)g_Hv.Vcpus[0]->BackendPrivate;
        if (vcpu->MsrBitmapVa) {
            status = HicIntegrityRegisterRegion(
                INTEGRITY_REGION_MSR_BITMAP,
                vcpu->MsrBitmapVa,
                2 * PAGE_SIZE, // Read + write bitmaps
                TRUE,
                INTEGRITY_ACTION_EMERGENCY_ROLLBACK
            );
            if (!NT_SUCCESS(status)) return status;
        }
    }
    
    // Register EPT root (PML4)
    if (g_EptState && g_EptState->Pml4) {
        status = HicIntegrityRegisterRegion(
            INTEGRITY_REGION_EPT_ROOT,
            g_EptState->Pml4,
            PAGE_SIZE, // PML4 page
            TRUE,
            INTEGRITY_ACTION_EMERGENCY_ROLLBACK
        );
        if (!NT_SUCCESS(status)) return status;
    }
    
    // Register IDT
    IDTR idtr;
    __sidt(&idtr);
    status = HicIntegrityRegisterRegion(
        INTEGRITY_REGION_IDT,
        (PVOID)idtr.Base,
        idtr.Limit + 1,
        TRUE,
        INTEGRITY_ACTION_FAIL_CLOSED
    );
    if (!NT_SUCCESS(status)) return status;
    
    // Register GDT
    GDTR gdtr;
    __sgdt(&gdtr);
    status = HicIntegrityRegisterRegion(
        INTEGRITY_REGION_GDT,
        (PVOID)gdtr.Base,
        gdtr.Limit + 1,
        TRUE,
        INTEGRITY_ACTION_FAIL_CLOSED
    );
    if (!NT_SUCCESS(status)) return status;
    
    // Register VMCS for vCPU 0
    if (g_Hv.Vcpus[0] && g_Hv.Vcpus[0]->BackendPrivate) {
        PVMX_VCPU vcpu = (PVMX_VCPU)g_Hv.Vcpus[0]->BackendPrivate;
        if (vcpu->VmcsVa) {
            status = HicIntegrityRegisterRegion(
                INTEGRITY_REGION_VMCS,
                vcpu->VmcsVa,
                PAGE_SIZE,
                TRUE,
                INTEGRITY_ACTION_EMERGENCY_ROLLBACK
            );
            if (!NT_SUCCESS(status)) return status;
        }
    }
    
    KdPrint(("HIC Integrity: Default regions registered\n"));
    return STATUS_SUCCESS;
}