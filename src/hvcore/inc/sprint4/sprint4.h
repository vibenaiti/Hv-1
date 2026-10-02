// ============================================================================
// sprint4.h — Sprint 4 Public API
// ============================================================================
#pragma once

#include "hvcore.h"
#include "sprint4/hv_spoofing_engine.h"

// Sprint 4 public API functions
NTSTATUS Sprint4GlobalInit(VOID);
VOID Sprint4GlobalCleanup(VOID);
NTSTATUS Sprint4VcpuInit(PVCPU vcpu);
VOID Sprint4VcpuCleanup(PVCPU vcpu);

NTSTATUS Sprint4SetProfile(SPRINT4_PROFILE profile);
SPRINT4_PROFILE Sprint4GetProfile(VOID);

NTSTATUS Sprint4ConfigureMsrIntercept(const SPRINT4_MSR_ENTRY* entry);
NTSTATUS Sprint4ConfigureCpuidLeaf(const SPRINT4_CPUID_LEAF* leaf);
NTSTATUS Sprint4ConfigureCrShadow(const SPRINT4_CR_SHADOW* shadow);
NTSTATUS Sprint4ConfigureEptView(const SPRINT4_EPT_VIEW* view);
NTSTATUS Sprint4ConfigurePciEmulation(const SPRINT4_PCI_EMUL_ENTRY* emulation);

VOID Sprint4GetLatencyStats(SPRINT4_LATENCY_STATS* msr, SPRINT4_LATENCY_STATS* cpuid, 
                            SPRINT4_LATENCY_STATS* cr, SPRINT4_LATENCY_STATS* ept, 
                            SPRINT4_LATENCY_STATS* pci);
VOID Sprint4ResetLatencyStats(VOID);

NTSTATUS Sprint4SetLatencyConfig(const SPRINT4_LATENCY_CONFIG* config);
VOID Sprint4GetLatencyConfig(SPRINT4_LATENCY_CONFIG* config);