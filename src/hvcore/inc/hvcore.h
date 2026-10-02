// ============================================================================
// hvcore.h — HVCore v2.0 Main Header
// Single entry point for all kernel includes
// Orchestrates all subsystem headers in correct dependency order
// ============================================================================
#pragma once

// ============================================================================
// System Includes (must be first)
// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include <intrin.h>
#include <wdmsec.h>
#include <sddl.h>

// ============================================================================
// Core Types (Single Source of Truth)
// ============================================================================
#include "core/hvcore_types.h"
#include "hv_types_defs.h"
#include "abi/hvcore_base.h"

// ============================================================================
// ABI Definitions (Single Source of Truth)
// ============================================================================
#include "abi/hvcore_abi_kernel.h"

// ============================================================================
// Hardware Abstraction
// ============================================================================
#include "hardware/hv_hal.h"

// ============================================================================
// Core Definitions
// ============================================================================
#include "hvdef.h"
#include "hic_threat_types.h"

// ============================================================================
// VMX/SVM Backend
// ============================================================================
#include "hv_vmx.h"
#include "hv_svm.h"

// ============================================================================
// EPT/NPT Shadowing
// ============================================================================
#include "ept_shadow.h"
#include "ept.h"
#include "npt.h"

// ============================================================================
// Timing Compensation
// ============================================================================
#include "timing_comp.h"

// ============================================================================
// Hardware Discovery
// ============================================================================
#include "hardware/hw_discovery.h"
#include "hardware/hw_self_diagnostic.h"

// ============================================================================
// TPM Masking
// ============================================================================
#include "tpm_mask.h"

// ============================================================================
// Nested Virtualization
// ============================================================================
#include "nested_vmx.h"

// ============================================================================
// VMM Transparency
// ============================================================================
#include "vmm_transparency.h"

// ============================================================================
// Security Emulation
// ============================================================================
#include "security_emulation.h"

// ============================================================================
// Resilience/Throttle
// ============================================================================
#include "hv_resilience.h"

// ============================================================================
// Chaos Engine
// ============================================================================
#include "hv_chaos_engine.h"

// ============================================================================
// Shadow Branch
// ============================================================================
#include "shadow_branch.h"

// ============================================================================
// Stealth Communication
// ============================================================================
#include "stealth_comm.h"

// ============================================================================
// Ghost Mode
// ============================================================================
#include "ghost_mode_engine.h"

// ============================================================================
// Tactical Response (Sprint 28)
// ============================================================================
#include "tactical/hvcore_tactical_types.h"
#include "hv_tactical.h"

// ============================================================================
// Sprint 3: Hypervisor Stress & VM-Exit Resilience
// ============================================================================
#include "sprint3/hv_sprint3_stress.h"

// ============================================================================

// ============================================================================
#include "sprint4/hv_spoofing_engine.h"
#include "sprint4/sprint4.h"

// ============================================================================
// Sprint 5: Anti-Detection
// ============================================================================
#include "sprint5/hv_anti_detection.h"
#include "sprint5/sprint5.h"

// ============================================================================
// Sprint 22: Self-Evolving + HW Root of Trust
// ============================================================================
#include "sprint22/sprint22.h"
#include "tpm_attestation.h"
#include "sev_snp.h"
#include "dma_channel.h"
#include "hv_remap.h"

// ============================================================================

// ============================================================================
#include "hardware_identity.h"

// ============================================================================
// Relocation
// ============================================================================
#include "hv_relocation.h"

// ============================================================================
// Gatekeeper
// ============================================================================
#include "hv_gatekeeper.h"

// ============================================================================
// Hypercall
// ============================================================================
#include "hv_hypercall.h"

// ============================================================================

// ============================================================================
#include "hv_peripheral_spoof.h"

// ============================================================================

// ============================================================================
#include "hv_network_spoof.h"

// ============================================================================
// Telemetry
// ============================================================================
#include "hv_telemetry.h"

// ============================================================================
// Stress Test
// ============================================================================
#include "hv_stress_test.h"

// ============================================================================
// Validation
// ============================================================================
#include "hv_validation.h"

// ============================================================================
// ETW Evasion
// ============================================================================
#include "hv_etw_evasion.h"

// ============================================================================
// HIC Mutation/Persistence
// ============================================================================
#include "hic_mutation_engine.h"
#include "hic_persistence_kernel.h"

// ============================================================================
// Mission/Policy DSL (user-mode only - excluded from kernel build)
// ============================================================================
// #include "hv_mission.h"
// #include "hic_policy_dsl.h"
// #include "hic_profile_db.h"
// #include "hv_policy_engine.h"

// ============================================================================
// Integrity Monitor
// ============================================================================
#include "hv_integrity_monitor.h"

// ============================================================================
// Combat Adversary Engine
// ============================================================================
#include "combat_adversary_engine.h"

// ============================================================================
// Timing Switch
// ============================================================================
#include "hv_timing_switch.h"

// ============================================================================
// UEFI
// ============================================================================
#include "hv_uefi.h"

// ============================================================================
// SMBiOS
// ============================================================================
#include "smbios.h"

// ============================================================================
// Self Healing / AI Combat / Forensics / Obfuscation / Polymorphic / Sidechannel
// ============================================================================
#include "hv_self_healing.h"
#include "hv_ai_combat.h"
#include "hv_forensics.h"
#include "hv_obfuscation.h"
#include "hv_polymorphic.h"
#include "hv_sidechannel.h"
#include "hv_stealth_comm.h"
#include "hv_combat.h"

// ============================================================================
// Function Prototypes (Core)
// ============================================================================
NTSTATUS HvCoreStart(VOID);
VOID HvCoreStop(VOID);
VOID HvCoreUnload(VOID);

NTSTATUS HvHalInit(VOID);
VOID HvHalCleanup(VOID);

NTSTATUS HvVcpuAlloc(VOID);
VOID HvVcpuFree(VOID);

VOID HvVcpuInit(PVCPU vcpu);
VOID HvVcpuCleanup(PVCPU vcpu);

// Timing compensator
VOID HvTimingCompInit(PVCPU vcpu);
VOID HvTimingCompOnEntry(PVCPU vcpu);
VOID HvTimingCompOnExit(PVCPU vcpu);
UINT64 HvTimingCompGuestTsc(PVCPU vcpu);
VOID HvTimingCompRecalibrate(PVCPU vcpu);

// EPT Shadow
VOID HvEptShadowInit(PVCPU vcpu);
VOID HvEptShadowCleanup(PVCPU vcpu);

// Nested VMX
VOID HvNestedVmxInit(PVCPU vcpu);
VOID HvNestedVmxCleanup(PVCPU vcpu);

// Tactical
NTSTATUS TacticalGlobalInit(VOID);
VOID TacticalGlobalCleanup(VOID);
NTSTATUS TacticalVcpuInit(PVCPU vcpu);
VOID TacticalVcpuCleanup(PVCPU vcpu);

// Extern globals
extern HV_GLOBAL g_Hv;
extern PHV_HAL_OPS g_Hal;
extern HV_HAL_OPS g_VmxOps;
extern HV_HAL_OPS g_SvmOps;

#define HV_ACTION_RESUME 1
#define HV_ACTION_EJECT  2

BOOLEAN HvAsmLaunchGuest(VOID);
BOOLEAN HvAsmEject(PVCPU vcpu);
VOID HvAsmExitEntry(VOID);
UINT64 HvAsmLar(UINT64 selector);
UINT64 HvAsmLsl(UINT64 selector);
UINT16 HvAsmStr(VOID);
UINT16 HvAsmSldt(VOID);
UINT16 HvAsmReadCs(VOID);
UINT16 HvAsmReadSs(VOID);
UINT16 HvAsmReadDs(VOID);
UINT16 HvAsmReadEs(VOID);
UINT16 HvAsmReadFs(VOID);
UINT16 HvAsmReadGs(VOID);
BOOLEAN HvAsmInvept(UINT64 type, PINVEPT_DESCRIPTOR descriptor);

BOOLEAN VmxIsSupported(VOID);
BOOLEAN VmcsInitVcpu(PVCPU vcpu);
BOOLEAN HvSetGuestEntryPoint(UINT64 guestRsp, UINT64 guestRip);
VOID HvVmxOff(VOID);
VOID HvFatalResumeError(VOID);
UINT64 HvVmRead(UINT64 field);
VOID HvVmWrite(UINT64 field, UINT64 value);
ULONG HvDispatchExit(PGUEST_REGS regs, PVCPU vcpu);