// ============================================================================
// security_emulation.c — P5d: Unified Security Emulation Implementation
// Secure Boot, VBS, HVCI emulation with Single Source of Truth.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "security_emulation.h"
#include "timing_comp.h"
#include "vmm_transparency.h"
#include "ept_shadow.h"
#include "hw_self_diagnostic.h"

// -----------------------------------------------------------------------------
// Static Global State
// -----------------------------------------------------------------------------
static SECURITY_EMULATION_STATE g_SecurityState = {0};
static BOOLEAN g_SecurityEmulationInitialized = FALSE;

// -----------------------------------------------------------------------------
// Secure Boot Key Generation Helpers
// -----------------------------------------------------------------------------
static VOID SecureBootGenerateDummyKey(
    PSECURE_BOOT_KEY key,
    CONST GUID* ownerGuid,
    UINT32 type
) {
    RtlCopyMemory(&key->SignatureOwner, ownerGuid, sizeof(GUID));
    key->SignatureType = type;
    key->SignatureHeaderSize = sizeof(EFI_SIGNATURE_LIST);
    key->SignatureSize = 256; // 256-bit key
    
    // Fill with deterministic but unique pattern based on owner GUID
    for (UINT32 i = 0; i < key->SignatureSize; i++) {
        key->SignatureData[i] = (UINT8)((ownerGuid->Data1 >> (i & 3)) ^ (ownerGuid->Data2 & 0xFF) ^ i);
    }
}

static VOID SecureBootInitializeDefaultState(PSECURE_BOOT_STATE sb) {
    // Basic state
    sb->SecureBootEnabled = SECURE_BOOT_ENABLED;
    sb->SetupMode = 0; // User mode
    sb->PKCount = 1;
    sb->KEKCount = 2;
    sb->dbCount = 4;
    sb->dbxCount = 2;

    // Standard GUIDs
    GUID globalGuid = GUID_GLOBAL_VARIABLE;
    GUID certX509Guid = EFI_CERT_X509_GUID;
    GUID certSha256Guid = EFI_CERT_SHA256_GUID;

    // Platform Key (PK) - Microsoft test key pattern
    SecureBootGenerateDummyKey(&sb->PK[0], &globalGuid, (UINT32)&certX509Guid);

    // Key Exchange Keys (KEK) - Microsoft + custom
    SecureBootGenerateDummyKey(&sb->KEK[0], &globalGuid, (UINT32)&certX509Guid);
    GUID kekGuid = {0x12345678, 0x9ABC, 0xDEF0, {0x12, 0x34, 0x56, 0x78, 0x90, 0xAB, 0xCD, 0xEF}};
    SecureBootGenerateDummyKey(&sb->KEK[1], &kekGuid, (UINT32)&certSha256Guid);

    // Signature Database (db) - Allowed bootloaders/kernels
    for (UINT32 i = 0; i < 4; i++) {
        GUID dbGuid = {0x11111111 + i, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB}};
        SecureBootGenerateDummyKey(&sb->db[i], &dbGuid, (UINT32)&certSha256Guid);
    }

    // Forbidden Signatures Database (dbx) - Revoked keys
    for (UINT32 i = 0; i < 2; i++) {
        GUID dbxGuid = {0xFFFF0000 + i, 0xFFEE, 0xDDCC, {0xBB, 0xAA, 0x99, 0x88, 0x77, 0x66, 0x55, 0x44}};
        SecureBootGenerateDummyKey(&sb->dbx[i], &dbxGuid, (UINT32)&certSha256Guid);
    }
}

static VOID VBSInitializeDefaultState(PVBS_STATE vbs) {
    vbs->Capabilities = VBS_CAPABILITY_SLAT | VBS_CAPABILITY_HVCI | VBS_CAPABILITY_VSM;
    vbs->Enabled = 1;
    vbs->HVCIEnabled = 1;
    vbs->IUMEnabled = 1;
    vbs->HVCILevel = HVCI_POLICY_ENABLED;
    vbs->VsmVersion = 2; // Windows 10/11 VSM version
}

static VOID HVCIInitializeDefaultState(PHVCI_STATE hvci) {
    hvci->Policy = HVCI_POLICY_ENABLED;
    hvci->Locked = 1;
    hvci->PagePermissionsMask = 0xFFFFFFFF; // All pages W^X enforced
    hvci->EnforcedPages = 0; // Will be updated during EPT config
}

// -----------------------------------------------------------------------------
// Initialization / Cleanup
// -----------------------------------------------------------------------------
NTSTATUS SecurityEmulationInit(PSECURITY_EMULATION_STATE state, PEPT_STATE ept) {
    if (!state || !ept) return STATUS_INVALID_PARAMETER;
    
    KdPrint(("SecurityEmulation: Initializing unified security emulation...\n"));

    // Initialize sub-states
    SecureBootInitializeDefaultState(&state->SecureBoot);
    VBSInitializeDefaultState(&state->VBS);
    HVCIInitializeDefaultState(&state->HVCI);

    // Hardware correlation
    state->TpmPresent = TpmMaskIsInitialized();
    state->SlatPresent = TRUE; // EPT is active
    state->EptCapabilities = ept ? ept->MaxGpa : 0;

    // Validate consistency
    if (!SecurityValidateConsistency(state)) {
        KdPrint(("SecurityEmulation: CONSISTENCY CHECK FAILED\n"));
        return STATUS_UNSUCCESSFUL;
    }

    g_SecurityEmulationInitialized = TRUE;
    KdPrint(("SecurityEmulation: Initialized (SB=%d, VBS=%d, HVCI=%d)\n",
             state->SecureBoot.SecureBootEnabled,
             state->VBS.Enabled,
             state->HVCI.Policy));
    
    return STATUS_SUCCESS;
}

VOID SecurityEmulationCleanup(PSECURITY_EMULATION_STATE state) {
    if (!state) return;
    
    KdPrint(("SecurityEmulation: Cleaning up...\n"));
    
    RtlZeroMemory(&state->SecureBoot, sizeof(state->SecureBoot));
    RtlZeroMemory(&state->VBS, sizeof(state->VBS));
    RtlZeroMemory(&state->HVCI, sizeof(state->HVCI));
    
    state->StateLocked = FALSE;
    state->ValidationFailures = 0;
    
    g_SecurityEmulationInitialized = FALSE;
}

VOID SecurityEmulationLock(PSECURITY_EMULATION_STATE state) {
    if (state) {
        state->StateLocked = TRUE;
        KdPrint(("SecurityEmulation: State locked (immutable)\n"));
    }
}

// -----------------------------------------------------------------------------
// Secure Boot Variable Emulation
// -----------------------------------------------------------------------------
NTSTATUS SecureBootEmulateGetVariable(
    PSECURITY_EMULATION_STATE state,
    CONST CHAR16* VariableName,
    CONST GUID* VendorGuid,
    UINT32* Attributes,
    UINTN* DataSize,
    VOID* Data
) {
    if (!state || !VariableName || !VendorGuid || !DataSize) {
        return STATUS_INVALID_PARAMETER;
    }

    PSECURE_BOOT_STATE sb = &state->SecureBoot;
    GUID globalGuid = GUID_GLOBAL_VARIABLE;

    // SecureBoot variable (UINT8)
    if (RtlCompareMemory(VariableName, L"SecureBoot", 12) == 12 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        if (*DataSize < sizeof(UINT8)) {
            *DataSize = sizeof(UINT8);
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data) {
            *(UINT8*)Data = sb->SecureBootEnabled;
        }
        *DataSize = sizeof(UINT8);
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT;
        return STATUS_SUCCESS;
    }

    // SetupMode variable (UINT8)
    if (RtlCompareMemory(VariableName, L"SetupMode", 10) == 10 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        if (*DataSize < sizeof(UINT8)) {
            *DataSize = sizeof(UINT8);
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data) {
            *(UINT8*)Data = sb->SetupMode;
        }
        *DataSize = sizeof(UINT8);
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT;
        return STATUS_SUCCESS;
    }

    // PK variable (EFI_SIGNATURE_LIST)
    if (RtlCompareMemory(VariableName, L"PK", 2) == 2 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        UINTN requiredSize = sb->PKCount * sizeof(SECURE_BOOT_KEY);
        if (*DataSize < requiredSize) {
            *DataSize = requiredSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data && sb->PKCount > 0) {
            RtlCopyMemory(Data, sb->PK, sb->PKCount * sizeof(SECURE_BOOT_KEY));
        }
        *DataSize = requiredSize;
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT | UEFI_VAR_ATTR_AT;
        return STATUS_SUCCESS;
    }

    // KEK variable
    if (RtlCompareMemory(VariableName, L"KEK", 3) == 3 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        UINTN requiredSize = sb->KEKCount * sizeof(SECURE_BOOT_KEY);
        if (*DataSize < requiredSize) {
            *DataSize = requiredSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data && sb->KEKCount > 0) {
            RtlCopyMemory(Data, sb->KEK, sb->KEKCount * sizeof(SECURE_BOOT_KEY));
        }
        *DataSize = requiredSize;
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT | UEFI_VAR_ATTR_AT;
        return STATUS_SUCCESS;
    }

    // db variable
    if (RtlCompareMemory(VariableName, L"db", 2) == 2 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        UINTN requiredSize = sb->dbCount * sizeof(SECURE_BOOT_KEY);
        if (*DataSize < requiredSize) {
            *DataSize = requiredSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data && sb->dbCount > 0) {
            RtlCopyMemory(Data, sb->db, sb->dbCount * sizeof(SECURE_BOOT_KEY));
        }
        *DataSize = requiredSize;
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT | UEFI_VAR_ATTR_AT;
        return STATUS_SUCCESS;
    }

    // dbx variable
    if (RtlCompareMemory(VariableName, L"dbx", 3) == 3 && 
        RtlCompareMemory(VendorGuid, &globalGuid, sizeof(GUID)) == sizeof(GUID)) {
        UINTN requiredSize = sb->dbxCount * sizeof(SECURE_BOOT_KEY);
        if (*DataSize < requiredSize) {
            *DataSize = requiredSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Data && sb->dbxCount > 0) {
            RtlCopyMemory(Data, sb->dbx, sb->dbxCount * sizeof(SECURE_BOOT_KEY));
        }
        *DataSize = requiredSize;
        if (Attributes) *Attributes = UEFI_VAR_ATTR_NV | UEFI_VAR_ATTR_BS | UEFI_VAR_ATTR_RT | UEFI_VAR_ATTR_AT;
        return STATUS_SUCCESS;
    }

    // Variable not found
    return STATUS_NOT_FOUND;
}

NTSTATUS SecureBootEmulateSetVariable(
    PSECURITY_EMULATION_STATE state,
    CONST CHAR16* VariableName,
    CONST GUID* VendorGuid,
    UINT32 Attributes,
    UINTN DataSize,
    CONST VOID* Data
) {
    // Secure Boot variables should be read-only in User Mode
    // Any attempt to write triggers fail-closed
    if (!state->SecureBoot.SetupMode) {
        KdPrint(("SecurityEmulation: ATTEMPT TO WRITE SECURE BOOT VAR IN USER MODE - FAIL CLOSED\n"));
        SecurityTriggerFailClosed(state, HW_DIAG_FAIL_MASKING_FAILED);
        return STATUS_ACCESS_DENIED;
    }

    // In Setup Mode, we could allow writes but we don't implement it
    // Just deny to be safe
    return STATUS_ACCESS_DENIED;
}

NTSTATUS SecureBootEmulateGetNextVariable(
    PSECURITY_EMULATION_STATE state,
    UINTN* NameSize,
    CHAR16* VariableName,
    GUID* VendorGuid
) {
    static UINT32 enumIndex = 0;
    static CONST CHAR16* varNames[] = {L"SecureBoot", L"SetupMode", L"PK", L"KEK", L"db", L"dbx"};
    static CONST GUID varGuids[6] = {GUID_GLOBAL_VARIABLE, GUID_GLOBAL_VARIABLE, 
                                      GUID_GLOBAL_VARIABLE, GUID_GLOBAL_VARIABLE,
                                      GUID_GLOBAL_VARIABLE, GUID_GLOBAL_VARIABLE};
    
    if (!state || !NameSize || !VariableName || !VendorGuid) {
        return STATUS_INVALID_PARAMETER;
    }

    if (enumIndex >= 6) {
        enumIndex = 0;
        return STATUS_NOT_FOUND;
    }

    UINTN nameLen = (UINTN)wcslen(varNames[enumIndex]) + 1;
    if (*NameSize < nameLen * sizeof(CHAR16)) {
        *NameSize = nameLen * sizeof(CHAR16);
        return STATUS_BUFFER_TOO_SMALL;
    }

    RtlCopyMemory(VariableName, varNames[enumIndex], nameLen * sizeof(CHAR16));
    RtlCopyMemory(VendorGuid, &varGuids[enumIndex], sizeof(GUID));
    *NameSize = nameLen * sizeof(CHAR16);
    
    enumIndex++;
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// VBS Emulation (CPUID/MSR)
// -----------------------------------------------------------------------------
VOID VBSEmulateCpuid(PSECURITY_EMULATION_STATE state, PVCPU vcpu, PGUEST_REGS regs) {
    if (!state || !vcpu || !regs) return;

    UINT32 leaf = (UINT32)regs->Rax;
    UINT32 subleaf = (UINT32)regs->Rcx;
    UINT32 out[4] = {0};

    switch (leaf) {
        case 0x1: // Feature info - Hypervisor present bit
            __cpuidex(out, leaf, subleaf);
            // Set hypervisor present bit (bit 31 of ECX)
            out[2] |= CPUID_LEAF_1_ECX_HYPERVISOR;
            break;

        case 0x14: // Intel Processor Trace - VBS capability
            if (subleaf == 0) {
                __cpuidex(out, leaf, subleaf);
                // EBX bit 0 = VBS support
                out[1] |= CPUID_LEAF_14_EBX_VBS;
            }
            break;

        case 0x40000000: // Hypervisor interface
            // We already handle this in VMM Transparency
            return;

        default:
            return;
    }

    regs->Rax = out[0];
    regs->Rbx = out[1];
    regs->Rcx = out[2];
    regs->Rdx = out[3];
}

BOOLEAN VBSEmulateMsr(PSECURITY_EMULATION_STATE state, PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite) {
    if (!state || !vcpu || !regs) return FALSE;

    UINT32 msr = (UINT32)regs->Rcx;
    UINT64 value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;

    if (isWrite) {
        switch (msr) {
            case MSR_HV_HVCI_OPTIONS:
                if (!(value & HVCI_OPTION_LOCKED)) {
                    state->HVCI.Policy = (value & HVCI_OPTION_ENABLED) ? HVCI_POLICY_ENABLED : HVCI_POLICY_DISABLED;
                    state->HVCI.Locked = (value & HVCI_OPTION_LOCKED) ? 1 : 0;
                }
                return TRUE;

            case MSR_HV_VBS_OPTIONS:
                if (!(value & VBS_OPTION_LOCKED)) { // if we had a lock bit
                    state->VBS.Enabled = (value & VBS_OPTION_ENABLED) ? 1 : 0;
                    state->VBS.HVCIEnabled = (value & VBS_OPTION_REQUIRE_HVCI) ? 1 : 0;
                    state->VBS.IUMEnabled = (value & VBS_OPTION_IUM_ENABLED) ? 1 : 0;
                }
                return TRUE;
        }
    } else {
        switch (msr) {
            case MSR_HV_HVCI_OPTIONS:
                value = (state->HVCI.Policy == HVCI_POLICY_ENABLED) ? HVCI_OPTION_ENABLED : 0;
                value |= state->HVCI.Locked ? HVCI_OPTION_LOCKED : 0;
                regs->Rax = (UINT32)value;
                regs->Rdx = (UINT32)(value >> 32);
                return TRUE;

            case MSR_HV_VBS_OPTIONS:
                value = 0;
                if (state->VBS.Enabled) value |= VBS_OPTION_ENABLED;
                if (state->VBS.HVCIEnabled) value |= VBS_OPTION_REQUIRE_HVCI;
                if (state->VBS.IUMEnabled) value |= VBS_OPTION_IUM_ENABLED;
                regs->Rax = (UINT32)value;
                regs->Rdx = (UINT32)(value >> 32);
                return TRUE;

            case MSR_IA32_VMX_EPT_VPID_CAP:
                // Advertise full EPT/VPID capabilities for SLAT
                regs->Rax = 0xFFFFFFFF;
                regs->Rdx = 0x0000FFFF;
                return TRUE;
        }
    }

    return FALSE;
}

NTSTATUS VBSEmulateConfigureSlat(PSECURITY_EMULATION_STATE state, PEPT_STATE ept) {
    if (!state || !ept) return STATUS_INVALID_PARAMETER;

    // Configure EPT to advertise SLAT capabilities
    // This is informational - actual EPT is already configured
    state->SlatPresent = TRUE;
    state->EptCapabilities = ept->MaxGpa;

    KdPrint(("SecurityEmulation: SLAT configured (MaxGPA=0x%llX)\n", state->EptCapabilities));
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// HVCI Emulation (EPT Page Permissions)
// -----------------------------------------------------------------------------
VOID HVCIEmulatePagePermissions(PSECURITY_EMULATION_STATE state, PEPT_STATE ept, UINT64 gpa, UINT64* pte) {
    if (!state || !ept || !pte) return;

    // HVCI enforces W^X: pages are either writable OR executable, never both
    // When guest queries page permissions, we mask to show HVCI-compliant state
    
    UINT64 currentPte = *pte;
    UINT64 rwx = currentPte & 0x7; // R/W/X bits
    
    if (state->HVCI.Policy == HVCI_POLICY_ENABLED) {
        // Mask: if both W and X are set, clear W (read-only executable)
        if ((rwx & 0x2) && (rwx & 0x1)) { // W && X
            *pte = currentPte & ~0x2; // Clear W bit
        }
        // Track enforced pages
        state->HVCI.EnforcedPages++;
    } else if (state->HVCI.Policy == HVCI_POLICY_AUDIT) {
        // Audit mode: log but don't modify
        state->HVCI.EnforcedPages++;
    }
}

BOOLEAN HVCIValidateMemoryAccess(PSECURITY_EMULATION_STATE state, UINT64 gpa, UINT32 accessType) {
    // accessType: 0=read, 1=write, 2=execute
    if (!state || state->HVCI.Policy == HVCI_POLICY_DISABLED) return TRUE;

    // In a real implementation, we'd check the EPT entry for this GPA
    // For now, just validate consistency
    if (accessType == 1 && state->HVCI.Policy == HVCI_POLICY_ENABLED) {
        // Write access - would need to check if page is executable
        // Return TRUE to allow (we enforce via EPT masking)
    }
    return TRUE;
}

// -----------------------------------------------------------------------------
// Consistency Validation & Fail-Closed
// -----------------------------------------------------------------------------
BOOLEAN SecurityValidateConsistency(PSECURITY_EMULATION_STATE state) {
    if (!state) return FALSE;

    BOOLEAN consistent = TRUE;

    // 1. Secure Boot enabled -> VBS should be enabled
    if (state->SecureBoot.SecureBootEnabled && !state->VBS.Enabled) {
        KdPrint(("SecurityEmulation: INCONSISTENT - SecureBoot=1 but VBS=0\n"));
        state->ValidationFailures++;
        consistent = FALSE;
    }

    // 2. VBS enabled -> HVCI should be configured
    if (state->VBS.Enabled && state->HVCI.Policy == HVCI_POLICY_DISABLED) {
        KdPrint(("SecurityEmulation: INCONSISTENT - VBS=1 but HVCI=disabled\n"));
        state->ValidationFailures++;
        consistent = FALSE;
    }

    // 3. HVCI enabled -> SLAT must be present
    if (state->HVCI.Policy == HVCI_POLICY_ENABLED && !state->SlatPresent) {
        KdPrint(("SecurityEmulation: INCONSISTENT - HVCI=1 but SLAT=0\n"));
        state->ValidationFailures++;
        consistent = FALSE;
    }

    // 4. TPM present -> Secure Boot should be enabled
    if (state->TpmPresent && !state->SecureBoot.SecureBootEnabled) {
        KdPrint(("SecurityEmulation: INCONSISTENT - TPM=1 but SecureBoot=0\n"));
        state->ValidationFailures++;
        consistent = FALSE;
    }

    state->LastConsistencyCheck = __rdtsc();
    
    if (!consistent) {
        KdPrint(("SecurityEmulation: VALIDATION FAILURES: %u\n", state->ValidationFailures));
    }

    return consistent;
}

VOID SecurityTriggerFailClosed(PSECURITY_EMULATION_STATE state, UINT32 failureCode) {
    if (state) {
        state->ValidationFailures++;
    }
    
    KdPrint(("SecurityEmulation: TRIGGERING FAIL-CLOSED (code=0x%X)\n", failureCode));
    
    // This will call the global fail-closed handler
    HwDiagEnterFailClosed("Security emulation consistency violation");
}

// -----------------------------------------------------------------------------
// Integration Helper (called from VMM Transparency)
// -----------------------------------------------------------------------------
BOOLEAN SecurityEmulationHandleCpuid(PVCPU vcpu, PGUEST_REGS regs) {
    if (!g_SecurityEmulationInitialized) return FALSE;
    VBSEmulateCpuid(&g_SecurityState, vcpu, regs);
    return TRUE;
}

BOOLEAN SecurityEmulationHandleMsr(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite) {
    if (!g_SecurityEmulationInitialized) return FALSE;
    return VBSEmulateMsr(&g_SecurityState, vcpu, regs, isWrite);
}

BOOLEAN SecurityEmulationHandleFirmwareVariable(
    CONST CHAR16* VariableName,
    CONST GUID* VendorGuid,
    UINT32* Attributes,
    UINTN* DataSize,
    VOID* Data,
    BOOLEAN isWrite
) {
    if (!g_SecurityEmulationInitialized) return FALSE;

    if (isWrite) {
        NTSTATUS st = SecureBootEmulateSetVariable(&g_SecurityState, VariableName, VendorGuid, 
                                                   Attributes ? *Attributes : 0, DataSize, Data);
        return NT_SUCCESS(st);
    } else {
        NTSTATUS st = SecureBootEmulateGetVariable(&g_SecurityState, VariableName, VendorGuid,
                                                   Attributes, DataSize, Data);
        return NT_SUCCESS(st);
    }
}

VOID SecurityEmulationApplyHvciToEpt(PVCPU vcpu, UINT64 gpa, UINT64* pte) {
    if (!g_SecurityEmulationInitialized) return;
    HVCIEmulatePagePermissions(&g_SecurityState, 
                                vcpu->BackendPrivate ? ((PVMX_VCPU)vcpu->BackendPrivate)->Ept : NULL,
                                gpa, pte);
}

VOID SecurityEmulationPeriodicValidation(PVCPU vcpu) {
    if (!g_SecurityEmulationInitialized) return;
    
    // Run consistency check periodically (every 1000 VM-exits)
    if ((vcpu->TimingComp.VmExitCount % 1000) == 0) {
        if (!SecurityValidateConsistency(&g_SecurityState)) {
            SecurityTriggerFailClosed(&g_SecurityState, HW_DIAG_FAIL_MASKING_FAILED);
        }
    }
}