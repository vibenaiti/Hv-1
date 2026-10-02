// ============================================================================
// shadow_branch.c — P5d: Shadow Branch Control Implementation
// Masks VM-Exit/VM-Entry branch transitions from LBR and Intel PT.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "timing_comp.h"
#include "vmm_transparency.h"
#include "shadow_branch.h"

// -----------------------------------------------------------------------------
// CPU Feature Detection
// -----------------------------------------------------------------------------
static BOOLEAN g_LbrSupported = FALSE;
static BOOLEAN g_LbrCtlSupported = FALSE;
static BOOLEAN g_IntelPtSupported = FALSE;
static BOOLEAN g_PtCr3FilterSupported = FALSE;

static VOID HvShadowBranchDetectFeatures(VOID)
{
    int cpuInfo[4] = {0};
    
    // Check CPUID.1 for basic features
    __cpuidex(cpuInfo, 1, 0);
    
    // Check CPUID.7.0 for LBR and PT features
    __cpuidex(cpuInfo, 7, 0);
    
    // EBX bit 8: LBR (Last Branch Record)
    g_LbrSupported = (cpuInfo[1] & (1 << 8)) != 0;
    
    // EBX bit 23: LBR CTL (LBR Control MSR)
    g_LbrCtlSupported = (cpuInfo[1] & (1 << 23)) != 0;
    
    // EBX bit 25: Intel Processor Trace
    g_IntelPtSupported = (cpuInfo[1] & (1 << 25)) != 0;
    
    // EBX bit 26: PT CR3 Filtering
    g_PtCr3FilterSupported = (cpuInfo[1] & (1 << 26)) != 0;
    
    KdPrint(("ShadowBranch: LBR=%s LBR_CTL=%s IntelPT=%s PT_CR3_Filter=%s\n",
             g_LbrSupported ? "YES" : "NO",
             g_LbrCtlSupported ? "YES" : "NO",
             g_IntelPtSupported ? "YES" : "NO",
             g_PtCr3FilterSupported ? "YES" : "NO"));
}

// -----------------------------------------------------------------------------
// LBR Stack Sanitization
// -----------------------------------------------------------------------------

// Clear entire LBR stack (FROM_IP + TO_IP + TOS)
VOID HvShadowBranchClearLbrStack(PVCPU vcpu)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_LbrSupported) return;
    
    // Disable LBR first
    if (g_LbrCtlSupported) {
        UINT64 lbrCtl = HvReadLbrCtl();
        lbrCtl &= ~LBR_CTL_ENABLE;
        HvWriteLbrCtl(lbrCtl);
    }
    
    // Clear all 16 FROM_IP entries
    for (UINT8 i = 0; i < 16; i++) {
        HvWriteLbrFromIp(i, 0);
        HvWriteLbrToIp(i, 0);
    }
    
    // Clear TOS
    HvWriteLbrTos(0);
    
    // Re-enable LBR with VMM filter
    if (g_LbrCtlSupported) {
        UINT64 lbrCtl = HvReadLbrCtl();
        lbrCtl |= LBR_CTL_ENABLE;
        HvWriteLbrCtl(lbrCtl);
    }
}

// Sanitize LBR stack - replace VMM transitions with synthetic entries
VOID HvShadowBranchSanitizeLbrStack(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_LbrSupported || !state) return;
    
    // Read current LBR state
    state->SavedLbrTos = HvReadLbrTos();
    state->SavedLbrSelect = HvReadLbrSelect();
    if (g_LbrCtlSupported) {
        state->SavedLbrCtl = HvReadLbrCtl();
    }
    
    // Save guest's LBR entries
    for (UINT8 i = 0; i < 16; i++) {
        state->SavedLbrStack[i] = HvReadLbrFromIp(i);
        state->SavedLbrStack[i + 16] = HvReadLbrToIp(i);
    }
    
    // Apply VMM's sanitized LBR_SELECT (filter out VMM transitions)
    // We filter: CPL=0 (Ring 0) branches - VMM runs in Ring 0
    // This prevents guest from seeing VMM's branch history
    UINT64 vmmLbrSelect = state->VmmLbrSelect;
    if (vmmLbrSelect == 0) {
        // Default: record Ring 3 only (guest code), filter Ring 0 (VMM)
        vmmLbrSelect = LBR_SELECT_CPL_NEQ_0 | 
                       LBR_SELECT_JCC | 
                       LBR_SELECT_NEAR_REL_CALL | 
                       LBR_SELECT_NEAR_IND_CALL |
                       LBR_SELECT_NEAR_REL_JMP |
                       LBR_SELECT_NEAR_IND_JMP;
        state->VmmLbrSelect = vmmLbrSelect;
    }
    HvWriteLbrSelect(vmmLbrSelect);
    
    // Apply VMM's LBR_CTL
    if (g_LbrCtlSupported) {
        UINT64 vmmLbrCtl = state->VmmLbrCtl;
        if (vmmLbrCtl == 0) {
            vmmLbrCtl = LBR_CTL_ENABLE | LBR_CTL_FILTER;
            state->VmmLbrCtl = vmmLbrCtl;
        }
        HvWriteLbrCtl(vmmLbrCtl);
    }
    
    // Rebuild sanitized LBR stack from saved guest entries
    // We rotate the stack to hide the VM-Exit/VM-Entry transition
    UINT8 guestTos = state->SavedLbrTos;
    
    // Fill VMM's sanitized stack with guest's branches (shifted to hide gap)
    for (UINT8 i = 0; i < 16; i++) {
        UINT8 srcIdx = (guestTos + 1 + i) & 0xF;  // Skip the VM-Exit entry
        state->VmmLbrStack[i] = state->SavedLbrStack[srcIdx];
        state->VmmLbrStack[i + 16] = state->SavedLbrStack[srcIdx + 16];
    }
    
    // Write sanitized entries back to hardware
    for (UINT8 i = 0; i < 16; i++) {
        HvWriteLbrFromIp(i, state->VmmLbrStack[i]);
        HvWriteLbrToIp(i, state->VmmLbrStack[i + 16]);
    }
    
    // Set TOS to last valid entry
    HvWriteLbrTos(15);
    
    state->LbrClears++;
}

// Inject a fake branch entry into LBR (for deception)
VOID HvShadowBranchInjectFakeLbr(PVCPU vcpu, UINT64 fromIp, UINT64 toIp, UINT8 type)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(type);
    
    if (!g_LbrSupported) return;
    
    UINT8 tos = HvReadLbrTos();
    UINT8 nextTos = (tos + 1) & 0xF;
    
    HvWriteLbrFromIp(nextTos, fromIp);
    HvWriteLbrToIp(nextTos, toIp);
    HvWriteLbrTos(nextTos);
}

// -----------------------------------------------------------------------------
// Intel PT Control
// -----------------------------------------------------------------------------

// Disable Intel PT on VM-Exit (prevents tracing VMM code)
VOID HvShadowBranchDisableIntelPt(PVCPU vcpu)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_IntelPtSupported) return;
    
    UINT64 rtitCtl = HvReadRtitCtl();
    if (rtitCtl & RTIT_CTL_TRACE_EN) {
        // Save state before disabling
        // Note: In real implementation, we'd save to state structure
        
        // Disable tracing
        rtitCtl &= ~RTIT_CTL_TRACE_EN;
        HvWriteRtitCtl(rtitCtl);
        
        // Clear status
        HvWriteRtitStatus(0);
    }
}

// Configure Intel PT filtering to exclude VMM CR3
VOID HvShadowBranchConfigurePtFiltering(PVCPU vcpu, UINT64 vmmCr3)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_IntelPtSupported || !g_PtCr3FilterSupported) return;
    
    UINT64 rtitCtl = HvReadRtitCtl();
    
    // Enable CR3 filtering to trace only guest CR3 (not VMM CR3)
    rtitCtl |= RTIT_CTL_CR3_FILTER;
    
    // Set CR3 match to guest CR3 (VMM CR3 is different)
    // This would need guest CR3 - for now disable VMM tracing
    __writemsr(MSR_IA32_RTIT_CR3_MATCH, ~vmmCr3);  // Inverted match
    
    HvWriteRtitCtl(rtitCtl);
}

// -----------------------------------------------------------------------------
// VM-Entry / VM-Exit Handlers
// -----------------------------------------------------------------------------

VOID HvShadowBranchOnEntry(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    if (!state || !state->LbrVirtualizationEnabled) return;
    
    // Restore guest's LBR state (sanitized)
    if (g_LbrSupported) {
        // Restore LBR_SELECT filter
        HvWriteLbrSelect(state->VmmLbrSelect);
        
        // Restore LBR_CTL
        if (g_LbrCtlSupported) {
            HvWriteLbrCtl(state->VmmLbrCtl);
        }
        
        // Restore sanitized LBR stack
        for (UINT8 i = 0; i < 16; i++) {
            HvWriteLbrFromIp(i, state->VmmLbrStack[i]);
            HvWriteLbrToIp(i, state->VmmLbrStack[i + 16]);
        }
        HvWriteLbrTos(15);  // Point to last synthetic entry
    }
    
    // Restore Intel PT state (guest's view)
    if (state->PtVirtualizationEnabled && g_IntelPtSupported) {
        // Re-enable PT with guest's configuration (filtered)
        UINT64 rtitCtl = state->VmmRtitCtl;
        if (rtitCtl & RTIT_CTL_TRACE_EN) {
            HvWriteRtitCtl(rtitCtl);
        }
    }
}

VOID HvShadowBranchOnExit(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    if (!state) return;
    
    // Save guest's LBR state before VMM clobbers it
    if (state->LbrVirtualizationEnabled && g_LbrSupported) {
        // Save guest's LBR_SELECT and LBR_CTL
        state->SavedLbrSelect = HvReadLbrSelect();
        state->SavedLbrTos = HvReadLbrTos();
        if (g_LbrCtlSupported) {
            state->SavedLbrCtl = HvReadLbrCtl();
        }
        
        // Save guest's LBR stack
        for (UINT8 i = 0; i < 16; i++) {
            state->SavedLbrStack[i] = HvReadLbrFromIp(i);
            state->SavedLbrStack[i + 16] = HvReadLbrToIp(i);
        }
        
        // Clear/sanitize LBR to remove VMM transition trace
        if (state->LbrClearedOnExit) {
            HvShadowBranchClearLbrStack(vcpu);
        } else {
            HvShadowBranchSanitizeLbrStack(vcpu, state);
        }
        
        state->LbrExits++;
    }
    
    // Handle Intel PT
    if (state->PtVirtualizationEnabled && g_IntelPtSupported) {
        // Save guest's PT state
        state->SavedRtitCtl = HvReadRtitCtl();
        state->SavedRtitStatus = HvReadRtitStatus();
        state->SavedRtitCr3Match = __readmsr(MSR_IA32_RTIT_CR3_MATCH);
        
        for (int i = 0; i < 4; i++) {
            state->SavedRtitAddr[i * 2] = __readmsr(MSR_IA32_RTIT_ADDR0_A + i * 2);
            state->SavedRtitAddr[i * 2 + 1] = __readmsr(MSR_IA32_RTIT_ADDR0_B + i * 2);
        }
        
        // Disable PT during VMM execution
        if (state->PtDisabledOnExit) {
            HvShadowBranchDisableIntelPt(vcpu);
        }
        
        state->PtExits++;
    }
}

// -----------------------------------------------------------------------------
// Initialization / Configuration
// -----------------------------------------------------------------------------

NTSTATUS HvShadowBranchInit(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    if (!vcpu || !state) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(state, sizeof(SHADOW_BRANCH_STATE));
    
    // Detect CPU features
    HvShadowBranchDetectFeatures();
    
    // Configure default VMM LBR settings
    // Filter out Ring 0 (VMM) branches, only show Ring 3 (guest)
    state->VmmLbrSelect = LBR_SELECT_CPL_NEQ_0 | 
                          LBR_SELECT_JCC | 
                          LBR_SELECT_NEAR_REL_CALL | 
                          LBR_SELECT_NEAR_IND_CALL |
                          LBR_SELECT_NEAR_REL_JMP |
                          LBR_SELECT_NEAR_IND_JMP;
    
    state->VmmLbrCtl = LBR_CTL_ENABLE | LBR_CTL_FILTER;
    
    // Configure default VMM PT settings
    state->VmmRtitCtl = RTIT_CTL_TRACE_EN | 
                        RTIT_CTL_OS | 
                        RTIT_CTL_USER | 
                        RTIT_CTL_BRANCH_EN |
                        RTIT_CTL_TSC_EN;
    
    if (g_PtCr3FilterSupported) {
        state->VmmRtitCtl |= RTIT_CTL_CR3_FILTER;
    }
    
    // Enable virtualization by default
    state->LbrVirtualizationEnabled = g_LbrSupported;
    state->PtVirtualizationEnabled = g_IntelPtSupported;
    state->LbrClearedOnExit = TRUE;
    state->PtDisabledOnExit = TRUE;
    
    // Initial sanitization
    if (state->LbrVirtualizationEnabled) {
        HvShadowBranchSanitizeLbrStack(vcpu, state);
    }
    
    KdPrint(("ShadowBranch: Initialized for vCPU %u (LBR=%s PT=%s)\n",
             vcpu->CpuIndex,
             state->LbrVirtualizationEnabled ? "ON" : "OFF",
             state->PtVirtualizationEnabled ? "ON" : "OFF"));
    
    return STATUS_SUCCESS;
}

VOID HvShadowBranchEnableLbrVirtualization(PVCPU vcpu, PSHADOW_BRANCH_STATE state, BOOLEAN enable)
{
    if (!state || !g_LbrSupported) return;
    
    state->LbrVirtualizationEnabled = enable;
    
    if (enable) {
        HvShadowBranchSanitizeLbrStack(vcpu, state);
    } else {
        // Restore guest's original LBR state
        HvWriteLbrSelect(state->SavedLbrSelect);
        if (g_LbrCtlSupported) {
            HvWriteLbrCtl(state->SavedLbrCtl);
        }
        for (UINT8 i = 0; i < 16; i++) {
            HvWriteLbrFromIp(i, state->SavedLbrStack[i]);
            HvWriteLbrToIp(i, state->SavedLbrStack[i + 16]);
        }
        HvWriteLbrTos((UINT8)(state->SavedLbrTos & 0xF));
    }
    
    KdPrint(("ShadowBranch: LBR virtualization %s for vCPU %u\n",
             enable ? "ENABLED" : "DISABLED", vcpu->CpuIndex));
}

BOOLEAN HvShadowBranchIsLbrVirtualized(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    UNREFERENCED_PARAMETER(vcpu);
    return state ? state->LbrVirtualizationEnabled : FALSE;
}

VOID HvShadowBranchEnablePtVirtualization(PVCPU vcpu, PSHADOW_BRANCH_STATE state, BOOLEAN enable)
{
    if (!state || !g_IntelPtSupported) return;
    
    state->PtVirtualizationEnabled = enable;
    
    if (enable) {
        // Re-enable PT with guest's filtered config
        HvWriteRtitCtl(state->VmmRtitCtl);
    } else {
        // Restore guest's original PT state
        HvWriteRtitCtl(state->SavedRtitCtl);
        HvWriteRtitStatus(state->SavedRtitStatus);
        __writemsr(MSR_IA32_RTIT_CR3_MATCH, state->SavedRtitCr3Match);
        for (int i = 0; i < 4; i++) {
            __writemsr(MSR_IA32_RTIT_ADDR0_A + i * 2, state->SavedRtitAddr[i * 2]);
            __writemsr(MSR_IA32_RTIT_ADDR0_B + i * 2, state->SavedRtitAddr[i * 2 + 1]);
        }
    }
    
    KdPrint(("ShadowBranch: PT virtualization %s for vCPU %u\n",
             enable ? "ENABLED" : "DISABLED", vcpu->CpuIndex));
}

BOOLEAN HvShadowBranchIsPtVirtualized(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    UNREFERENCED_PARAMETER(vcpu);
    return state ? state->PtVirtualizationEnabled : FALSE;
}

// -----------------------------------------------------------------------------
// Save/Restore (for live migration)
// -----------------------------------------------------------------------------

NTSTATUS HvShadowBranchSaveState(PVCPU vcpu, PSHADOW_BRANCH_STATE state, PVOID buffer, SIZE_T bufferSize)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!state || !buffer || bufferSize < sizeof(SHADOW_BRANCH_STATE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    RtlCopyMemory(buffer, state, sizeof(SHADOW_BRANCH_STATE));
    return STATUS_SUCCESS;
}

NTSTATUS HvShadowBranchRestoreState(PVCPU vcpu, PSHADOW_BRANCH_STATE state, PVOID buffer, SIZE_T bufferSize)
{
    if (!state || !buffer || bufferSize < sizeof(SHADOW_BRANCH_STATE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    RtlCopyMemory(state, buffer, sizeof(SHADOW_BRANCH_STATE));
    
    // Re-apply state to hardware
    if (state->LbrVirtualizationEnabled) {
        HvShadowBranchOnEntry(vcpu, state);
    }
    if (state->PtVirtualizationEnabled) {
        HvShadowBranchOnEntry(vcpu, state);
    }
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Statistics
// -----------------------------------------------------------------------------

VOID HvShadowBranchGetStats(PVCPU vcpu, PSHADOW_BRANCH_STATE state, 
                            PULONG64 lbrExits, PULONG64 ptExits, 
                            PULONG64 lbrClears, PULONG64 ptDisables)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!state) return;
    
    if (lbrExits) *lbrExits = state->LbrExits;
    if (ptExits) *ptExits = state->PtExits;
    if (lbrClears) *lbrClears = state->LbrClears;
    if (ptDisables) *ptDisables = state->PtDisables;
}

// -----------------------------------------------------------------------------
// Cleanup
// -----------------------------------------------------------------------------

VOID HvShadowBranchCleanup(PVCPU vcpu, PSHADOW_BRANCH_STATE state)
{
    if (!state) return;
    
    // Restore guest's original state
    if (state->LbrVirtualizationEnabled && g_LbrSupported) {
        HvWriteLbrSelect(state->SavedLbrSelect);
        if (g_LbrCtlSupported) {
            HvWriteLbrCtl(state->SavedLbrCtl);
        }
        for (UINT8 i = 0; i < 16; i++) {
            HvWriteLbrFromIp(i, state->SavedLbrStack[i]);
            HvWriteLbrToIp(i, state->SavedLbrStack[i + 16]);
        }
        HvWriteLbrTos((UINT8)(state->SavedLbrTos & 0xF));
    }
    
    if (state->PtVirtualizationEnabled && g_IntelPtSupported) {
        HvWriteRtitCtl(state->SavedRtitCtl);
        HvWriteRtitStatus(state->SavedRtitStatus);
        __writemsr(MSR_IA32_RTIT_CR3_MATCH, state->SavedRtitCr3Match);
        for (int i = 0; i < 4; i++) {
            __writemsr(MSR_IA32_RTIT_ADDR0_A + i * 2, state->SavedRtitAddr[i * 2]);
            __writemsr(MSR_IA32_RTIT_ADDR0_B + i * 2, state->SavedRtitAddr[i * 2 + 1]);
        }
    }
    
    RtlZeroMemory(state, sizeof(SHADOW_BRANCH_STATE));
    
    KdPrint(("ShadowBranch: Cleaned up for vCPU %u\n", vcpu->CpuIndex));
}