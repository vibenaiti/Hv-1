// ============================================================================


// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include <string.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "ept_shadow.h"
#include "timing_comp.h"
#include "sprint4/hv_spoofing_engine.h"

// ============================================================================
// Global State
// ============================================================================
SPOOFING_ENGINE g_SpoofingEngine = {0};

// ============================================================================
// Default Profile Definitions
// ============================================================================
static VOID SpoofingInitDefaultProfiles(VOID)
{
    // Profile 0: Stealth Extreme
    SPOOF_PROFILE* extreme = &g_SpoofingEngine.Profiles[0];
    RtlStringCbCopyA(extreme->Name, sizeof(extreme->Name), "Stealth_Extreme");
    extreme->Type = SPOOF_PROFILE_STEALTH_EXTREME;
    extreme->Active = FALSE;
    extreme->MaxLatencyBudgetCycles = 50000;  // 50K cycles
    extreme->MaxJitterBudgetCycles = 10000;   // 10K cycles
    
    // Profile 1: Stealth Balanced
    SPOOF_PROFILE* balanced = &g_SpoofingEngine.Profiles[1];
    RtlStringCbCopyA(balanced->Name, sizeof(balanced->Name), "Stealth_Balanced");
    balanced->Type = SPOOF_PROFILE_STEALTH_BALANCED;
    balanced->Active = FALSE;
    balanced->MaxLatencyBudgetCycles = 30000; // 30K cycles
    balanced->MaxJitterBudgetCycles = 5000;   // 5K cycles
    
    // Profile 2: Performance
    SPOOF_PROFILE* perf = &g_SpoofingEngine.Profiles[2];
    RtlStringCbCopyA(perf->Name, sizeof(perf->Name), "Performance");
    perf->Type = SPOOF_PROFILE_PERFORMANCE;
    perf->Active = FALSE;
    perf->MaxLatencyBudgetCycles = 15000;     // 15K cycles
    perf->MaxJitterBudgetCycles = 2000;       // 2K cycles
    
    // Profile 3: Custom
    SPOOF_PROFILE* custom = &g_SpoofingEngine.Profiles[3];
    RtlStringCbCopyA(custom->Name, sizeof(custom->Name), "Custom");
    custom->Type = SPOOF_PROFILE_CUSTOM;
    custom->Active = FALSE;
    custom->MaxLatencyBudgetCycles = 25000;
    custom->MaxJitterBudgetCycles = 5000;
    
    g_SpoofingEngine.ProfileCount = 4;
    

    SpoofingAddMsrEntry(0, MSR_IA32_TSC_AUX, 0x13371337, TRUE, FALSE, SPOOF_MSR_TSC_AUX);
    SpoofingAddMsrEntry(0, MSR_IA32_PLATFORM_ID, 0x8000000000000000ULL, TRUE, FALSE, SPOOF_MSR_PLATFORM_ID);
    SpoofingAddMsrEntry(0, MSR_IA32_FEATURE_CONTROL, 0x5, TRUE, TRUE, SPOOF_MSR_FEATURE_CONTROL);
    
    // CPUID leaf 1: Hide hypervisor bit, adjust features
    SpoofingAddCpuidEntry(0, 1, 0, 
        0x00800F32,  // EAX: Family 6, Model 0x80 (Skylake), Stepping 2
        0x00000800,  // EBX: Brand ID 0, CLFLUSH 8, 12 threads
        0xFC003FFF,  // ECX: Features (SSE3, MONITOR, DS-CPL, VMX, EST, TM2, SSSE3, CNXT-ID, FMA, CMPXCHG16B, xTPR, PDCM, PCID, SSE4.1, SSE4.2, x2APIC, MOVBE, POPCNT, AES, XSAVE, AVX, F16C, RDRAND)
        0xBFEBFBFF,  // EDX: Features (FPU, VME, DE, PSE, TSC, MSR, PAE, MCE, CX8, APIC, SEP, MTRR, PGE, MCA, CMOV, PAT, PSE-36, CLFLUSH, DS, ACPI, MMX, FXSR, SSE, SSE2, SS, HTT, TM, PBE)
        SPOOF_CPUID_LEAF_1);
    
    // CPUID leaf 0: Vendor string
    SpoofingAddCpuidEntry(0, 0, 0,
        0x00000013,  // Max leaf = 19
        0x756E6547,  // "Genu"
        0x6C65746E,  // "inte"
        0x49656E69,  // "lInt"
        SPOOF_CPUID_LEAF_0);
    
    // CR Shadowing for Stealth Extreme
    SpoofingAddCrEntry(0, SPOOF_CR0, 0xE0050033, 0x60000000, FALSE, TRUE);  // Shadow WP, CD, NW
    SpoofingAddCrEntry(0, SPOOF_CR4, 0x001606F0, 0x00000000, FALSE, TRUE);  // Shadow all
    
    // Pre-populate Balanced with essential entries
    SpoofingAddMsrEntry(1, MSR_IA32_TSC_AUX, 0x13371337, TRUE, FALSE, SPOOF_MSR_TSC_AUX);
    SpoofingAddCpuidEntry(1, 1, 0,
        0x00800F32, 0x00000800, 0xFC003FFF, 0xBFEBFBFF,
        SPOOF_CPUID_LEAF_1);
}

// ============================================================================
// Initialization / Cleanup
// ============================================================================
NTSTATUS SpoofingEngineInit(VOID)
{
    if (g_SpoofingEngine.Initialized) return STATUS_SUCCESS;
    
    KdPrint(("SpoofingEngine: Initializing Stealth Spoofing Engine...\n"));
    
    KeInitializeSpinLock(&g_SpoofingEngine.Lock);
    RtlZeroMemory(&g_SpoofingEngine, sizeof(g_SpoofingEngine));
    
    // Initialize default profiles
    SpoofingInitDefaultProfiles();
    
    g_SpoofingEngine.Initialized = TRUE;
    g_SpoofingEngine.Enabled = TRUE;
    g_SpoofingEngine.LatencyMonitoringEnabled = TRUE;
    g_SpoofingEngine.LatencyThresholdCycles = 25000;
    g_SpoofingEngine.PciConfigSpaceInterceptEnabled = FALSE;
    g_SpoofingEngine.PciConfigAddressPort = 0xCF8;
    g_SpoofingEngine.PciConfigDataPort = 0xCFC;
    
    KdPrint(("SpoofingEngine: Initialized with %u default profiles\n", g_SpoofingEngine.ProfileCount));
    return STATUS_SUCCESS;
}

VOID SpoofingEngineCleanup(VOID)
{
    if (!g_SpoofingEngine.Initialized) return;
    
    KdPrint(("SpoofingEngine: Cleaning up...\n"));
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    g_SpoofingEngine.Enabled = FALSE;
    
    // Clean up EPT shadow pages for all profiles
    for (UINT32 i = 0; i < g_SpoofingEngine.ProfileCount; i++) {
        SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[i];
        for (UINT32 j = 0; j < profile->EptShadowCount; j++) {
            // EPT shadow pages are managed by EPT Shadow Manager
            // Just clear the entry
            RtlZeroMemory(&profile->EptShadows[j], sizeof(SPOOF_EPT_SHADOW_PAGE));
        }
        profile->EptShadowCount = 0;
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    
    g_SpoofingEngine.Initialized = FALSE;
    KdPrint(("SpoofingEngine: Cleanup complete\n"));
}

BOOLEAN SpoofingEngineIsEnabled(VOID)
{
    return g_SpoofingEngine.Initialized && g_SpoofingEngine.Enabled;
}

VOID SpoofingEngineEnable(BOOLEAN enable)
{
    g_SpoofingEngine.Enabled = enable;
}

// ============================================================================
// Profile Management
// ============================================================================
NTSTATUS SpoofingProfileCreate(PSPOOF_PROFILE* outProfile, const CHAR* name, SPOOF_PROFILE_TYPE type)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (g_SpoofingEngine.ProfileCount >= SPOOF_MAX_PROFILES) return STATUS_INSUFFICIENT_RESOURCES;
    if (!name) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    UINT32 index = g_SpoofingEngine.ProfileCount;
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[index];
    RtlZeroMemory(profile, sizeof(SPOOF_PROFILE));
    
    RtlStringCbCopyA(profile->Name, sizeof(profile->Name), name);
    profile->Type = type;
    profile->Active = FALSE;
    
    // Default latency budgets based on profile type
    switch (type) {
        case SPOOF_PROFILE_STEALTH_EXTREME:
            profile->MaxLatencyBudgetCycles = 50000;
            profile->MaxJitterBudgetCycles = 10000;
            break;
        case SPOOF_PROFILE_STEALTH_BALANCED:
            profile->MaxLatencyBudgetCycles = 30000;
            profile->MaxJitterBudgetCycles = 5000;
            break;
        case SPOOF_PROFILE_PERFORMANCE:
            profile->MaxLatencyBudgetCycles = 15000;
            profile->MaxJitterBudgetCycles = 2000;
            break;
        default:
            profile->MaxLatencyBudgetCycles = 25000;
            profile->MaxJitterBudgetCycles = 5000;
            break;
    }
    
    g_SpoofingEngine.ProfileCount++;
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    
    if (outProfile) *outProfile = profile;
    KdPrint(("SpoofingEngine: Created profile '%s' at index %u\n", name, index));
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingProfileActivate(UINT32 profileIndex)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    // Deactivate current
    if (g_SpoofingEngine.ActiveProfileIndex != 0xFFFFFFFF) {
        g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex].Active = FALSE;
    }
    
    // Activate new
    g_SpoofingEngine.ActiveProfileIndex = profileIndex;
    g_SpoofingEngine.Profiles[profileIndex].Active = TRUE;
    
    // Apply profile to VMCS (MSR bitmap, CR masks, etc.)
    // This would typically require VMCS updates on all vCPUs
    // For now, the dispatch handlers check the active profile
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    
    KdPrint(("SpoofingEngine: Activated profile '%s' (index %u)\n", 
             g_SpoofingEngine.Profiles[profileIndex].Name, profileIndex));
    return STATUS_SUCCESS;
}

VOID SpoofingProfileDeactivate(VOID)
{
    if (!g_SpoofingEngine.Initialized) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    if (g_SpoofingEngine.ActiveProfileIndex != 0xFFFFFFFF) {
        g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex].Active = FALSE;
        g_SpoofingEngine.ActiveProfileIndex = 0xFFFFFFFF;
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
}

PSPOOF_PROFILE SpoofingGetActiveProfile(VOID)
{
    if (!g_SpoofingEngine.Initialized) return NULL;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return NULL;
    return &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
}

NTSTATUS SpoofingProfileClone(UINT32 srcIndex, UINT32* dstIndex, const CHAR* newName)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (srcIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    if (g_SpoofingEngine.ProfileCount >= SPOOF_MAX_PROFILES) return STATUS_INSUFFICIENT_RESOURCES;
    if (!newName) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    UINT32 index = g_SpoofingEngine.ProfileCount;
    SPOOF_PROFILE* src = &g_SpoofingEngine.Profiles[srcIndex];
    SPOOF_PROFILE* dst = &g_SpoofingEngine.Profiles[index];
    
    RtlCopyMemory(dst, src, sizeof(SPOOF_PROFILE));
    RtlStringCbCopyA(dst->Name, sizeof(dst->Name), newName);
    dst->Active = FALSE;
    
    g_SpoofingEngine.ProfileCount++;
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    
    if (dstIndex) *dstIndex = index;
    return STATUS_SUCCESS;
}

VOID SpoofingProfileDelete(UINT32 index)
{
    if (!g_SpoofingEngine.Initialized) return;
    if (index >= g_SpoofingEngine.ProfileCount) return;
    if (index < 4) return; // Don't delete built-in profiles
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    // Shift profiles down
    for (UINT32 i = index; i < g_SpoofingEngine.ProfileCount - 1; i++) {
        RtlCopyMemory(&g_SpoofingEngine.Profiles[i], 
                      &g_SpoofingEngine.Profiles[i + 1], 
                      sizeof(SPOOF_PROFILE));
    }
    
    RtlZeroMemory(&g_SpoofingEngine.Profiles[g_SpoofingEngine.ProfileCount - 1], sizeof(SPOOF_PROFILE));
    g_SpoofingEngine.ProfileCount--;
    
    // Adjust active index
    if (g_SpoofingEngine.ActiveProfileIndex == index) {
        g_SpoofingEngine.ActiveProfileIndex = 0xFFFFFFFF;
    } else if (g_SpoofingEngine.ActiveProfileIndex > index) {
        g_SpoofingEngine.ActiveProfileIndex--;
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
}

VOID SpoofingProfileResetToDefaults(UINT32 index)
{
    if (!g_SpoofingEngine.Initialized) return;
    if (index >= g_SpoofingEngine.ProfileCount) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[index];
    BOOLEAN wasActive = profile->Active;
    SPOOF_PROFILE_TYPE type = profile->Type;
    
    RtlZeroMemory(profile, sizeof(SPOOF_PROFILE));
    profile->Type = type;
    profile->Active = wasActive;
    
    switch (type) {
        case SPOOF_PROFILE_STEALTH_EXTREME:
            RtlStringCbCopyA(profile->Name, sizeof(profile->Name), "Stealth_Extreme");
            profile->MaxLatencyBudgetCycles = 50000;
            profile->MaxJitterBudgetCycles = 10000;
            break;
        case SPOOF_PROFILE_STEALTH_BALANCED:
            RtlStringCbCopyA(profile->Name, sizeof(profile->Name), "Stealth_Balanced");
            profile->MaxLatencyBudgetCycles = 30000;
            profile->MaxJitterBudgetCycles = 5000;
            break;
        case SPOOF_PROFILE_PERFORMANCE:
            RtlStringCbCopyA(profile->Name, sizeof(profile->Name), "Performance");
            profile->MaxLatencyBudgetCycles = 15000;
            profile->MaxJitterBudgetCycles = 2000;
            break;
        default:
            RtlStringCbCopyA(profile->Name, sizeof(profile->Name), "Custom");
            profile->MaxLatencyBudgetCycles = 25000;
            profile->MaxJitterBudgetCycles = 5000;
            break;
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
}

// ============================================================================

// ============================================================================
NTSTATUS SpoofingAddMsrEntry(UINT32 profileIndex, UINT32 msrIndex, UINT64 spoofValue,
                              BOOLEAN interceptRead, BOOLEAN interceptWrite, SPOOF_MSR_TYPE type)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    if (profile->MsrCount >= SPOOF_MAX_MSR_ENTRIES) {
        KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Check for existing entry
    for (UINT32 i = 0; i < profile->MsrCount; i++) {
        if (profile->MsrEntries[i].MsrIndex == msrIndex) {
            // Update existing
            profile->MsrEntries[i].SpoofValue = spoofValue;
            profile->MsrEntries[i].InterceptRead = interceptRead;
            profile->MsrEntries[i].InterceptWrite = interceptWrite;
            profile->MsrEntries[i].Type = type;
            profile->MsrEntries[i].Active = TRUE;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    // Add new
    SPOOF_MSR_ENTRY* entry = &profile->MsrEntries[profile->MsrCount++];
    entry->MsrIndex = msrIndex;
    entry->SpoofValue = spoofValue;
    entry->OriginalValue = __readmsr(msrIndex);
    entry->InterceptRead = interceptRead;
    entry->InterceptWrite = interceptWrite;
    entry->Active = TRUE;
    entry->Type = type;
    RtlStringCbPrintfA(entry->Description, sizeof(entry->Description), "MSR 0x%X", msrIndex);
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingRemoveMsrEntry(UINT32 profileIndex, UINT32 msrIndex)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->MsrCount; i++) {
        if (profile->MsrEntries[i].MsrIndex == msrIndex) {
            // Shift remaining entries
            for (UINT32 j = i; j < profile->MsrCount - 1; j++) {
                RtlCopyMemory(&profile->MsrEntries[j], &profile->MsrEntries[j + 1], sizeof(SPOOF_MSR_ENTRY));
            }
            profile->MsrCount--;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

VOID SpoofingUpdateMsrValue(UINT32 profileIndex, UINT32 msrIndex, UINT64 newValue)
{
    if (!g_SpoofingEngine.Initialized) return;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->MsrCount; i++) {
        if (profile->MsrEntries[i].MsrIndex == msrIndex) {
            profile->MsrEntries[i].SpoofValue = newValue;
            break;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
}

BOOLEAN SpoofingHandleMsrRead(PVCPU vcpu, UINT32 msrIndex, UINT64* outValue)
{
    if (!g_SpoofingEngine.Enabled) return FALSE;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return FALSE;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return FALSE;
    
    for (UINT32 i = 0; i < profile->MsrCount; i++) {
        SPOOF_MSR_ENTRY* entry = &profile->MsrEntries[i];
        if (entry->Active && entry->MsrIndex == msrIndex && entry->InterceptRead) {
            *outValue = entry->SpoofValue;
            profile->MsrInterceptions++;
            profile->TotalInterceptions++;
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN SpoofingHandleMsrWrite(PVCPU vcpu, UINT32 msrIndex, UINT64 value)
{
    if (!g_SpoofingEngine.Enabled) return FALSE;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return FALSE;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return FALSE;
    
    for (UINT32 i = 0; i < profile->MsrCount; i++) {
        SPOOF_MSR_ENTRY* entry = &profile->MsrEntries[i];
        if (entry->Active && entry->MsrIndex == msrIndex && entry->InterceptWrite) {
            // Optionally log or modify the write
            entry->OriginalValue = value; // Track what guest tried to write
            profile->MsrInterceptions++;
            profile->TotalInterceptions++;
            return TRUE; // Indicates we handled it
        }
    }
    return FALSE;
}

// ============================================================================

// ============================================================================
NTSTATUS SpoofingAddCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf,
                                UINT32 eax, UINT32 ebx, UINT32 ecx, UINT32 edx, SPOOF_CPUID_LEAF_TYPE type)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    if (profile->CpuidCount >= SPOOF_MAX_CPUID_LEAVES) {
        KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Check for existing
    for (UINT32 i = 0; i < profile->CpuidCount; i++) {
        if (profile->CpuidEntries[i].Leaf == leaf && profile->CpuidEntries[i].SubLeaf == subleaf) {
            profile->CpuidEntries[i].EaxOut = eax;
            profile->CpuidEntries[i].EbxOut = ebx;
            profile->CpuidEntries[i].EcxOut = ecx;
            profile->CpuidEntries[i].EdxOut = edx;
            profile->CpuidEntries[i].Active = TRUE;
            profile->CpuidEntries[i].Type = type;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    // Add new
    SPOOF_CPUID_ENTRY* entry = &profile->CpuidEntries[profile->CpuidCount++];
    entry->Leaf = leaf;
    entry->SubLeaf = subleaf;
    entry->EaxOut = eax;
    entry->EbxOut = ebx;
    entry->EcxOut = ecx;
    entry->EdxOut = edx;
    entry->Active = TRUE;
    entry->Type = type;
    RtlStringCbPrintfA(entry->Description, sizeof(entry->Description), "CPUID 0x%X:0x%X", leaf, subleaf);
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingRemoveCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->CpuidCount; i++) {
        if (profile->CpuidEntries[i].Leaf == leaf && profile->CpuidEntries[i].SubLeaf == subleaf) {
            for (UINT32 j = i; j < profile->CpuidCount - 1; j++) {
                RtlCopyMemory(&profile->CpuidEntries[j], &profile->CpuidEntries[j + 1], sizeof(SPOOF_CPUID_ENTRY));
            }
            profile->CpuidCount--;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

VOID SpoofingUpdateCpuidEntry(UINT32 profileIndex, UINT32 leaf, UINT32 subleaf,
                               UINT32 eax, UINT32 ebx, UINT32 ecx, UINT32 edx)
{
    if (!g_SpoofingEngine.Initialized) return;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->CpuidCount; i++) {
        if (profile->CpuidEntries[i].Leaf == leaf && profile->CpuidEntries[i].SubLeaf == subleaf) {
            profile->CpuidEntries[i].EaxOut = eax;
            profile->CpuidEntries[i].EbxOut = ebx;
            profile->CpuidEntries[i].EcxOut = ecx;
            profile->CpuidEntries[i].EdxOut = edx;
            break;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
}

VOID SpoofingHandleCpuid(PVCPU vcpu, PGUEST_REGS regs)
{
    if (!g_SpoofingEngine.Enabled) return;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return;
    
    UINT32 leaf = (UINT32)regs->Rax;
    UINT32 subleaf = (UINT32)regs->Rcx;
    
    for (UINT32 i = 0; i < profile->CpuidCount; i++) {
        SPOOF_CPUID_ENTRY* entry = &profile->CpuidEntries[i];
        if (entry->Active && entry->Leaf == leaf && entry->SubLeaf == subleaf) {
            regs->Rax = entry->EaxOut;
            regs->Rbx = entry->EbxOut;
            regs->Rcx = entry->EcxOut;
            regs->Rdx = entry->EdxOut;
            profile->CpuidInterceptions++;
            profile->TotalInterceptions++;
            return;
        }
    }
}

// ============================================================================
// CR Shadowing
// ============================================================================
NTSTATUS SpoofingAddCrEntry(UINT32 profileIndex, SPOOF_CR_TYPE crType,
                             UINT64 guestValue, UINT64 shadowMask,
                             BOOLEAN interceptRead, BOOLEAN interceptWrite)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    if (crType >= SPOOF_CR_MAX) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    if (profile->CrCount >= SPOOF_MAX_CR_MASKS) {
        KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Check for existing
    for (UINT32 i = 0; i < profile->CrCount; i++) {
        if (profile->CrEntries[i].CrType == crType) {
            profile->CrEntries[i].GuestValue = guestValue;
            profile->CrEntries[i].ShadowMask = shadowMask;
            profile->CrEntries[i].InterceptRead = interceptRead;
            profile->CrEntries[i].InterceptWrite = interceptWrite;
            profile->CrEntries[i].Active = TRUE;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    // Add new
    SPOOF_CR_ENTRY* entry = &profile->CrEntries[profile->CrCount++];
    entry->CrType = crType;
    entry->GuestValue = guestValue;
    entry->HostValue = 0; // Will be set on first intercept
    entry->ShadowMask = shadowMask;
    entry->InterceptRead = interceptRead;
    entry->InterceptWrite = interceptWrite;
    entry->Active = TRUE;
    RtlStringCbPrintfA(entry->Description, sizeof(entry->Description), "CR%u", crType);
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingRemoveCrEntry(UINT32 profileIndex, SPOOF_CR_TYPE crType)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->CrCount; i++) {
        if (profile->CrEntries[i].CrType == crType) {
            for (UINT32 j = i; j < profile->CrCount - 1; j++) {
                RtlCopyMemory(&profile->CrEntries[j], &profile->CrEntries[j + 1], sizeof(SPOOF_CR_ENTRY));
            }
            profile->CrCount--;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

VOID SpoofingHandleCrAccess(PVCPU vcpu, PGUEST_REGS regs, ULONG exitQualification)
{
    if (!g_SpoofingEngine.Enabled) return;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return;
    
    // Exit qualification bits:
    // 0-3: CR number
    // 4: Access type (0=read, 1=write)
    // 6: Register type (0=CR, 1=DR)
    UINT32 crNum = exitQualification & 0xF;
    BOOLEAN isWrite = (exitQualification & (1 << 4)) != 0;
    
    SPOOF_CR_TYPE crType = (SPOOF_CR_TYPE)crNum;
    if (crType >= SPOOF_CR_MAX) return;
    
    for (UINT32 i = 0; i < profile->CrCount; i++) {
        SPOOF_CR_ENTRY* entry = &profile->CrEntries[i];
        if (entry->Active && entry->CrType == crType) {
            if (isWrite && entry->InterceptWrite) {
                // Guest writing CR - capture host value, apply guest value with shadow mask
                UINT64 guestVal = regs->Rax; // Value in RAX for MOV CRx, RAX
                entry->HostValue = guestVal; // Store what guest wanted
                // Apply shadow mask: preserve host bits where mask=0, use guest bits where mask=1
                UINT64 actualVal = (entry->HostValue & entry->ShadowMask) | (~entry->ShadowMask & entry->GuestValue);
                regs->Rax = (UINT32)actualVal;
                profile->CrInterceptions++;
                profile->TotalInterceptions++;
            } else if (!isWrite && entry->InterceptRead) {

                regs->Rax = (UINT32)entry->GuestValue;
                regs->Rdx = (UINT32)(entry->GuestValue >> 32);
                profile->CrInterceptions++;
                profile->TotalInterceptions++;
            }
            break;
        }
    }
    
    // Advance RIP
    UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
    UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
    HvVmWrite(VMCS_GUEST_RIP, rip + len);
}

// ============================================================================
// EPT Shadow Pages (Memory View Splitting)
// ============================================================================
NTSTATUS SpoofingAddEptShadowPage(UINT32 profileIndex, UINT64 guestGpa, UINT64 hostGpa,
                                   UINT32 pageCount, BOOLEAN readRedirect, BOOLEAN writeRedirect)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    if (pageCount == 0) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    if (profile->EptShadowCount >= SPOOF_MAX_EPT_SHADOW_PAGES) {
        KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    SPOOF_EPT_SHADOW_PAGE* entry = &profile->EptShadows[profile->EptShadowCount++];
    entry->GuestGpa = guestGpa;
    entry->HostGpa = hostGpa;
    entry->ShadowGpa = hostGpa; // Default: shadow = host (will be customized)
    entry->PageCount = pageCount;
    entry->Permissions = 0x7; // RWX
    entry->ReadRedirect = readRedirect;
    entry->WriteRedirect = writeRedirect;
    entry->Active = TRUE;
    RtlStringCbPrintfA(entry->Description, sizeof(entry->Description), 
                       "EPT Shadow GPA 0x%llX->0x%llX (%u pages)", guestGpa, hostGpa, pageCount);
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingRemoveEptShadowPage(UINT32 profileIndex, UINT64 guestGpa)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->EptShadowCount; i++) {
        if (profile->EptShadows[i].GuestGpa == guestGpa) {
            for (UINT32 j = i; j < profile->EptShadowCount - 1; j++) {
                RtlCopyMemory(&profile->EptShadows[j], &profile->EptShadows[j + 1], sizeof(SPOOF_EPT_SHADOW_PAGE));
            }
            profile->EptShadowCount--;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

BOOLEAN SpoofingHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual)
{
    if (!g_SpoofingEngine.Enabled) return FALSE;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return FALSE;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return FALSE;
    
    // Check if this GPA matches any of our shadow pages
    for (UINT32 i = 0; i < profile->EptShadowCount; i++) {
        SPOOF_EPT_SHADOW_PAGE* entry = &profile->EptShadows[i];
        if (!entry->Active) continue;
        
        UINT64 pageStart = entry->GuestGpa;
        UINT64 pageEnd = pageStart + (entry->PageCount * PAGE_SIZE);
        
        if (gpa >= pageStart && gpa < pageEnd) {
            // Match found - determine access type from qualification
            BOOLEAN isWrite = (qual & (1ULL << 1)) != 0; // Bit 1 = write
            BOOLEAN isRead = (qual & (1ULL << 0)) != 0;  // Bit 0 = read
            BOOLEAN isExecute = (qual & (1ULL << 2)) != 0; // Bit 2 = execute
            
            if ((isRead && entry->ReadRedirect) || (isWrite && entry->WriteRedirect)) {
                // Calculate offset within page
                UINT64 offset = gpa - pageStart;
                UINT64 targetGpa = entry->ShadowGpa + offset;
                
                // Remap via EPT Shadow Manager
                EptShadowRemapPage(vcpu, gpa, targetGpa, entry->Permissions);
                
                profile->EptShadowHits++;
                profile->TotalInterceptions++;
                return TRUE;
            }
        }
    }
    return FALSE;
}

// ============================================================================

// ============================================================================
NTSTATUS SpoofingAddPciDevice(UINT32 profileIndex, PSPOOF_PCI_DEVICE device)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    if (!device) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    if (profile->PciDeviceCount >= SPOOF_MAX_PCI_DEVICES) {
        KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Check for existing (same BDF)
    for (UINT32 i = 0; i < profile->PciDeviceCount; i++) {
        if (profile->PciDevices[i].Bus == device->Bus &&
            profile->PciDevices[i].Device == device->Device &&
            profile->PciDevices[i].Function == device->Function) {
            RtlCopyMemory(&profile->PciDevices[i], device, sizeof(SPOOF_PCI_DEVICE));
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    // Add new
    RtlCopyMemory(&profile->PciDevices[profile->PciDeviceCount++], device, sizeof(SPOOF_PCI_DEVICE));
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS SpoofingRemovePciDevice(UINT32 profileIndex, UINT8 bus, UINT8 device, UINT8 function)
{
    if (!g_SpoofingEngine.Initialized) return STATUS_UNSUCCESSFUL;
    if (profileIndex >= g_SpoofingEngine.ProfileCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_SpoofingEngine.Lock, &oldIrql);
    
    SPOOF_PROFILE* profile = &g_SpoofingEngine.Profiles[profileIndex];
    for (UINT32 i = 0; i < profile->PciDeviceCount; i++) {
        if (profile->PciDevices[i].Bus == bus &&
            profile->PciDevices[i].Device == device &&
            profile->PciDevices[i].Function == function) {
            for (UINT32 j = i; j < profile->PciDeviceCount - 1; j++) {
                RtlCopyMemory(&profile->PciDevices[j], &profile->PciDevices[j + 1], sizeof(SPOOF_PCI_DEVICE));
            }
            profile->PciDeviceCount--;
            KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&g_SpoofingEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

BOOLEAN SpoofingHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function,
                                     UINT8 offset, UINT32* outValue, UINT32 width)
{
    if (!g_SpoofingEngine.Enabled || !g_SpoofingEngine.PciConfigSpaceInterceptEnabled) return FALSE;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return FALSE;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return FALSE;
    
    for (UINT32 i = 0; i < profile->PciDeviceCount; i++) {
        SPOOF_PCI_DEVICE* dev = &profile->PciDevices[i];
        if (!dev->Active || !dev->EmulateConfigSpace) continue;
        
        if (dev->Bus == bus && dev->Device == device && dev->Function == function) {

            UINT32 value = 0;
            switch (offset) {
                case 0x00: value = (dev->DeviceId << 16) | dev->VendorId; break;
                case 0x04: value = dev->Command | (dev->Status << 16); break;
                case 0x08: value = (dev->SubClass << 16) | (dev->ProgIf << 8) | dev->RevisionId; break;
                case 0x0C: value = (dev->MaxLatency << 24) | (dev->MinGrant << 16) | 0x00; break;
                case 0x10: value = dev->Bar[0]; break;
                case 0x14: value = dev->Bar[1]; break;
                case 0x18: value = dev->Bar[2]; break;
                case 0x1C: value = dev->Bar[3]; break;
                case 0x20: value = dev->Bar[4]; break;
                case 0x24: value = dev->Bar[5]; break;
                case 0x2C: value = (dev->SubSystemId << 16) | dev->SubVendorId; break;
                case 0x3C: value = (dev->InterruptPin << 8) | dev->InterruptLine; break;
            }
            
            if (outValue) *outValue = value;
            profile->PciInterceptions++;
            profile->TotalInterceptions++;
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN SpoofingHandlePciConfigWrite(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function,
                                      UINT8 offset, UINT32 value, UINT32 width)
{
    if (!g_SpoofingEngine.Enabled || !g_SpoofingEngine.PciConfigSpaceInterceptEnabled) return FALSE;
    if (g_SpoofingEngine.ActiveProfileIndex >= g_SpoofingEngine.ProfileCount) return FALSE;
    
    PSPOOF_PROFILE profile = &g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex];
    if (!profile->Active) return FALSE;
    
    for (UINT32 i = 0; i < profile->PciDeviceCount; i++) {
        SPOOF_PCI_DEVICE* dev = &profile->PciDevices[i];
        if (!dev->Active || !dev->EmulateConfigSpace) continue;
        
        if (dev->Bus == bus && dev->Device == device && dev->Function == function) {

            switch (offset) {
                case 0x04: dev->Command = (UINT16)value; break;
                case 0x10: dev->Bar[0] = value; break;
                case 0x14: dev->Bar[1] = value; break;
                case 0x18: dev->Bar[2] = value; break;
                case 0x1C: dev->Bar[3] = value; break;
                case 0x20: dev->Bar[4] = value; break;
                case 0x24: dev->Bar[5] = value; break;
                case 0x3C: dev->InterruptLine = (UINT8)value; break;
            }
            profile->PciInterceptions++;
            profile->TotalInterceptions++;
            return TRUE;
        }
    }
    return FALSE;
}

VOID SpoofingEnablePciInterception(BOOLEAN enable)
{
    g_SpoofingEngine.PciConfigSpaceInterceptEnabled = enable;
}

// ============================================================================
// Latency Monitoring
// ============================================================================
VOID SpoofingRecordLatency(UINT64 cycles)
{
    if (!g_SpoofingEngine.LatencyMonitoringEnabled) return;
    
    g_SpoofingEngine.TotalVmExitCycles += cycles;
    g_SpoofingEngine.SpoofingVmExitCycles += cycles;
    
    if (cycles > g_SpoofingEngine.MaxSpoofingLatency) {
        g_SpoofingEngine.MaxSpoofingLatency = cycles;
    }
    
    // Simple jitter tracking
    if (g_SpoofingEngine.TotalVmExitCycles > 0) {
        UINT64 avg = g_SpoofingEngine.TotalVmExitCycles / g_SpoofingEngine.Profiles[g_SpoofingEngine.ActiveProfileIndex].TotalInterceptions;
        if (cycles > avg) {
            g_SpoofingEngine.JitterSum += (cycles - avg);
        }
    }
}

VOID SpoofingCheckLatencyBudget(VOID)
{
    if (!g_SpoofingEngine.LatencyMonitoringEnabled) return;
    
    PSPOOF_PROFILE active = SpoofingGetActiveProfile();
    if (!active) return;
    
    UINT64 avgLatency = SpoofingGetAvgLatency();
    double jitterRatio = SpoofingGetJitterRatio();
    
    if (avgLatency > active->MaxLatencyBudgetCycles || 
        (UINT64)(jitterRatio * 10000) > active->MaxJitterBudgetCycles) {
        KdPrint(("SpoofingEngine: LATENCY BUDGET EXCEEDED - Avg=%llu (max=%llu), Jitter=%.4f (max=%llu)\n",
                 avgLatency, active->MaxLatencyBudgetCycles, jitterRatio, active->MaxJitterBudgetCycles));

    }
}

UINT64 SpoofingGetAvgLatency(VOID)
{
    PSPOOF_PROFILE active = SpoofingGetActiveProfile();
    if (!active || active->TotalInterceptions == 0) return 0;
    return g_SpoofingEngine.SpoofingVmExitCycles / active->TotalInterceptions;
}

UINT64 SpoofingGetMaxLatency(VOID)
{
    return g_SpoofingEngine.MaxSpoofingLatency;
}

double SpoofingGetJitterRatio(VOID)
{
    PSPOOF_PROFILE active = SpoofingGetActiveProfile();
    if (!active || active->TotalInterceptions == 0) return 0.0;
    
    UINT64 avgLatency = SpoofingGetAvgLatency();
    if (avgLatency == 0) return 0.0;
    
    return (double)g_SpoofingEngine.JitterSum / (double)(active->TotalInterceptions * avgLatency);
}

BOOLEAN SpoofingIsWithinBudget(VOID)
{
    PSPOOF_PROFILE active = SpoofingGetActiveProfile();
    if (!active) return TRUE;
    
    return (SpoofingGetAvgLatency() <= active->MaxLatencyBudgetCycles &&
            (UINT64)(SpoofingGetJitterRatio() * 10000) <= active->MaxJitterBudgetCycles);
}

// ============================================================================
// Statistics / Reporting
// ============================================================================
VOID SpoofingGetStats(PSPOOF_PROFILE profile, PUINT64 totalIntercepts, PUINT64 msrIntercepts,
                       PUINT64 cpuidIntercepts, PUINT64 crIntercepts, PUINT64 eptShadowHits,
                       PUINT64 pciIntercepts)
{
    if (!profile) return;
    
    if (totalIntercepts) *totalIntercepts = profile->TotalInterceptions;
    if (msrIntercepts) *msrIntercepts = profile->MsrInterceptions;
    if (cpuidIntercepts) *cpuidIntercepts = profile->CpuidInterceptions;
    if (crIntercepts) *crIntercepts = profile->CrInterceptions;
    if (eptShadowHits) *eptShadowHits = profile->EptShadowHits;
    if (pciIntercepts) *pciIntercepts = profile->PciInterceptions;
}

VOID SpoofingPrintProfile(const CHAR* prefix, PSPOOF_PROFILE profile)
{
    if (!profile) return;
    
    KdPrint(("%s: Profile '%s' (Type=%u, Active=%d)\n", prefix, profile->Name, profile->Type, profile->Active));
    KdPrint(("%s:   MSR Entries: %u, CPUID Entries: %u, CR Entries: %u, EPT Shadows: %u, PCI Devices: %u\n",
             prefix, profile->MsrCount, profile->CpuidCount, profile->CrCount, 
             profile->EptShadowCount, profile->PciDeviceCount));
    KdPrint(("%s:   Interceptions - Total: %llu, MSR: %llu, CPUID: %llu, CR: %llu, EPT: %llu, PCI: %llu\n",
             prefix, profile->TotalInterceptions, profile->MsrInterceptions,
             profile->CpuidInterceptions, profile->CrInterceptions,
             profile->EptShadowHits, profile->PciInterceptions));
    KdPrint(("%s:   Latency Budget: %llu cycles, Jitter Budget: %llu cycles\n",
             prefix, profile->MaxLatencyBudgetCycles, profile->MaxJitterBudgetCycles));
}

// ============================================================================
// VM-Exit Dispatch Handlers (called from vmexit.c)
// ============================================================================
ULONG SpoofingDispatchMsrExit(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite)
{
    UINT32 msrIndex = (UINT32)regs->Rcx;
    
    if (isWrite) {
        UINT64 value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
        if (SpoofingHandleMsrWrite(vcpu, msrIndex, value)) {
            // We handled the write - advance RIP
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    } else {
        UINT64 value = 0;
        if (SpoofingHandleMsrRead(vcpu, msrIndex, &value)) {
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    }
    

    return HV_ACTION_CONTINUE;
}

ULONG SpoofingDispatchCpuidExit(PVCPU vcpu, PGUEST_REGS regs)
{
    SpoofingHandleCpuid(vcpu, regs);
    // CPUID handler advances RIP internally
    return HV_ACTION_RESUME;
}

ULONG SpoofingDispatchCrExit(PVCPU vcpu, PGUEST_REGS regs, ULONG exitQualification)
{
    SpoofingHandleCrAccess(vcpu, regs, exitQualification);
    // CR handler advances RIP internally
    return HV_ACTION_RESUME;
}

ULONG SpoofingDispatchEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual)
{
    if (SpoofingHandleEptViolation(vcpu, regs, gpa, qual)) {
        return HV_ACTION_RESUME;
    }
    return HV_ACTION_CONTINUE;
}

ULONG SpoofingDispatchIoExit(PVCPU vcpu, PGUEST_REGS regs, UINT16 port, BOOLEAN isWrite, UINT32 width)
{
    if (!g_SpoofingEngine.PciConfigSpaceInterceptEnabled) return HV_ACTION_CONTINUE;
    
    // Check for PCI config space ports (CF8/CFC)
    if (port == g_SpoofingEngine.PciConfigAddressPort || port == g_SpoofingEngine.PciConfigDataPort) {

        // For now, just pass through
        return HV_ACTION_CONTINUE;
    }
    
    return HV_ACTION_CONTINUE;
}