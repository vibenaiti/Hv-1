// ============================================================================
// sprint5.h — Sprint 5 Public API
// ============================================================================
#pragma once

#include "hvcore.h"
#include "sprint5/hv_anti_detection.h"

// Sprint 5 public API functions
NTSTATUS Sprint5GlobalInit(VOID);
VOID Sprint5GlobalCleanup(VOID);
NTSTATUS Sprint5VcpuInit(PVCPU vcpu);
VOID Sprint5VcpuCleanup(PVCPU vcpu);

NTSTATUS Sprint5SetProfile(SPRINT5_PROFILE profile);
SPRINT5_PROFILE Sprint5GetProfile(VOID);

NTSTATUS Sprint5ConfigureTscEngine(INT64 offset, INT64 multiplier);
VOID Sprint5GetTscEngineState(PVOID out);

NTSTATUS Sprint5ConfigureLatencyNormalizer(BOOLEAN enable);
VOID Sprint5GetLatencyStats(PVOID out);

NTSTATUS Sprint5ConfigureHiddenStructures(UINT32 count, const UINT64* gpas, const UINT32* pages);
VOID Sprint5GetHiddenStructures(PVOID out);

NTSTATUS Sprint5ConfigureInterruptMask(UINT64 idtMask, UINT64 exceptionMask);
VOID Sprint5GetInterruptMask(PVOID out);

NTSTATUS Sprint5ConfigureCacheIsolation(UINT32 cacheLines);
VOID Sprint5GetCacheIsolation(PVOID out);

NTSTATUS Sprint5ConfigureBranchSanitizer(BOOLEAN lbrEntry, BOOLEAN lbrExit, 
                                         BOOLEAN btsEntry, BOOLEAN btsExit,
                                         UINT32 intervalMs);

VOID Sprint5GetLatencyStats(PVOID out);
VOID Sprint5ResetLatencyStats(VOID);

