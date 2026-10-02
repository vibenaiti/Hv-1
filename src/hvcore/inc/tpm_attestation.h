// ============================================================================
// tpm_attestation.h — TPM 2.0 Attestation Emulation
// ============================================================================
#pragma once

#include "hvcore.h"
#include "hardware/hw_types.h"

// ============================================================================
// TPM 2.0 Constants
// ============================================================================
#define TPM2_MAX_SESSIONS          3
#define TPM2_MAX_KEYS              16
#define TPM2_MAX_PCRS              24
#define TPM2_MAX_NV_INDICES        32

// TPM 2.0 Commands
#define TPM_CC_CREATE_PRIMARY      0x00000163
#define TPM_CC_CREATE              0x00000165
#define TPM_CC_LOAD                0x00000167
#define TPM_CC_QUOTE               0x00000182
#define TPM_CC_PCR_EXTEND          0x00000183
#define TPM_CC_PCR_READ            0x00000185
#define TPM_CC_GET_CAPABILITY      0x0000017A

// TPM Capabilities
#define TPM_CAP_TPM_PROPERTIES     0x0000010A
#define TPM_CAP_TPM_VERSION        0x0000010B
#define TPM_CAP_COMMANDS           0x0000010C
#define TPM_CAP_ALGORITHMS         0x0000010D
#define TPM_CAP_HANDLES            0x0000010E

// ============================================================================
// TPM 2.0 Structures (simplified for kernel use)
// ============================================================================
typedef struct _TPM2B_DIGEST {
    UINT16 size;
    UINT8  buffer[64];
} TPM2B_DIGEST, *PTPM2B_DIGEST;

typedef struct _TPM2B_PUBLIC {
    UINT16 size;
    UINT8  buffer[512];
} TPM2B_PUBLIC, *PTPM2B_PUBLIC;

typedef struct _TPM2B_PRIVATE {
    UINT16 size;
    UINT8  buffer[512];
} TPM2B_PRIVATE, *PTPM2B_PRIVATE;

typedef struct _TPM2B_SENSITIVE {
    UINT16 size;
    UINT8  buffer[256];
} TPM2B_SENSITIVE, *PTPM2B_SENSITIVE;

typedef struct _TPMT_SIGNATURE_RSA {
    UINT16 hashAlg;
    TPM2B_DIGEST signature;
} TPMT_SIGNATURE_RSA, *PTPMT_SIGNATURE_RSA;

typedef struct _TPMT_SIGNATURE_ECC {
    UINT16 hashAlg;
    TPM2B_DIGEST signatureR;
    TPM2B_DIGEST signatureS;
} TPMT_SIGNATURE_ECC, *PTPMT_SIGNATURE_ECC;

typedef struct _TPMT_SIGNATURE {
    UINT16 sigAlg;
    union {
        TPMT_SIGNATURE_RSA rsa;
        TPMT_SIGNATURE_ECC ecc;
    } signature;
} TPMT_SIGNATURE, *PTPMT_SIGNATURE;

typedef struct _TPM2B_ATTEST {
    UINT16 size;
    UINT8  attestationData[1024];
} TPM2B_ATTEST, *PTPM2B_ATTEST;

typedef struct _TPMS_CLOCK_INFO {
    UINT64 clock;
    UINT32 resetCount;
    UINT32 restartCount;
    BOOLEAN safe;
} TPMS_CLOCK_INFO, *PTPMS_CLOCK_INFO;

typedef struct _TPMS_ATTEST_CERTIFY {
    TPM2B_DIGEST name;
    TPM2B_DIGEST qualifiedName;
} TPMS_ATTEST_CERTIFY, *PTPMS_ATTEST_CERTIFY;

typedef struct _TPMS_ATTEST_CREATION {
    TPM2B_DIGEST objectName;
    TPM2B_DIGEST creationHash;
} TPMS_ATTEST_CREATION, *PTPMS_ATTEST_CREATION;

typedef struct _TPMS_ATTEST_QUOTE {
    TPM2B_DIGEST pcrSelect;
    TPM2B_DIGEST pcrDigest;
} TPMS_ATTEST_QUOTE, *PTPMS_ATTEST_QUOTE;

typedef struct _TPMS_ATTEST_COMMAND_AUDIT {
    UINT64 auditCounter;
    TPM2B_DIGEST commandDigest;
} TPMS_ATTEST_COMMAND_AUDIT, *PTPMS_ATTEST_COMMAND_AUDIT;

typedef struct _TPMS_ATTEST_SESSION_AUDIT {
    BOOLEAN exclusiveSession;
    TPM2B_DIGEST sessionDigest;
} TPMS_ATTEST_SESSION_AUDIT, *PTPMS_ATTEST_SESSION_AUDIT;

typedef struct _TPMS_ATTEST_TIME {
    TPMS_CLOCK_INFO clockInfo;
    UINT64 firmwareVersion;
} TPMS_ATTEST_TIME, *PTPMS_ATTEST_TIME;

typedef struct _TPMS_ATTEST {
    UINT32 magic;
    UINT32 type;
    UINT64 qualifiedSigner;
    TPM2B_DIGEST extraData;
    TPMS_CLOCK_INFO clockInfo;
    UINT64 firmwareVersion;
    union {
        TPMS_ATTEST_CERTIFY certify;
        TPMS_ATTEST_CREATION creation;
        TPMS_ATTEST_QUOTE quote;
        TPMS_ATTEST_COMMAND_AUDIT commandAudit;
        TPMS_ATTEST_SESSION_AUDIT sessionAudit;
        TPMS_ATTEST_TIME time;
    } attested;
} TPMS_ATTEST, *PTPMS_ATTEST;

// ============================================================================
// PCR Structure
// ============================================================================
typedef struct _TPM_PCR {
    UINT32 index;
    TPM2B_DIGEST value;
    BOOLEAN extended;
} TPM_PCR, *PTPM_PCR;

// ============================================================================
// Key Hierarchy
// ============================================================================
typedef struct _TPM_KEY {
    UINT32 handle;
    UINT32 parentHandle;
    TPM2B_PUBLIC publicArea;
    TPM2B_PRIVATE privateArea;
    TPM2B_SENSITIVE sensitive;
    BOOLEAN loaded;
} TPM_KEY, *PTPM_KEY;

// ============================================================================
// TPM State
// ============================================================================
typedef struct _TPM_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    
    // Hierarchies
    BOOLEAN EndorsementEnabled;
    BOOLEAN PlatformEnabled;
    BOOLEAN StorageEnabled;
    
    // PCRs (24)
    TPM_PCR pcrs[24];
    UINT32 pcrCount;
    
    // Key Hierarchy
    TPM_KEY keys[16];
    UINT32 keyCount;
    
    // NV Indices
    struct {
        UINT32 index;
        UINT32 attributes;
        UINT16 size;
        UINT8 data[4096];
        BOOLEAN defined;
    } nvIndices[32];
    UINT32 nvCount;
    
    // Sessions
    struct {
        UINT32 handle;
        UINT64 startTime;
        BOOLEAN active;
    } sessions[3];
    UINT32 sessionCount;
    

    CHAR manufacturerId[4];           // e.g. "IFX "
    CHAR vendorString1[4];
    CHAR vendorString2[4];
    CHAR vendorString3[4];
    CHAR vendorString4[4];
    UINT64 firmwareVersion1;
    UINT64 firmwareVersion2;
    UINT32 tpmType;                   // 0=Discrete, 1=Integrated, 2=Firmware, 3=Virtual
    
    // Hierarchy masking
    BOOLEAN maskEndorsementHierarchy;
    BOOLEAN maskPlatformHierarchy;
    BOOLEAN interceptMmioReads;
    BOOLEAN interceptGetCapability;
    BOOLEAN passthroughCryptoOps;
    
} TPM_STATE, *PTPM_STATE;

// ============================================================================
// TPM 2.0 API
// ============================================================================
NTSTATUS Tpm2GlobalInit(VOID);
VOID Tpm2GlobalCleanup(VOID);
NTSTATUS Tpm2VcpuInit(PVCPU vcpu);
VOID Tpm2VcpuCleanup(PVCPU vcpu);

NTSTATUS Tpm2CreatePrimary(UINT32 hierarchy, PTPM_KEY* outKey);
NTSTATUS Tpm2Create(PTPM_KEY parent, PTPM_KEY* outKey);
NTSTATUS Tpm2Load(PTPM_KEY parent, PTPM_KEY* outKey);
NTSTATUS Tpm2Quote(PTPM_KEY key, PTPM2B_DIGEST qualifyingData, PTPM2B_ATTEST* outAttest, PTPMT_SIGNATURE* outSignature);
NTSTATUS Tpm2PcrExtend(UINT32 pcrIndex, const TPM2B_DIGEST* digests, UINT32 count);
NTSTATUS Tpm2PcrRead(UINT32 pcrIndex, PTPM2B_DIGEST* outDigest);
NTSTATUS Tpm2GetCapability(UINT32 capability, UINT32 property, UINT32 propertyCount, PVOID outData, PUINT32 outSize);

NTSTATUS Tpm2DispatchCommand(PVCPU vcpu, const UINT8* cmdBuffer, UINT32 cmdSize, UINT8* respBuffer, UINT32* respSize);
VOID Tpm2GetState(PVOID out);
NTSTATUS Tpm2VerifyAttestation(const UINT8* attestation, UINT32 size);