// ============================================================================

// PCI/GPU Configuration Space & MMIO Interception, Monitor/EDID Injection
// Hardware Profile Integration with Coherence Validation
// ============================================================================
#pragma once

#include "hv_types.h"
#include "core/hvcore_types.h"
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicPeripheralSpoofGlobalInit(VOID);
VOID HicPeripheralSpoofGlobalCleanup(VOID);

// ============================================================================
// Profile Synchronization
// ============================================================================
NTSTATUS HicPeripheralSpoofSyncProfile(VOID);

// ============================================================================
// Main Dispatch Entry (call from VM-exit / I/O / MMIO handlers)
// ============================================================================
BOOLEAN HicPeripheralSpoofDispatch(
    PVCPU vcpu, 
    PGUEST_REGS regs, 
    UINT32 exitReason, 
    UINT64 gpa, 
    UINT16 port
);

// ============================================================================
// Individual Handlers (can be called directly from emulation layer)
// ============================================================================
BOOLEAN HicPeripheralSpoofHandlePciConfig(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
BOOLEAN HicPeripheralSpoofHandleMmio(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT64 gpa, UINT32 width);
BOOLEAN HicPeripheralSpoofHandleEdid(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite, UINT16 port);

// ============================================================================
// Configuration
// ============================================================================
NTSTATUS HicPeripheralSpoofSetTargetGpu(UINT32 bus, UINT32 device, UINT32 function);
NTSTATUS HicPeripheralSpoofSetInterceptConfig(BOOLEAN pciConfig, BOOLEAN mmio, BOOLEAN edid);

// ============================================================================
// Coherence Validation
// ============================================================================
NTSTATUS HicValidatePeripheralCoherence(PVCPU vcpu, PHIC_HARDWARE_PROFILE profile);

// ============================================================================
// Statistics & Diagnostics
// ============================================================================
VOID HicPeripheralSpoofGetStatistics(
    OUT PUINT64 pciConfigReads,
    OUT PUINT64 pciConfigWrites,
    OUT PUINT64 mmioReads,
    OUT PUINT64 mmioWrites,
    OUT PUINT64 edidReads,
    OUT PUINT64 edidWrites,
    OUT PUINT64 coherenceViolations
);

VOID HicPeripheralSpoofDumpState(VOID);

// ============================================================================
// Integration Constants
// ============================================================================
#define HIC_TAG_PERIPHERAL_SPOOF 'sfP'

// ============================================================================
// VMX Exit Reasons (if not defined elsewhere)
// ============================================================================
#ifndef VMX_EXIT_IO_INSTRUCTION
#define VMX_EXIT_IO_INSTRUCTION     0x1A
#define VMX_EXIT_EPT_VIOLATION      0x30
#define VMX_EXIT_EPT_MISCONFIG      0x31
#endif

#if defined(__cplusplus)
}
#endif
