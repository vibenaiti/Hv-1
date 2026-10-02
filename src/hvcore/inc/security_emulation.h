// ============================================================================
// security_emulation.h — Security Emulation Module
// Single source of truth: CPUID/MSR/CR/EPT validation cross-module
// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Security Emulation Constants
// ============================================================================
#define SECURITY_EMULATION_MAGIC    0x53454345  // 'SECE'
#define SECURITY_EMULATION_VERSION  1

// ============================================================================
// Security Emulation State
// ============================================================================
typedef struct _SECURITY_EMULATION_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    BOOLEAN CpuidValidationEnabled;
    BOOLEAN MsrValidationEnabled;
    BOOLEAN CrValidationEnabled;
    BOOLEAN EptValidationEnabled;
    UINT32 CpuidMismatchCount;
    UINT32 MsrMismatchCount;
    UINT32 CrMismatchCount;
    UINT32 EptMismatchCount;
    UINT32 TotalValidations;
    UINT32 TotalMismatches;
    UINT32 AutoDisableThreshold;
    BOOLEAN AutoDisableEnabled;
} SECURITY_EMULATION_STATE, *PSECURITY_EMULATION_STATE;

// ============================================================================
// Security Emulation API
// ============================================================================
NTSTATUS SecurityEmulationGlobalInit(VOID);
VOID SecurityEmulationGlobalCleanup(VOID);
NTSTATUS SecurityEmulationVcpuInit(PVCPU vcpu);
VOID SecurityEmulationVcpuCleanup(PVCPU vcpu);

BOOLEAN SecurityEmulationValidateCpuid(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN SecurityEmulationValidateMsr(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
BOOLEAN SecurityEmulationValidateCr(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
BOOLEAN SecurityEmulationValidateEpt(PVCPU vcpu, UINT64 gpa, UINT64 qual);
BOOLEAN SecurityEmulationValidateHvciPermissions(VOID);

VOID SecurityEmulationRecordCpuidMismatch(PVCPU vcpu);
VOID SecurityEmulationRecordMsrMismatch(PVCPU vcpu);
VOID SecurityEmulationRecordCrMismatch(PVCPU vcpu);
VOID SecurityEmulationRecordEptMismatch(PVCPU vcpu);

VOID SecurityEmulationGetState(PSECURITY_EMULATION_STATE out);
VOID SecurityEmulationResetCounters(VOID);
VOID SecurityEmulationEnableAutoDisable(BOOLEAN enable);

