// ============================================================================
// sev_snp.h — SEV-SNP / AMD-V Hardening
// Attestation (VCEK/VLEK), RMP, VMPL 0-3, GHCB, VMCE AES-256-XTS
// ============================================================================
#pragma once

#include "hvcore.h"

// ============================================================================
// SEV-SNP Constants
// ============================================================================
#define SEV_SNP_MAGIC       0x53455653  // 'SEVS'
#define SEV_SNP_VERSION     1

// SEV-SNP CPUID
#define CPUID_SEV_SNP_LEAF      0x8000001F
#define CPUID_SEV_SNP_EAX       0
#define CPUID_SEV_SNP_EBX       1
#define CPUID_SEV_SNP_ECX       2
#define CPUID_SEV_SNP_EDX       3

// SEV-SNP MSRs
#define MSR_SEV_STATUS          0xC0010131
#define MSR_SEV_ES_GHCB         0xC0010130
#define MSR_SEV_GHCB            0xC0010130

// SEV-SNP Features (CPUID 0x8000001F)
#define SEV_SNP_FEATURE_SEV      (1 << 0)
#define SEV_SNP_FEATURE_SEV_ES   (1 << 1)
#define SEV_SNP_FEATURE_SNP      (1 << 2)
#define SEV_SNP_FEATURE_VMPL     (1 << 3)
#define SEV_SNP_FEATURE_RMP      (1 << 4)
#define SEV_SNP_FEATURE_GHCB     (1 << 5)
#define SEV_SNP_FEATURE_VMCE     (1 << 6)
#define SEV_SNP_FEATURE_SEV_TB   (1 << 7)
#define SEV_SNP_FEATURE_ID_BLOCK (1 << 8)

// VMPL Levels (0-3)
#define VMPL_MAX_LEVELS         4
#define VMPL_HYPERVISOR         0
#define VMPL_GUEST_HIGH         1
#define VMPL_GUEST_MEDIUM       2
#define VMPL_GUEST_LOW          3

// ============================================================================
// GHCB (Guest-Hypervisor Communication Block)
// ============================================================================
#define GHCB_PROTOCOL_VERSION   1
#define GHCB_MAGIC              0x47484342  // 'GHCB'

typedef struct _GHCB {
    UINT64 Magic;
    UINT64 Version;
    UINT64 Usage;
    UINT64 Reserved0[2];
    // Guest request / Hypervisor response
    struct {
        UINT32 SwExitCode;
        UINT32 SwExitInfo1;
        UINT64 SwExitInfo2;
        UINT64 SwScratch;
        UINT64 SwExitInfo2b;
        UINT64 Reserved[6];
    } Guest;
    struct {
        UINT32 SwExitCode;
        UINT32 SwExitInfo1;
        UINT64 SwExitInfo2;
        UINT64 SwScratch;
        UINT64 Reserved[3];
    } Hypervisor;
    UINT8 Reserved1[512];
} GHCB, *PGHCB;

// GHCB Usage Types
#define GHCB_USAGE_SVM_FEATURES     0
#define GHCB_USAGE_TERMINATE        1
#define GHCB_USAGE_VMPL             2
#define GHCB_USAGE_RMP              3
#define GHCB_USAGE_GHCB_INFO        3

// ============================================================================
// RMP (Reverse Map Table)
// ============================================================================
typedef struct _RMP_ENTRY {
    UINT64 Assigned;        // Page assigned to guest
    UINT64 Vmpl;            // VMPL level (0-3)
    UINT64 Immutability;    // Immutable pages
    UINT64 PageSize;        // Page size encoding
    UINT64 Gpa;             // Guest physical address
    UINT64 Reserved;
} RMP_ENTRY, *PRMP_ENTRY;

typedef struct _RMP_TABLE {
    PRMP_ENTRY Entries;
    UINT64 EntryCount;
    UINT64 TableBasePa;
    KSPIN_LOCK Lock;
} RMP_TABLE, *PRMP_TABLE;

// ============================================================================
// VMCE (VM Communication Encryption)
// ============================================================================
#define VMCE_ALGORITHM_AES_256_XTS  1

typedef struct _VMCE_KEY {
    UINT8 Key[64];  // 256-bit key + 256-bit tweak
    UINT64 Tweak;
    BOOLEAN Active;
} VMCE_KEY, *PVMCE_KEY;

// ============================================================================
// SEV-SNP Attestation
// ============================================================================
typedef struct _SEV_SNP_ATTESTATION {
    UINT32 Magic;
    UINT32 Version;
    UINT64 Timestamp;
    UINT64 ReportId;
    UINT64 Policy;
    UINT64 FamilyId;
    UINT64 ImageId;
    UINT64 Vmpl;
    UINT64 SignatureAlgorithm;
    UINT8 Signature[512];
    UINT8 ReportData[64];
    UINT8 Measurement[48];
} SEV_SNP_ATTESTATION, *PSEV_SNP_ATTESTATION;

// ============================================================================
// SEV-SNP State
// ============================================================================
typedef struct _SEV_SNP_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    BOOLEAN SevEnabled;
    BOOLEAN SevEsEnabled;
    BOOLEAN SnpEnabled;
    
    // VMPLs
    BOOLEAN VmplEnabled[4];
    UINT8 CurrentVmpl;
    
    // GHCB
    PGHCB GHCB;
    UINT64 GHCBPa;
    
    // RMP
    PRMP_TABLE RmpTable;
    
    // VMCE
    BOOLEAN VmceEnabled;
    PVMCE_KEY VmceKey;
    
    // Keys
    UINT8 Vcek[64];    // VCEK (VMPL0)
    UINT8 Vlek[4][64]; // VLEKs per VMPL
    
    // Attestation
    UINT8 VcekCertificate[4096];
    UINT32 VcekCertSize;
    
    // Statistics
    UINT64 AttestationRequests;
    UINT64 AttestationSuccess;
    UINT64 RmpQueries;
    UINT64 RmpUpdates;
    UINT64 VmceEncryptions;
    UINT64 VmceDecryptions;
    UINT64 VmplTransitions;
} SEV_SNP_STATE, *PSEV_SNP_STATE;

// ============================================================================
// SEV-SNP API
// ============================================================================
NTSTATUS SevSnpGlobalInit(VOID);
VOID SevSnpGlobalCleanup(VOID);
NTSTATUS SevSnpVcpuInit(PVCPU vcpu);
VOID SevSnpVcpuCleanup(PVCPU vcpu);

NTSTATUS SevSnpInitVmpl(UINT8 vmpl, UINT64 policy);
NTSTATUS SevSnpSetVmpl(UINT8 vmpl);
NTSTATUS SevSnpGetVmpl(PUINT8 outVmpl);

NTSTATUS SevSnpRmpAdjust(UINT64 gpa, UINT64 size, UINT8 vmpl, BOOLEAN immutable);
NTSTATUS SevSnpRmpQuery(UINT64 gpa, PUINT8 outVmpl, PBOOLEAN outImmutable);
NTSTATUS SevSnpRmpValidate(UINT64 gpa, UINT64 size);

NTSTATUS SevSnpGhcbInit(PVCPU vcpu);
VOID SevSnpGhcbCleanup(PVCPU vcpu);
NTSTATUS SevSnpGhcbDispatch(PVCPU vcpu, UINT32 type);

NTSTATUS SevSnpVmceInit(VOID);
VOID SevSnpVmceCleanup(VOID);
NTSTATUS SevSnpVmceEncrypt(PVOID src, PVOID dst, UINT64 size, UINT64 tweak);
NTSTATUS SevSnpVmceDecrypt(PVOID src, PVOID dst, UINT64 size, UINT64 tweak);

NTSTATUS SevSnpAttestationGenerate(PSEV_SNP_ATTESTATION out, const UINT8* reportData, UINT32 reportDataSize);
NTSTATUS SevSnpAttestationVerify(const UINT8* attestation, UINT32 size);