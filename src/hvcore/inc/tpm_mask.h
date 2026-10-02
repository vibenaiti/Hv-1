// ============================================================================
// tpm_mask.h — TPM Identity Masking Module

// ============================================================================
#pragma once

#include "hvcore_types.h"
#include "hardware/hw_types.h"

// ============================================================================
// TPM Mask Constants
// ============================================================================
#define TPM_MASK_MAGIC         0x54504D4D  // 'TPMM'
#define TPM_MASK_VERSION       1

// TPM MMIO Register Offsets (TIS)
#define TPM_MMIO_DID_VID    0xF00
#define TPM_MMIO_RID        0xF04
#define TPM_MMIO_STS        0xF08
#define TPM_MMIO_DATA_FIFO  0xF80
#define TPM_MMIO_INTF_CAP   0xF84
#define TPM_MMIO_ACCESS     0xF0C

// TPM Status Register Bits
#define TPM_STS_VALID            (1 << 7)
#define TPM_STS_COMMAND_READY    (1 << 6)
#define TPM_STS_GO               (1 << 5)
#define TPM_STS_DATA_AVAIL       (1 << 4)
#define TPM_STS_EXPECT           (1 << 3)
#define TPM_STS_SELF_TEST_DONE   (1 << 2)
#define TPM_STS_RESPONSE_RETRY   (1 << 1)

// TPM Access Register Bits
#define TPM_ACCESS_ACTIVE        (1 << 0)
#define TPM_ACCESS_REQUEST_USE   (1 << 1)

// TPM Interface Capability
#define TPM_INTF_CAP_LOCALITY_0  (1 << 0)
#define TPM_INTF_CAP_LOCALITY_1  (1 << 1)
#define TPM_INTF_CAP_LOCALITY_2  (1 << 2)
#define TPM_INTF_CAP_LOCALITY_3  (1 << 3)
#define TPM_INTF_CAP_LOCALITY_4  (1 << 4)

// TPM 2.0 Commands
#define TPM_CC_GET_CAPABILITY    0x0000017A
#define TPM_CC_CREATE_PRIMARY    0x00000163
#define TPM_CC_QUOTE             0x00000182
#define TPM_CC_PCR_EXTEND        0x00000183

// TPM Capabilities
#define TPM_CAP_TPM_PROPERTIES   0x0000010A
#define TPM_CAP_TPM_VERSION      0x0000010B
#define TPM_CAP_COMMANDS         0x0000010C
#define TPM_CAP_ALGORITHMS       0x0000010D

// TPM Manufacturer IDs
#define TPM_MANUFACTURER_INFINEON  0x49465820  // 'IFX '
#define TPM_MANUFACTURER_STMICRO   0x53544D20  // 'STM '
#define TPM_MANUFACTURER_NUVOTON   0x4E545A20  // 'NTZ '
#define TPM_MANUFACTURER_NATIONAL  0x4E534320  // 'NSC '

// TPM Types
#define TPM_TYPE_DISCRETE      0
#define TPM_TYPE_INTEGRATED    1
#define TPM_TYPE_FIRMWARE      2
#define TPM_TYPE_VIRTUAL       3

// ============================================================================
// TPM Mask Structures
// ============================================================================
typedef struct _TPM_FAKE_PROFILE {
    UINT32 Magic;
    UINT32 Version;
    CHAR   ManufacturerId[4];           // e.g. "IFX "
    CHAR   VendorString1[4];            // e.g. "INFINEON"
    CHAR   VendorString2[4];
    CHAR   VendorString3[4];
    CHAR   VendorString4[4];
    UINT64 FirmwareVersion1;
    UINT64 FirmwareVersion2;
    UINT32 TpmType;                     // 0=Discrete, 1=Integrated, 2=Firmware, 3=Virtual
    BOOLEAN MaskEndorsementHierarchy;   // Hide endorsement hierarchy
    BOOLEAN MaskPlatformHierarchy;      // Hide platform hierarchy
    BOOLEAN InterceptMmioReads;         // Intercept MMIO register reads
    BOOLEAN InterceptGetCapability;     // Intercept TPM2_GetCapability
    BOOLEAN PassthroughCryptoOps;       // Let real TPM handle crypto
} TPM_FAKE_PROFILE, *PTPM_FAKE_PROFILE;

typedef struct _TPM_MMIO_REGISTER {
    UINT64 GpaBase;
    UINT32 Pages;
    UINT32 Locality;                    // 0-4, or 0xFF for all
} TPM_MMIO_REGISTER, *PTPM_MMIO_REGISTER;

// TPM Command State Machine
typedef struct _TPM_COMMAND_STATE {
    UINT32 ExpectedCommand;
    UINT32 BytesReceived;
    UINT8  Buffer[4096];
    UINT32 BytesWritten;
    BOOLEAN InProgress;
} TPM_COMMAND_STATE, *PTPM_COMMAND_STATE;

typedef struct _TPM_MASK_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    BOOLEAN ProfileLoaded;
    TPM_FAKE_PROFILE Profile;
    TPM_MMIO_REGISTER MmioReg[16];
    UINT32 MmioRegCount;
    TPM_COMMAND_STATE CmdState;
    KSPIN_LOCK Lock;
} TPM_MASK_STATE, *PTPM_MASK_STATE;

typedef struct _TPM_MASK_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ProfileIndex;
    BOOLEAN EnableMmioIntercept;
    BOOLEAN EnableGetCapabilitySpoof;
    BOOLEAN EnableHierarchyMasking;
    UINT32 Reserved;
} TPM_MASK_CONFIG, *PTPM_MASK_CONFIG;

// ============================================================================
// TPM Mask API
// ============================================================================
NTSTATUS TpmMaskGlobalInit(VOID);
VOID TpmMaskGlobalCleanup(VOID);
NTSTATUS TpmMaskVcpuInit(PVCPU vcpu);
VOID TpmMaskVcpuCleanup(PVCPU vcpu);

NTSTATUS TpmMaskConfigure(const TPM_MASK_CONFIG* config);
NTSTATUS TpmMaskGetState(PTPM_MASK_STATE out);
NTSTATUS TpmMaskSetProfile(const TPM_FAKE_PROFILE* profile);
NTSTATUS TpmMaskRegisterMmio(const TPM_MMIO_REGISTER* reg);

VOID TpmMaskHandleMmioRead(PVCPU vcpu, UINT64 gpa, UINT8* buffer, UINT32 size);
VOID TpmMaskHandleMmioWrite(PVCPU vcpu, UINT64 gpa, const UINT8* buffer, UINT32 size);
BOOLEAN TpmMaskHandleTpmCommand(PVCPU vcpu, const UINT8* cmdBuffer, UINT32 cmdSize, UINT8* respBuffer, UINT32* respSize);

VOID TpmMaskGetProfile(PTPM_FAKE_PROFILE out);

