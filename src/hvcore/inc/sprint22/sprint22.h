// ============================================================================
// sprint22.h — Sprint 22 Public API
// ============================================================================
#pragma once

#include "hvcore.h"
#include "hv_synthesis.h"
#include "tpm_attestation.h"
#include "sev_snp.h"
#include "dma_channel.h"
#include "hv_remap.h"

// ============================================================================
// Sprint 22 Module Bitmasks
// ============================================================================
#define SPRINT22_MOD_SYNTHESIS      (1U << 0)
#define SPRINT22_MOD_TPM_ATTEST     (1U << 1)
#define SPRINT22_MOD_SEV_SNP        (1U << 2)
#define SPRINT22_MOD_DMA_CHANNEL    (1U << 3)
#define SPRINT22_MOD_REMAP          (1U << 4)
#define SPRINT22_MOD_ALL            0xFFFFFFFF

#define SPRINT22_VERSION            1
#define SPRINT22_MAGIC              0x53503232  // 'SP22'

// ============================================================================
// Sprint 22 Configuration / State Types
// ============================================================================
typedef struct _SPRINT22_CONTEXT SPRINT22_CONTEXT, *PSPRINT22_CONTEXT;

typedef struct _SPRINT22_CONFIG {
    UINT32  Magic;
    UINT32  Version;
    UINT32  MutationIntervalMs;
    UINT32  AttestationIntervalMs;
    UINT32  MigrationIntervalMs;
    BOOLEAN SynthesisDrivesRemap;
    BOOLEAN SevSnpProtectsSynthesis;
    BOOLEAN DmaExfiltratesTelemetry;
    BOOLEAN TpmAttestsRemap;
    UINT32  ModuleMask;
    UINT32  Reserved[3];
} SPRINT22_CONFIG, *PSPRINT22_CONFIG;

typedef struct _SPRINT22_STATE {
    UINT32  Magic;
    UINT32  Version;
    UINT32  InitializedModules;
    UINT32  ActiveModules;
    UINT32  LastStatus;
    UINT64  LastMutationTime;
    UINT64  LastAttestationTime;
    UINT64  LastMigrationTime;
    UINT32  TotalMutations;
    UINT32  TotalAttestations;
    UINT32  TotalMigrations;
    UINT32  Reserved[4];
} SPRINT22_STATE, *PSPRINT22_STATE;

// ============================================================================
// Sprint 22 Public API
// ============================================================================
NTSTATUS Sprint22GlobalInit(VOID);
VOID Sprint22GlobalCleanup(VOID);
NTSTATUS Sprint22VcpuInit(PVCPU vcpu);
VOID Sprint22VcpuCleanup(PVCPU vcpu);

NTSTATUS Sprint22Initialize(UINT32 moduleMask);
VOID Sprint22Cleanup(VOID);
NTSTATUS Sprint22EnableModule(UINT32 module);
NTSTATUS Sprint22DisableModule(UINT32 module);

NTSTATUS Sprint22SetConfig(const SPRINT22_CONFIG* config);
VOID Sprint22GetState(PSPRINT22_STATE out);

NTSTATUS Sprint22Mutate(VOID);
NTSTATUS Sprint22GenerateAttestation(VOID);
NTSTATUS Sprint22VerifyAttestation(const UINT8* attestation, UINT32 size);

VOID Sprint22RunIntegratedMutation(UINT32 triggerMask);