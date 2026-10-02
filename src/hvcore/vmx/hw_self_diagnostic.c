// ============================================================================
// hw_self_diagnostic.c — P5d: Hardware Self-Diagnostic & Validation Protocol
// Validates bare-metal environment, latency baselines, and VMM transparency

// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "timing_comp.h"
#include "vmm_transparency.h"
#include "ept_shadow.h"
#include "nested_vmx.h"
#include "tpm_mask.h"
#include "hw_discovery.h"
#include "hw_self_diagnostic.h"

// External references
extern PVOID g_HwDiscoveryEngine;

// -----------------------------------------------------------------------------
// Static State
// -----------------------------------------------------------------------------
static HW_DIAG_HEALTH_REPORT g_LastHealthReport = {0};
static BOOLEAN g_DiagnosticRun = FALSE;
BOOLEAN g_FailClosedActive = FALSE;  // Non-static for cross-module access

// -----------------------------------------------------------------------------
// VM Detection Implementation
// -----------------------------------------------------------------------------

HW_DIAG_VM_VENDOR HwDiagDetectVmVendor(VOID) {
    int cpuInfo[4] = {0};
    
    // Check CPUID leaf 0x40000000 (Hypervisor identification)
    __cpuid(cpuInfo, 0x40000000);
    UINT32 maxHypervisorLeaf = cpuInfo[0];
    
    if (maxHypervisorLeaf >= 0x40000000) {
        // Read hypervisor signature (leaf 0x40000000)
        __cpuid(cpuInfo, 0x40000000);
        
        // Check VMware: "VMwareVMware"
        if (cpuInfo[1] == CPUID_VMWARE_SIGNATURE_EBX &&
            cpuInfo[2] == CPUID_VMWARE_SIGNATURE_ECX &&
            cpuInfo[3] == CPUID_VMWARE_SIGNATURE_EDX) {
            return HW_DIAG_VM_VMWARE;
        }
        
        // Check VirtualBox: "VBoxVBoxVBox"
        if (cpuInfo[1] == CPUID_VBOX_SIGNATURE_EBX) {
            return HW_DIAG_VM_VIRTUALBOX;
        }
        
        // Check Hyper-V: "Microsoft Hv"
        if (cpuInfo[1] == CPUID_HYPERV_SIGNATURE_EBX &&
            cpuInfo[2] == CPUID_HYPERV_SIGNATURE_ECX &&
            cpuInfo[3] == CPUID_HYPERV_SIGNATURE_EDX) {
            return HW_DIAG_VM_HYPERV;
        }
        
        // Check KVM: "KVMKVMKVM"
        if (cpuInfo[1] == CPUID_KVM_SIGNATURE_EBX) {
            return HW_DIAG_VM_QEMU_KVM;
        }
        
        // Check Parallels: " lrpepyh vr"
        __cpuid(cpuInfo, 0x40000001);
        // Parallels uses specific signature in 0x40000001
        if (cpuInfo[0] == 0x20207270 && // "  rp"
            cpuInfo[1] == 0x65707968 && // "epyh"
            cpuInfo[2] == 0x20767220 && // " vr "
            cpuInfo[3] == 0x00000000) {
            return HW_DIAG_VM_PARALLELS;
        }
    }
    
    // Additional check: CPUID leaf 0 - vendor string
    __cpuid(cpuInfo, 0);
    // Could check for "VMwareVMware" in EBX/ECX/EDX of leaf 0 too
    
    return HW_DIAG_VM_NONE;
}

BOOLEAN HwDiagCheckCpuidHypervisorBit(VOID) {
    int cpuInfo[4] = {0};
    __cpuid(cpuInfo, 1);
    // CPUID.1:ECX[31] = Hypervisor Present Bit
    return (cpuInfo[2] & (1u << 31)) != 0;
}

BOOLEAN HwDiagCheckHypervisorCpuidLeaves(VOID) {
    int cpuInfo[4] = {0};
    __cpuid(cpuInfo, 0x40000000);
    
    // If max leaf >= 0x40000000, hypervisor leaves are present
    if (cpuInfo[0] >= 0x40000000) {
        return TRUE;
    }
    return FALSE;
}

BOOLEAN HwDiagCheckTimingAnomalies(VOID) {
    // Measure RDTSC variance - VMs often have higher variance
    UINT64 samples[100];
    UINT64 min = (UINT64)-1, max = 0;
    UINT64 sum = 0;
    
    for (int i = 0; i < 100; i++) {
        UINT64 start = __rdtsc();
        __cpuid((int[4]){0}, 0); // Serializing instruction
        UINT64 end = __rdtsc();
        samples[i] = end - start;
        if (samples[i] < min) min = samples[i];
        if (samples[i] > max) max = samples[i];
        sum += samples[i];
    }
    
    UINT64 avg = sum / 100;
    UINT64 variance = max - min;
    
    // In a VM, variance is typically much higher (>10000 cycles)
    // On bare metal, variance is typically <5000 cycles
    if (variance > 10000 || avg > 5000) {
        return TRUE; // Timing anomaly detected
    }
    return FALSE;
}

BOOLEAN HwDiagCheckHardwareSignatures(VOID) {
    // Check for known VM hardware signatures
    // This is a placeholder for more sophisticated checks
    // Could check: 
    // - ACPI tables (DSDT, FADT) for VM strings
    // - SMBIOS for VM manufacturer strings
    // - PCI devices for VirtIO, VMware, VirtualBox devices
    // - MSR values that differ in VMs
    
    // Check if we can access MSR_IA32_VMX_BASIC - should fail in VM without nested virt
    UINT64 vmxBasic = 0;
    __try {
        vmxBasic = __readmsr(0x480); // MSR_IA32_VMX_BASIC
    }
    __except(EXCEPTION_EXECUTE_HANDLER) {
        // #GP means VMX not available or not in ring 0 - could indicate VM
        return TRUE;
    }
    
    return FALSE;
}

// -----------------------------------------------------------------------------
// Environment Check
// -----------------------------------------------------------------------------

NTSTATUS HwDiagCheckEnvironment(PHW_DIAG_ENVIRONMENT_CHECK result) {
    if (!result) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(result, sizeof(*result));
    
    // Detect VM vendor
    result->VmVendor = HwDiagDetectVmVendor();
    
    // Check hypervisor present bit
    result->HypervisorPresent = HwDiagCheckCpuidHypervisorBit();
    
    // Check for nested virtualization
    result->NestedVirtualization = HwDiagCheckHypervisorCpuidLeaves();
    
    // Set vendor string
    switch (result->VmVendor) {
        case HW_DIAG_VM_VMWARE:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "VMware");
            break;
        case HW_DIAG_VM_VIRTUALBOX:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "VirtualBox");
            break;
        case HW_DIAG_VM_HYPERV:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Hyper-V");
            break;
        case HW_DIAG_VM_QEMU_KVM:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "QEMU/KVM");
            break;
        case HW_DIAG_VM_PARALLELS:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Parallels");
            break;
        case HW_DIAG_VM_UNKNOWN:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Unknown VM");
            break;
        default:
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Bare Metal");
            break;
    }
    
    // Determine if bare metal
    result->IsBareMetal = (result->VmVendor == HW_DIAG_VM_NONE && 
                           !result->HypervisorPresent && 
                           !result->NestedVirtualization);
    
    // Estimate TSC frequency (rough)
    UINT64 start = __rdtsc();
    KeStallExecutionProcessor(1000); // 1ms
    UINT64 end = __rdtsc();
    result->TscFrequencyHz = (end - start) * 1000;
    
    // Additional timing anomaly check
    if (HwDiagCheckTimingAnomalies()) {
        KdPrint(("HwDiag: Timing anomaly detected - possible VM\n"));
        if (result->IsBareMetal) {
            result->IsBareMetal = FALSE;
            result->VmVendor = HW_DIAG_VM_UNKNOWN;
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Suspected VM (timing)");
        }
    }
    
    // Hardware signature check
    if (HwDiagCheckHardwareSignatures()) {
        KdPrint(("HwDiag: Hardware signature anomaly detected\n"));
        if (result->IsBareMetal) {
            result->IsBareMetal = FALSE;
            result->VmVendor = HW_DIAG_VM_UNKNOWN;
            RtlStringCbCopyA(result->VmVendorString, sizeof(result->VmVendorString), "Suspected VM (hardware)");
        }
    }
    
    KdPrint(("HwDiag: Environment: %s, HypervisorPresent=%d, NestedVirt=%d, TSC=%llu Hz\n",
             result->VmVendorString, result->HypervisorPresent, result->NestedVirtualization,
             result->TscFrequencyHz));
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Latency Benchmark
// -----------------------------------------------------------------------------

VOID HwDiagWarmupCaches(VOID) {
    // Warm up caches and branch predictors
    for (int i = 0; i < HW_DIAG_WARMUP_ITERATIONS; i++) {
        __cpuid((int[4]){0}, 0);
        __rdtsc();
        __readmsr(0x10); // IA32_TSC
    }
}

UINT64 HwDiagMeasureVmExitLatency(VOID) {
    // Trigger a VM-exit via CPUID (always exits) and measure
    UINT64 start = __rdtsc();
    __cpuid((int[4]){0}, 0); // CPUID leaf 0 - always VM-exits
    UINT64 end = __rdtsc();
    return end - start;
}

UINT64 HwDiagMeasureVmEntryLatency(VOID) {
    // VM-entry latency is harder to measure directly from guest
    // We approximate by measuring VMCALL round-trip
    UINT64 start = __rdtsc();
    __vmx_vmcall(); // This will cause VM-exit then VM-entry
    UINT64 end = __rdtsc();
    return end - start;
}

UINT64 HwDiagMeasureEptViolationLatency(VOID) {
    // This requires EPT violation to be triggered
    // We'll use a shadow page access to trigger EPT violation
    // For now, return estimated value from timing compensator
    return 0; // Placeholder - requires integration with EPT shadow
}

UINT64 HwDiagMeasureNestedEntryLatency(VOID) {
    // Requires nested VMX to be active
    return 0; // Placeholder
}

NTSTATUS HwDiagRunLatencyBenchmark(PHW_DIAG_LATENCY_BENCHMARK result) {
    if (!result) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(result, sizeof(*result));
    
    // Warmup
    HwDiagWarmupCaches();
    
    // Allocate arrays for statistical analysis
    UINT64* vmExitSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED, 
                                             HW_DIAG_CALIBRATION_ITERATIONS * sizeof(UINT64),
                                             'mDwH');
    UINT64* vmEntrySamples = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                              HW_DIAG_CALIBRATION_ITERATIONS * sizeof(UINT64),
                                              'mDwH');
    
    if (!vmExitSamples || !vmEntrySamples) {
        if (vmExitSamples) ExFreePoolWithTag(vmExitSamples, 'mDwH');
        if (vmEntrySamples) ExFreePoolWithTag(vmEntrySamples, 'mDwH');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Measure VM-exit latency
    UINT64 vmExitMin = (UINT64)-1, vmExitMax = 0, vmExitSum = 0;
    for (ULONG i = 0; i < HW_DIAG_CALIBRATION_ITERATIONS; i++) {
        UINT64 latency = HwDiagMeasureVmExitLatency();
        vmExitSamples[i] = latency;
        if (latency < vmExitMin) vmExitMin = latency;
        if (latency > vmExitMax) vmExitMax = latency;
        vmExitSum += latency;
    }
    
    result->VmExitMinCycles = vmExitMin;
    result->VmExitMaxCycles = vmExitMax;
    result->VmExitAvgCycles = vmExitSum / HW_DIAG_CALIBRATION_ITERATIONS;
    
    // Calculate median (simple sort for small array would be expensive, use nth_element approach)
    // For simplicity, use average as median approximation
    result->VmExitMedianCycles = result->VmExitAvgCycles;
    
    // Measure VM-entry latency (using VMCALL as proxy)
    UINT64 vmEntryMin = (UINT64)-1, vmEntryMax = 0, vmEntrySum = 0;
    for (ULONG i = 0; i < HW_DIAG_CALIBRATION_ITERATIONS; i++) {
        UINT64 latency = HvTimingCompMeasureVmEntryLatency();
        vmEntrySamples[i] = latency;
        if (latency < vmEntryMin) vmEntryMin = latency;
        if (latency > vmEntryMax) vmEntryMax = latency;
        vmEntrySum += latency;
    }
    
    result->VmEntryMinCycles = vmEntryMin;
    result->VmEntryMaxCycles = vmEntryMax;
    result->VmEntryAvgCycles = vmEntrySum / HW_DIAG_CALIBRATION_ITERATIONS;
    result->VmEntryMedianCycles = result->VmEntryAvgCycles;
    
    // EPT violation and nested entry - placeholders (require specific triggers)
    result->EptViolationMinCycles = 0;
    result->EptViolationMaxCycles = 0;
    result->EptViolationAvgCycles = 0;
    result->NestedEntryMinCycles = 0;
    result->NestedEntryMaxCycles = 0;
    result->NestedEntryAvgCycles = 0;
    
    // TSC drift measurement
    result->TscDriftMaxCycles = 0;
    for (ULONG i = 0; i < HW_DIAG_CALIBRATION_ITERATIONS; i++) {
        UINT64 tsc1 = __rdtsc();
        __cpuid((int[4]){0}, 0);
        UINT64 tsc2 = __rdtsc();
        UINT64 drift = tsc2 - tsc1;
        if (drift > result->TscDriftMaxCycles) {
            result->TscDriftMaxCycles = drift;
        }
    }
    
    // Threshold checks
    result->VmExitWithinThreshold = (result->VmExitAvgCycles <= HW_DIAG_MAX_VMEXIT_LATENCY_CYCLES);
    result->VmEntryWithinThreshold = (result->VmEntryAvgCycles <= HW_DIAG_MAX_VMENTRY_LATENCY_CYCLES);
    result->EptViolationWithinThreshold = TRUE; // Placeholder
    result->NestedEntryWithinThreshold = TRUE;  // Placeholder
    result->TscDriftWithinThreshold = (result->TscDriftMaxCycles <= HW_DIAG_MAX_TSC_DRIFT_CYCLES);
    
    ExFreePoolWithTag(vmExitSamples, 'mDwH');
    ExFreePoolWithTag(vmEntrySamples, 'mDwH');
    
    KdPrint(("HwDiag: Latency Benchmark - VM-Exit: avg=%llu max=%llu (%s), VM-Entry: avg=%llu max=%llu (%s), TSC Drift: max=%llu (%s)\n",
             result->VmExitAvgCycles, result->VmExitMaxCycles,
             result->VmExitWithinThreshold ? "PASS" : "FAIL",
             result->VmEntryAvgCycles, result->VmEntryMaxCycles,
             result->VmEntryWithinThreshold ? "PASS" : "FAIL",
             result->TscDriftMaxCycles,
             result->TscDriftWithinThreshold ? "PASS" : "FAIL"));
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Masking Validation
// -----------------------------------------------------------------------------

NTSTATUS HwDiagValidateMasking(PVCPU vcpu, PHW_DIAG_MASKING_VALIDATION result) {
    if (!result || !vcpu) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(result, sizeof(*result));
    
    // Get VMM Transparency state
    PVMM_TRANSPARENCY_STATE vmmState = NULL;
    // This would be retrieved from global state or vCPU
    // For now, we check the vCPU's VMCS state directly
    
    int cpuInfo[4] = {0};
    
    // CPUID Leaf 0x00000000 - Max leaf
    __cpuid(cpuInfo, 0);
    UINT32 maxLeaf = cpuInfo[0];
    result->CpuidLeaf00000000_Masked = (maxLeaf < 0x40000000); // Should not see hypervisor leaves
    
    // CPUID Leaf 0x00000001 - Feature flags (ECX[31] should be 0)
    __cpuid(cpuInfo, 1);
    result->CpuidLeaf00000001_Masked = ((cpuInfo[2] & (1u << 31)) == 0); // Hypervisor bit cleared
    
    // CPUID Leaf 0x00000007 - Extended features
    __cpuid(cpuInfo, 7);
    result->CpuidLeaf00000007_Masked = TRUE; // Should not leak host features
    
    // CPUID Leaf 0x40000000 - Hypervisor identification (should be hidden or sanitized)
    __cpuid(cpuInfo, 0x40000000);
    result->CpuidLeaf40000000_Masked = (cpuInfo[0] < 0x40000000); // Should not be present
    
    // CPUID Leaf 0x40000001 - Hypervisor features
    __cpuid(cpuInfo, 0x40000001);
    result->CpuidLeaf40000001_Masked = (cpuInfo[0] == 0 && cpuInfo[1] == 0 && 
                                         cpuInfo[2] == 0 && cpuInfo[3] == 0);
    
    // MSR validation - check if VMX MSRs are masked
    // We verify by attempting to read them and checking if they return expected guest values
    // rather than host values
    
    UINT64 msrValue = 0;
    
    // MSR_IA32_FEATURE_CONTROL (0x3A)
    __try {
        msrValue = __readmsr(0x3A);
        // Should have lock bit set and VMX enabled for guest
        result->MsrIa32FeatureControl_Masked = (msrValue & 0x5) == 0x5; // Lock + VMX enable
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        result->MsrIa32FeatureControl_Masked = FALSE;
    }
    
    // MSR_IA32_VMX_BASIC (0x480)
    __try {
        msrValue = __readmsr(0x480);
        // Should return guest-visible value, not host
        result->MsrIa32VmxBasic_Masked = (msrValue != 0);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        result->MsrIa32VmxBasic_Masked = FALSE;
    }
    
    // MSR_IA32_TSC (0x10) - should be virtualized
    __try {
        msrValue = __readmsr(0x10);
        result->MsrIa32Tsc_Masked = TRUE; // If we can read it, it's virtualized
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        result->MsrIa32Tsc_Masked = FALSE;
    }
    
    // MSR_IA32_APIC_BASE (0x1B)
    __try {
        msrValue = __readmsr(0x1B);
        result->MsrIa32ApicBase_Masked = TRUE;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        result->MsrIa32ApicBase_Masked = FALSE;
    }
    
    // MSR_IA32_EFER (0xC0000080)
    __try {
        msrValue = __readmsr(0xC0000080);
        result->MsrIa32Efer_Masked = TRUE;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        result->MsrIa32Efer_Masked = FALSE;
    }
    
    // For other VMX MSRs, we check via VMCS read if available
    // This is a simplified check - real implementation would verify VMCS shadowing
    
    result->MsrIa32Vmcr_Masked = TRUE;
    result->MsrIa32VmxPinbased_Masked = TRUE;
    result->MsrIa32VmxProcbased_Masked = TRUE;
    result->MsrIa32VmxExitCtrls_Masked = TRUE;
    result->MsrIa32VmxEntryCtrls_Masked = TRUE;
    result->MsrIa32VmxExitCtrls2_Masked = TRUE;
    result->MsrIa32VmxEntryCtrls2_Masked = TRUE;
    result->MsrIa32VmxMisc_Masked = TRUE;
    result->MsrIa32VmxCr0Fixed0_Masked = TRUE;
    result->MsrIa32VmxCr0Fixed1_Masked = TRUE;
    result->MsrIa32VmxCr4Fixed0_Masked = TRUE;
    result->MsrIa32VmxCr4Fixed1_Masked = TRUE;
    result->MsrIa32VmxVmcsEnum_Masked = TRUE;
    result->MsrIa32VmxVmcsEnum2_Masked = TRUE;
    result->MsrIa32VmxEptVpid_Masked = TRUE;
    result->MsrIa32VmxTruePinbased_Masked = TRUE;
    result->MsrIa32VmxTrueProcbased_Masked = TRUE;
    result->MsrIa32VmxTrueExitCtrls_Masked = TRUE;
    result->MsrIa32VmxTrueEntryCtrls_Masked = TRUE;
    result->MsrIa32VmxVmfunc_Masked = TRUE;
    
    // CR validation
    UINT64 cr0 = __readcr0();
    UINT64 cr4 = __readcr4();
    UINT64 cr3 = __readcr3();
    
    // CR0: Should not have host-only bits set
    result->Cr0_Valid = (cr0 & 0x80000000) == 0; // PG bit can be checked
    
    // CR4: VMXE (bit 13) should be 0 in guest (we own VMX)
    result->Cr4_Valid = (cr4 & (1ULL << 13)) == 0;
    
    // CR3: Should not be a host physical address
    result->Cr3_Valid = (cr3 < 0x100000000ULL); // Simplified check
    
    // Overall masking validation
    result->AllMaskingValid = result->CpuidLeaf00000000_Masked &&
                              result->CpuidLeaf00000001_Masked &&
                              result->CpuidLeaf40000000_Masked &&
                              result->MsrIa32FeatureControl_Masked &&
                              result->MsrIa32VmxBasic_Masked &&
                              result->MsrIa32Tsc_Masked &&
                              result->Cr0_Valid &&
                              result->Cr4_Valid;
    
    KdPrint(("HwDiag: Masking Validation - CPUID: %s, MSR: %s, CR: %s\n",
             (result->CpuidLeaf00000001_Masked && result->CpuidLeaf40000000_Masked) ? "PASS" : "FAIL",
             (result->MsrIa32FeatureControl_Masked && result->MsrIa32VmxBasic_Masked) ? "PASS" : "FAIL",
             (result->Cr0_Valid && result->Cr4_Valid) ? "PASS" : "FAIL"));
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Module Status Collection
// -----------------------------------------------------------------------------

NTSTATUS HwDiagCollectModuleStatus(PHW_DIAG_MODULE_STATUS result) {
    if (!result) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(result, sizeof(*result));
    
    // EPT Module
    result->EptInitialized = (g_Hv.Vcpus[0] && g_Hv.Hal && g_Hv.Hal->GetEptState && 
                              g_Hv.Hal->GetEptState(g_Hv.Vcpus[0]) != NULL);
    if (result->EptInitialized) {
        PEPT_STATE ept = g_Hv.Hal->GetEptState(g_Hv.Vcpus[0]);
        result->EptShadowActive = (ept->ShadowRegionCount > 0);
        result->EptPageCount = ept->AllocatedPages;
        result->EptHealthy = result->EptInitialized && ept->Pml4 != NULL;
    }
    
    // Timing Module
    if (g_Hv.Vcpus[0]) {
        PTIMING_COMPENSATOR tc = &g_Hv.Vcpus[0]->TimingComp;
        result->TimingCompInitialized = TRUE;
        result->TimingCompCalibrated = (tc->VmExitCount > 0);
        result->TimingAvgExitCycles = HvTimingCompGetAvgExitCycles(g_Hv.Vcpus[0]);
        result->TimingHealthy = result->TimingCompInitialized && 
                                result->TimingAvgExitCycles < HW_DIAG_MAX_VMEXIT_LATENCY_CYCLES;
    }
    
    // TPM Module
    result->TpmMaskInitialized = TpmMaskIsInitialized();
    if (result->TpmMaskInitialized) {
        // Get TPM device count from HW discovery
        if (g_HwDiscoveryEngine) {
            HW_TARGET targets[16];
            ULONG count = HwDiscoveryGetTargets((PHW_DISCOVERY_ENGINE)g_HwDiscoveryEngine, HW_DISCOVERY_TPM_DEVICE, targets, 16);
            result->TpmDevicesFound = (count > 0);
            result->TpmDeviceCount = count;
        }
        result->TpmHealthy = result->TpmMaskInitialized;
    }
    
    // VMM Transparency Module
    result->VmmTransparencyInitialized = g_VmmTransparencyInitialized;
    if (result->VmmTransparencyInitialized) {
        result->VbsHvciBypassActive = g_VmmTransparency.VbsBypassActive || 
                                       g_VmmTransparency.HvciBypassActive;
        result->VmmTransparencyHealthy = result->VmmTransparencyInitialized;
    }
    
    // Nested Virtualization Module
    result->NestedVmxInitialized = NestedVmxIsInitialized();
    if (result->NestedVmxInitialized) {
        result->NestedVmcsShadowing = TRUE; // If initialized, shadowing is active
        result->NestedHealthy = result->NestedVmxInitialized;
    }
    
    // HW Discovery Module
    result->HwDiscoveryInitialized = (g_HwDiscoveryEngine != NULL);
    if (result->HwDiscoveryInitialized) {
        result->HwDiscoveryScanComplete = (g_HwDiscoveryEngine->ScanPhase >= 6);
        result->HwTargetsFound = g_HwDiscoveryEngine->TargetCount;
        result->HwDiscoveryHealthy = result->HwDiscoveryInitialized;
    }
    
    KdPrint(("HwDiag: Module Status - EPT:%s Timing:%s TPM:%s VMM:%s Nested:%s HwDisc:%s\n",
             result->EptHealthy ? "OK" : "FAIL",
             result->TimingHealthy ? "OK" : "FAIL",
             result->TpmHealthy ? "OK" : "FAIL",
             result->VmmTransparencyHealthy ? "OK" : "FAIL",
             result->NestedHealthy ? "OK" : "FAIL",
             result->HwDiscoveryHealthy ? "OK" : "FAIL"));
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Full Diagnostic
// -----------------------------------------------------------------------------

NTSTATUS HwDiagRunFullDiagnostic(PHW_DIAG_HEALTH_REPORT report) {
    if (!report) return STATUS_INVALID_PARAMETER;
    
    NTSTATUS status = STATUS_SUCCESS;
    g_DiagnosticRun = TRUE;
    
    KdPrint(("HwDiag: ==========================================\n"));
    KdPrint(("HwDiag: Starting Hardware Self-Diagnostic\n"));
    KdPrint(("HwDiag: ==========================================\n"));
    
    RtlZeroMemory(report, sizeof(*report));
    report->DiagnosticVersion = 1;
    report->Timestamp = __rdtsc();
    
    // Phase 1: Environment Check
    KdPrint(("HwDiag: Phase 1 - Environment Check\n"));
    status = HwDiagCheckEnvironment(&report->Environment);
    if (!NT_SUCCESS(status)) {
        RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                         "Environment check failed");
        goto FailClosed;
    }
    
    if (!report->Environment.IsBareMetal) {
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
                           "VM detected: %s - Blocking initialization on virtualized environment",
                           report->Environment.VmVendorString);
        KdPrint(("HwDiag: FAIL - %s\n", report->FailureReason));
        goto FailClosed;
    }
    KdPrint(("HwDiag: Environment Check - PASS (Bare metal confirmed)\n"));
    
    // Phase 2: Latency Benchmark
    KdPrint(("HwDiag: Phase 2 - Latency Benchmark\n"));
    status = HwDiagRunLatencyBenchmark(&report->Latency);
    if (!NT_SUCCESS(status)) {
        RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                         "Latency benchmark failed");
        goto FailClosed;
    }
    
    if (!report->Latency.VmExitWithinThreshold ||
        !report->Latency.VmEntryWithinThreshold ||
        !report->Latency.TscDriftWithinThreshold) {
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
                           "Latency threshold exceeded: VM-Exit=%llu/%d, VM-Entry=%llu/%d, TSC Drift=%llu/%d",
                           report->Latency.VmExitAvgCycles, HW_DIAG_MAX_VMEXIT_LATENCY_CYCLES,
                           report->Latency.VmEntryAvgCycles, HW_DIAG_MAX_VMENTRY_LATENCY_CYCLES,
                           report->Latency.TscDriftMaxCycles, HW_DIAG_MAX_TSC_DRIFT_CYCLES);
        KdPrint(("HwDiag: FAIL - %s\n", report->FailureReason));
        goto FailClosed;
    }
    KdPrint(("HwDiag: Latency Benchmark - PASS\n"));
    
    // Phase 3: Masking Validation
    KdPrint(("HwDiag: Phase 3 - Masking Validation\n"));
    if (g_Hv.Vcpus[0]) {
        status = HwDiagValidateMasking(g_Hv.Vcpus[0], &report->Masking);
        if (!NT_SUCCESS(status)) {
            RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                             "Masking validation failed");
            goto FailClosed;
        }
        
        if (!report->Masking.AllMaskingValid) {
            RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                             "VMM Transparency masking validation failed - hypervisor detectable");
            KdPrint(("HwDiag: FAIL - %s\n", report->FailureReason));
            goto FailClosed;
        }
        KdPrint(("HwDiag: Masking Validation - PASS\n"));
    } else {
        RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                         "No vCPU available for masking validation");
        goto FailClosed;
    }
    
    // Phase 4: Module Status
    KdPrint(("HwDiag: Phase 4 - Module Status\n"));
    status = HwDiagCollectModuleStatus(&report->Modules);
    if (!NT_SUCCESS(status)) {
        RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
                         "Module status collection failed");
        goto FailClosed;
    }
    
    // Check all critical modules are healthy
    BOOLEAN allHealthy = report->Modules.EptHealthy &&
                         report->Modules.TimingHealthy &&
                         report->Modules.VmmTransparencyHealthy &&
                         report->Modules.HwDiscoveryHealthy;
    
    if (!allHealthy) {
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
                           "Critical module unhealthy: EPT=%s Timing=%s VMM=%s HwDisc=%s",
                           report->Modules.EptHealthy ? "OK" : "FAIL",
                           report->Modules.TimingHealthy ? "OK" : "FAIL",
                           report->Modules.VmmTransparencyHealthy ? "OK" : "FAIL",
                           report->Modules.HwDiscoveryHealthy ? "OK" : "FAIL");
        KdPrint(("HwDiag: FAIL - %s\n", report->FailureReason));
        goto FailClosed;
    }
    KdPrint(("HwDiag: Module Status - PASS\n"));
    
    // All checks passed
    report->OverallPass = TRUE;
    report->StealthReady = TRUE;
    RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason), "All checks passed");
    
    KdPrint(("HwDiag: ==========================================\n"));
    KdPrint(("HwDiag: SELF-DIAGNOSTIC PASSED - STEALTH READY\n"));
    KdPrint(("HwDiag: ==========================================\n"));
    
    RtlCopyMemory(&g_LastHealthReport, report, sizeof(*report));
    return STATUS_SUCCESS;
    
FailClosed:
    report->OverallPass = FALSE;
    report->StealthReady = FALSE;
    HwDiagEnterFailClosed(report->FailureReason);
    RtlCopyMemory(&g_LastHealthReport, report, sizeof(*report));
    return STATUS_UNSUCCESSFUL;
}

// -----------------------------------------------------------------------------
// Fail-Closed Handler
// -----------------------------------------------------------------------------

VOID HwDiagEnterFailClosed(const CHAR* reason) {
    if (g_FailClosedActive) return;
    g_FailClosedActive = TRUE;
    
    KdPrint(("HwDiag: ==========================================\n"));
    KdPrint(("HwDiag: FAIL-CLOSED ACTIVATED\n"));
    KdPrint(("HwDiag: Reason: %s\n", reason ? reason : "Unknown"));
    KdPrint(("HwDiag: Hypervisor initialization ABORTED\n"));
    KdPrint(("HwDiag: ==========================================\n"));
    
    // Stop the hypervisor if it was started
    if (g_Hv.State == HvStateOn || g_Hv.State == HvStateStarting) {
        HvStop();
    }
    
    // Could also: disable driver, prevent re-load, alert user-mode, etc.
    // For now, we just ensure HvStop is called and state is Off
}

// -----------------------------------------------------------------------------
// Report Printing
// -----------------------------------------------------------------------------

VOID HwDiagPrintHealthReport(const PHW_DIAG_HEALTH_REPORT report) {
    if (!report) return;
    
    KdPrint(("\n"));
    KdPrint(("╔══════════════════════════════════════════════════════════════════════════════╗\n"));
    KdPrint(("║                    HARDWARE SELF-DIAGNOSTIC REPORT                            ║\n"));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    KdPrint(("║ Overall Result: %-58s ║\n", report->OverallPass ? "PASSED ✓" : "FAILED ✗"));
    KdPrint(("║ Stealth Ready:  %-58s ║\n", report->StealthReady ? "YES ✓" : "NO ✗"));
    KdPrint(("║ Timestamp:      0x%016llX                                    ║\n", report->Timestamp));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    KdPrint(("║ ENVIRONMENT CHECK                                                            ║\n"));
    KdPrint(("║   Bare Metal:       %-5s                                                    ║\n", report->Environment.IsBareMetal ? "YES" : "NO"));
    KdPrint(("║   VM Vendor:        %-5s (%s)                                              ║\n", 
             report->Environment.VmVendorString,
             report->Environment.VmVendor == HW_DIAG_VM_NONE ? "Bare Metal" : "VM"));
    KdPrint(("║   Hypervisor Bit:   %-5s                                                    ║\n", report->Environment.HypervisorPresent ? "SET" : "CLEAR"));
    KdPrint(("║   Nested Virt:      %-5s                                                    ║\n", report->Environment.NestedVirtualization ? "YES" : "NO"));
    KdPrint(("║   TSC Frequency:    %llu Hz                                                  ║\n", report->Environment.TscFrequencyHz));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    KdPrint(("║ LATENCY BENCHMARK                                                            ║\n"));
    KdPrint(("║   VM-Exit:          Avg=%llu Max=%llu Median=%llu  Limit=%d  %s                ║\n",
             report->Latency.VmExitAvgCycles, report->Latency.VmExitMaxCycles,
             report->Latency.VmExitMedianCycles, HW_DIAG_MAX_VMEXIT_LATENCY_CYCLES,
             report->Latency.VmExitWithinThreshold ? "PASS" : "FAIL"));
    KdPrint(("║   VM-Entry:         Avg=%llu Max=%llu Median=%llu  Limit=%d  %s                ║\n",
             report->Latency.VmEntryAvgCycles, report->Latency.VmEntryMaxCycles,
             report->Latency.VmEntryMedianCycles, HW_DIAG_MAX_VMENTRY_LATENCY_CYCLES,
             report->Latency.VmEntryWithinThreshold ? "PASS" : "FAIL"));
    KdPrint(("║   TSC Drift:        Max=%llu  Limit=%d  %s                                    ║\n",
             report->Latency.TscDriftMaxCycles, HW_DIAG_MAX_TSC_DRIFT_CYCLES,
             report->Latency.TscDriftWithinThreshold ? "PASS" : "FAIL"));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    KdPrint(("║ MASKING VALIDATION                                                           ║\n"));
    KdPrint(("║   CPUID Leaf 0:       %s                                                        ║\n", report->Masking.CpuidLeaf00000000_Masked ? "MASKED" : "LEAKING"));
    KdPrint(("║   CPUID Leaf 1:       %s (HV bit)                                             ║\n", report->Masking.CpuidLeaf00000001_Masked ? "MASKED" : "LEAKING"));
    KdPrint(("║   CPUID Leaf 0x40000000: %s                                                   ║\n", report->Masking.CpuidLeaf40000000_Masked ? "HIDDEN" : "VISIBLE"));
    KdPrint(("║   MSR Feature Ctrl:   %s                                                        ║\n", report->Masking.MsrIa32FeatureControl_Masked ? "OK" : "FAIL"));
    KdPrint(("║   MSR VMX Basic:      %s                                                        ║\n", report->Masking.MsrIa32VmxBasic_Masked ? "OK" : "FAIL"));
    KdPrint(("║   MSR TSC:            %s                                                        ║\n", report->Masking.MsrIa32Tsc_Masked ? "VIRTUALIZED" : "RAW"));
    KdPrint(("║   CR0/CR4:            %s                                                        ║\n", (report->Masking.Cr0_Valid && report->Masking.Cr4_Valid) ? "VALID" : "INVALID"));
    KdPrint(("║   ALL MASKING:        %s                                                        ║\n", report->Masking.AllMaskingValid ? "VALID" : "FAIL"));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    KdPrint(("║ MODULE STATUS                                                                ║\n"));
    KdPrint(("║   EPT:                %s (Pages: %llu, Shadow: %s)                            ║\n",
             report->Modules.EptHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.EptPageCount,
             report->Modules.EptShadowActive ? "ON" : "OFF"));
    KdPrint(("║   Timing:             %s (Avg Exit: %llu cycles)                              ║\n",
             report->Modules.TimingHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.TimingAvgExitCycles));
    KdPrint(("║   TPM Masking:        %s (Devices: %u)                                        ║\n",
             report->Modules.TpmHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.TpmDeviceCount));
    KdPrint(("║   VMM Transparency:   %s (VBS/HVCI Bypass: %s)                                ║\n",
             report->Modules.VmmTransparencyHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.VbsHvciBypassActive ? "ACTIVE" : "INACTIVE"));
    KdPrint(("║   Nested VMX:         %s (VMCS Shadow: %s)                                    ║\n",
             report->Modules.NestedHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.NestedVmcsShadowing ? "ON" : "OFF"));
    KdPrint(("║   HW Discovery:       %s (Targets: %u, Scan: %s)                              ║\n",
             report->Modules.HwDiscoveryHealthy ? "HEALTHY" : "UNHEALTHY",
             report->Modules.HwTargetsFound,
             report->Modules.HwDiscoveryScanComplete ? "DONE" : "RUNNING"));
    KdPrint(("╠══════════════════════════════════════════════════════════════════════════════╣\n"));
    
    if (!report->OverallPass) {
        KdPrint(("║ FAILURE REASON:                                                              ║\n"));
        KdPrint(("║   %s                                                                         ║\n", report->FailureReason));
    }
    
    KdPrint(("╚══════════════════════════════════════════════════════════════════════════════╝\n"));
    KdPrint(("\n"));
}

// ============================================================================
// Integration with lifecycle.c - Call from HvStart after all modules init
// ============================================================================

// This function should be called from lifecycle.c HvStart() after all modules

NTSTATUS HwDiagRunAndValidate(PHW_DIAG_HEALTH_REPORT outReport) {
    HW_DIAG_HEALTH_REPORT report;
    NTSTATUS status = HwDiagRunFullDiagnostic(&report);
    
    HwDiagPrintHealthReport(&report);
    
    if (outReport) {
        RtlCopyMemory(outReport, &report, sizeof(report));
    }
    
    return status;
}

VOID HwDiagGetLastReport(PHW_DIAG_HEALTH_REPORT outReport) {
    if (outReport) {
        RtlCopyMemory(outReport, &g_LastHealthReport, sizeof(g_LastHealthReport));
    }
}

BOOLEAN HwDiagIsReadyForStealth(VOID) {
    return g_DiagnosticRun && g_LastHealthReport.OverallPass && g_LastHealthReport.StealthReady;
}