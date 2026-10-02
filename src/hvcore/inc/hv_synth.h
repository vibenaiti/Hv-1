// ============================================================================
// hv_synth.h — Sprint 22: Self-Evolving Code & Runtime Synthesis
// Polymorphic Engine 2.0 (Code Synthesis), Instruction Set Randomization (ISR),
// Dynamic Function Re-mapping, TPM/SEV-SNP Root of Trust, DMA/PCIe Covert Channels
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_polymorphic.h"
#include "tpm_mask.h"
#include "ept_shadow.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Version & Build Constants
// ============================================================================
#define HIC_SYNTH_VERSION_MAJOR       2
#define HIC_SYNTH_VERSION_MINOR       2
#define HIC_SYNTH_VERSION_PATCH       0
#define HIC_SYNTH_BUILD_ID            0x22092000  // Sprint 22, 2026-09-20

#define HIC_SYNTH_MAX_TEMPLATES       128
#define HIC_SYNTH_MAX_SYNTHESIZED     256
#define HIC_SYNTH_MAX_FUNCTIONS       512
#define HIC_SYNTH_MAX_DMA_BUFFERS     32
#define HIC_SYNTH_MAX_PCIE_DEVICES    64
#define HIC_SYNTH_TEMPLATE_SIZE       8192
#define HIC_SYNTH_SYNTHESIZED_SIZE    16384
#define HIC_SYNTH_DMA_BUFFER_SIZE     0x10000   // 64KB per buffer
#define HIC_SYNTH_SEED_SIZE           32
#define HIC_SYNTH_HMAC_KEY_SIZE       32

// ============================================================================
// Synthesis Engine Types
// ============================================================================

// Template categories for code synthesis
typedef enum _HIC_SYNTH_TEMPLATE_CATEGORY {
    HIC_SYNTH_TEMPLATE_CRYPTO_AES        = 0,   // AES encryption/decryption
    HIC_SYNTH_TEMPLATE_CRYPTO_CHACHA     = 1,   // ChaCha20 stream cipher
    HIC_SYNTH_TEMPLATE_CRYPTO_HMAC       = 2,   // HMAC-SHA256
    HIC_SYNTH_TEMPLATE_CRYPTO_KDF        = 3,   // HKDF / PBKDF2
    HIC_SYNTH_TEMPLATE_SPOOF_DISK        = 4,
    HIC_SYNTH_TEMPLATE_SPOOF_SMBIOS      = 5,
    HIC_SYNTH_TEMPLATE_SPOOF_PCI         = 6,
    HIC_SYNTH_TEMPLATE_SPOOF_MAC         = 7,
    HIC_SYNTH_TEMPLATE_SPOOF_CPUID       = 8,
    HIC_SYNTH_TEMPLATE_SPOOF_MSR         = 9,
    HIC_SYNTH_TEMPLATE_CORE_DISPATCH     = 10,  // Hypercall dispatch
    HIC_SYNTH_TEMPLATE_CORE_EPT_HANDLER  = 11,  // EPT violation handler
    HIC_SYNTH_TEMPLATE_CORE_VMEXIT       = 12,  // VM-exit handler
    HIC_SYNTH_TEMPLATE_COVER_DMA         = 13,  // DMA covert channel
    HIC_SYNTH_TEMPLATE_COVER_PCIE        = 14,  // PCIe covert channel
    HIC_SYNTH_TEMPLATE_CUSTOM            = 0xFF // User-defined
} HIC_SYNTH_TEMPLATE_CATEGORY;

// Instruction Set Randomization (ISR) modes
typedef enum _HIC_ISR_MODE {
    HIC_ISR_NONE                    = 0,  // No randomization
    HIC_ISR_INSTR_SUBSTITUTION      = 1,  // Semantic-equivalent substitution
    HIC_ISR_JUNK_INJECTION          = 2,  // Junk/opaque predicate injection
    HIC_ISR_REGISTER_RENAME         = 3,  // Register allocation randomization
    HIC_ISR_CONTROL_FLOW_FLATTEN    = 4,  // Control flow flattening
    HIC_ISR_CONSTANT_MASKING        = 5,  // Immediate/constant masking
    HIC_ISR_CUSTOM_MNEMONIC         = 6,  // Custom instruction sequences
    HIC_ISR_MICROARCH_NOISE         = 7,  // Micro-architectural noise (prefetch, etc.)
    HIC_ISR_HYBRID                  = 0xFF // Combination of above
} HIC_ISR_MODE;

// Dynamic function mapping states
typedef enum _HIC_REMAP_STATE {
    HIC_REMAP_IDLE              = 0,
    HIC_REMAP_PENDING           = 1,
    HIC_REMAP_IN_PROGRESS       = 2,
    HIC_REMAP_VERIFYING         = 3,
    HIC_REMAP_COMPLETE          = 4,
    HIC_REMAP_ROLLBACK          = 5,
    HIC_REMAP_FAILED            = 6
} HIC_REMAP_STATE;

// TPM Attestation Emulation
typedef enum _HIC_TPM_ATTESTATION_TYPE {
    HIC_TPM_ATTEST_NONE           = 0,
    HIC_TPM_ATTEST_QUOTE          = 1,  // TPM2_Quote
    HIC_TPM_ATTEST_PCR_READ       = 2,  // TPM2_PCR_Read
    HIC_TPM_ATTEST_GET_CAP        = 3,  // TPM2_GetCapability
    HIC_TPM_ATTEST_CERTIFY        = 4,  // TPM2_Certify
    HIC_TPM_ATTEST_CREATION       = 5   // TPM2_CreationData
} HIC_TPM_ATTESTATION_TYPE;

// SEV-SNP Integration
typedef enum _HIC_SEV_SNP_FEATURE {
    HIC_SEV_SNP_NONE              = 0,
    HIC_SEV_SNP_RMP_VALIDATE      = 1,  // RMP page validation
    HIC_SEV_SNP_VMPL_ISOLATION    = 2,  // VMPL-based isolation
    HIC_SEV_SNP_GHCB_PROTOCOL     = 3,  // GHCB communication
    HIC_SEV_SNP_SEV_SNP_KEYS      = 4,  // VEK/VLEK key management
    HIC_SEV_SNP_REMOTE_ATTEST     = 5,  // Remote attestation
    HIC_SEV_SNP_FULL              = 0xFF
} HIC_SEV_SNP_FEATURE;

// DMA Covert Channel
typedef enum _HIC_DMA_CHANNEL_TYPE {
    HIC_DMA_NONE                  = 0,
    HIC_DMA_SIMULATED_BUFFER      = 1,  // Simulated DMA buffers
    HIC_DMA_REAL_HARDWARE         = 2,  // Real hardware DMA (if available)
    HIC_DMA_EMULATED_DEVICE       = 3   // Emulated PCIe device DMA
} HIC_DMA_CHANNEL_TYPE;

// PCIe Configuration Space Masking
typedef enum _HIC_PCIE_MASK_TARGET {
    HIC_PCIE_MASK_NONE            = 0,
    HIC_PCIE_MASK_VENDOR_ID       = 1,  // Vendor ID (offset 0x00)
    HIC_PCIE_MASK_DEVICE_ID       = 2,  // Device ID (offset 0x02)
    HIC_PCIE_MASK_COMMAND         = 3,  // Command register (offset 0x04)
    HIC_PCIE_MASK_STATUS          = 4,  // Status register (offset 0x06)
    HIC_PCIE_MASK_REVISION_ID     = 5,  // Revision ID (offset 0x08)
    HIC_PCIE_MASK_CLASS_CODE      = 6,  // Class Code (offset 0x09)
    HIC_PCIE_MASK_CACHE_LINE      = 7,  // Cache Line Size (offset 0x0C)
    HIC_PCIE_MASK_LATENCY_TIMER   = 8,  // Latency Timer (offset 0x0D)
    HIC_PCIE_MASK_HEADER_TYPE     = 9,  // Header Type (offset 0x0E)
    HIC_PCIE_MASK_BIST            = 10, // BIST (offset 0x0F)
    HIC_PCIE_MASK_BAR             = 11, // Base Address Registers (0x10-0x27)
    HIC_PCIE_MASK_SUBSYSTEM_VENDOR = 12, // Subsystem Vendor ID (0x2C)
    HIC_PCIE_MASK_SUBSYSTEM_ID    = 13, // Subsystem ID (0x2E)
    HIC_PCIE_MASK_CAPABILITIES    = 14, // Capabilities Pointer (0x34)
    HIC_PCIE_MASK_INTERRUPT_LINE  = 15, // Interrupt Line (0x3C)
    HIC_PCIE_MASK_INTERRUPT_PIN   = 16, // Interrupt Pin (0x3D)
    HIC_PCIE_MASK_ALL             = 0xFFFF
} HIC_PCIE_MASK_TARGET;

// ============================================================================
// Data Structures
// ============================================================================

// Template for code synthesis
typedef struct _HIC_SYNTH_TEMPLATE {
    HIC_SYNTH_TEMPLATE_CATEGORY Category;
    CHAR Name[64];
    UINT8 TemplateCode[HIC_SYNTH_TEMPLATE_SIZE];
    UINT32 TemplateSize;
    UINT32 ParameterCount;          // Number of synthesis parameters
    UINT32 ParameterOffsets[16];    // Offsets in template where params inject
    UINT32 ParameterTypes[16];      // Type encoding for each parameter
    UINT8 SemanticHash[32];         // SHA-256 of semantic behavior
    BOOLEAN IsVerified;             // Passed self-test
    UINT64 VerificationTimestamp;
    UINT32 SynthesisCount;          // Times this template was used
    UINT32 MaxSynthVariants;        // Max variants to generate
} HIC_SYNTH_TEMPLATE, *PHIC_SYNTH_TEMPLATE;

// Synthesized function instance
typedef struct _HIC_SYNTHESIZED_FUNCTION {
    UINT32 InstanceId;
    HIC_SYNTH_TEMPLATE_CATEGORY Category;
    UINT32 TemplateIndex;           // Source template
    UINT8 Code[HIC_SYNTH_SYNTHESIZED_SIZE];
    UINT32 CodeSize;
    UINT8 Parameters[256];          // Concrete parameter values
    UINT32 ParamSize;
    UINT8 SemanticHash[32];         // Must match template
    UINT8 InstanceHash[32];         // Hash of this specific instance
    UINT64 CreatedTimestamp;
    UINT64 LastMutatedTimestamp;
    UINT32 MutationGeneration;
    BOOLEAN IsActive;               // Currently mapped/in-use
    BOOLEAN VerificationPassed;     // Self-test passed
    PVOID MappedAddress;            // Runtime address (if mapped)
    UINT32 MappedSize;
} HIC_SYNTHESIZED_FUNCTION, *PHIC_SYNTHESIZED_FUNCTION;

// ISR Context - per-function randomization state
typedef struct _HIC_ISR_CONTEXT {
    HIC_ISR_MODE ActiveMode;
    UINT8 SubstitutionSeed[HIC_SYNTH_SEED_SIZE];
    UINT8 JunkSeed[HIC_SYNTH_SEED_SIZE];
    UINT8 RegisterMap[16];          // Register remapping
    UINT8 ConstantMasks[32];        // Constant masking keys
    UINT32 JunkDensity;             // 0-100%
    UINT32 SubstitutionRate;        // 0-100%
    UINT32 FlattenDepth;            // Control flow flattening depth
    BOOLEAN MicroarchNoiseEnabled;
    UINT64 LastRandomizationCycle;
    UINT32 RandomizationCount;
} HIC_ISR_CONTEXT, *PHIC_ISR_CONTEXT;

// Dynamic Function Re-mapping Entry
typedef struct _HIC_REMAP_ENTRY {
    UINT32 FunctionId;
    PVOID OriginalAddress;
    PVOID CurrentAddress;
    UINT32 FunctionSize;
    HIC_REMAP_STATE State;
    UINT64 LastRemapCycle;
    UINT32 RemapCount;
    BOOLEAN IsCritical;             // Core function - requires atomic swap
    BOOLEAN HasSelfTest;            // Has verification routine
    PVOID SelfTestRoutine;          // Pointer to self-test
    UINT8 OriginalHash[32];         // SHA-256 of original code
    UINT8 CurrentHash[32];          // SHA-256 of current code
    KSPIN_LOCK RemapLock;
} HIC_REMAP_ENTRY, *PHIC_REMAP_ENTRY;

// TPM Attestation Emulation Context
typedef struct _HIC_TPM_ATTEST_CONTEXT {
    BOOLEAN Enabled;
    TPM_FAKE_PROFILE FakeProfile;   // From tpm_mask.h
    UINT8 AttestationKey[HIC_SYNTH_HMAC_KEY_SIZE];
    UINT8 EndorsementKey[HIC_SYNTH_HMAC_KEY_SIZE];
    UINT32 PCR_Values[24][32];      // PCR bank values (SHA-256)
    BOOLEAN PCR_Locked[24];
    UINT8 QuoteNonce[32];
    UINT64 LastQuoteTimestamp;
    BOOLEAN SimulateValidChain;     // Report valid trust chain
    BOOLEAN MaskHierarchies;        // Hide endorsement/platform
} HIC_TPM_ATTEST_CONTEXT, *PHIC_TPM_ATTEST_CONTEXT;

// SEV-SNP Hardening Context
typedef struct _HIC_SEV_SNP_CONTEXT {
    BOOLEAN Enabled;
    HIC_SEV_SNP_FEATURE ActiveFeatures;
    UINT32 VmplLevel;               // Current VMPL (0-3)
    UINT64 VlekHandle;              // VLEK handle if provisioned
    UINT8 VmplPermissions[4][4096]; // Per-VMPL page permissions
    BOOLEAN RmpValidationActive;
    BOOLEAN GhcbProtocolActive;
    PVOID GhcbPage;                 // Shared GHCB page
    UINT8 Vek[32];                  // VM Encryption Key (emulated)
    UINT8 Vlek[32];                 // VMPL Encryption Key (emulated)
    BOOLEAN IsSnpGuest;             // Running as SNP guest
    BOOLEAN HideFromHypervisor;     // Hide HV structures via RMP
} HIC_SEV_SNP_CONTEXT, *PHIC_SEV_SNP_CONTEXT;

// DMA Covert Channel Buffer
typedef struct _HIC_DMA_BUFFER {
    UINT32 BufferId;
    HIC_DMA_CHANNEL_TYPE Type;
    PVOID VirtualAddress;
    PHYSICAL_ADDRESS PhysicalAddress;
    UINT32 Size;
    UINT8 EncryptionKey[32];        // Per-buffer encryption
    UINT64 SequenceNumber;          // Monotonic sequence
    BOOLEAN IsTransmit;             // TX vs RX
    BOOLEAN IsEncrypted;
    UINT32 ReadOffset;
    UINT32 WriteOffset;
    KEVENT DataReadyEvent;
    KSPIN_LOCK BufferLock;
    UINT64 TotalBytesTransferred;
    UINT64 LastActivityCycle;
} HIC_DMA_BUFFER, *PHIC_DMA_BUFFER;

// PCIe Device Masking Entry
typedef struct _HIC_PCIE_MASK_ENTRY {
    UINT32 DeviceId;
    UINT16 Segment;
    UINT8 Bus;
    UINT8 Device;
    UINT8 Function;
    UINT32 MaskTargets;             // Bitmask of HIC_PCIE_MASK_TARGET
    UINT8 OriginalConfig[4096];     // Original config space
    UINT8 MaskedConfig[4096];       // Masked config space
    BOOLEAN IsVirtualDevice;        // Emulated vs real
    BOOLEAN MaskActive;
    UINT64 LastAccessCycle;
    UINT32 AccessCount;
} HIC_PCIE_MASK_ENTRY, *PHIC_PCIE_MASK_ENTRY;

// Main Synthesis Engine State
typedef struct _HIC_SYNTH_ENGINE {
    KSPIN_LOCK GlobalLock;
    BOOLEAN Initialized;
    BOOLEAN Running;
    
    // Template Engine
    HIC_SYNTH_TEMPLATE Templates[HIC_SYNTH_MAX_TEMPLATES];
    UINT32 TemplateCount;
    UINT8 MasterSeed[HIC_SYNTH_SEED_SIZE];
    
    // Synthesized Functions
    HIC_SYNTHESIZED_FUNCTION Synthesized[HIC_SYNTH_MAX_SYNTHESIZED];
    UINT32 SynthesizedCount;
    
    // ISR Contexts (per-function)
    HIC_ISR_CONTEXT IsrContexts[HIC_SYNTH_MAX_FUNCTIONS];
    UINT32 IsrContextCount;
    
    // Dynamic Re-mapping
    HIC_REMAP_ENTRY RemapTable[HIC_SYNTH_MAX_FUNCTIONS];
    UINT32 RemapCount;
    UINT64 RemapCycleInterval;      // Cycles between remaps
    UINT64 LastGlobalRemapCycle;
    BOOLEAN RemapWorkerActive;
    HANDLE RemapWorkerThread;
    KEVENT RemapTriggerEvent;
    
    // TPM Attestation
    HIC_TPM_ATTEST_CONTEXT TpmAttest;
    
    // SEV-SNP
    HIC_SEV_SNP_CONTEXT SevSnp;
    
    // DMA Covert Channels
    HIC_DMA_BUFFER DmaBuffers[HIC_SYNTH_MAX_DMA_BUFFERS];
    UINT32 DmaBufferCount;
    BOOLEAN DmaChannelsActive;
    
    // PCIe Masking
    HIC_PCIE_MASK_ENTRY PcieDevices[HIC_SYNTH_MAX_PCIE_DEVICES];
    UINT32 PcieDeviceCount;
    BOOLEAN PcieMaskingActive;
    
    // Statistics
    UINT64 TotalSyntheses;
    UINT64 TotalMutations;
    UINT64 TotalRemaps;
    UINT64 SelfTestPasses;
    UINT64 SelfTestFailures;
    UINT64 DmaBytesTransferred;
    UINT64 PcieAccessesMasked;
    
    // Verification
    UINT8 GlobalIntegrityHash[32];
    BOOLEAN IntegrityVerified;
    UINT64 LastIntegrityCheck;
} HIC_SYNTH_ENGINE, *PHIC_SYNTH_ENGINE;

extern HIC_SYNTH_ENGINE g_HicSynthEngine;

// ============================================================================
// Public API
// ============================================================================

// Core Initialization
NTSTATUS HicSynthInit(VOID);
VOID HicSynthCleanup(VOID);
BOOLEAN HicSynthIsRunning(VOID);
NTSTATUS HicSynthGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// Template Management
NTSTATUS HicSynthRegisterTemplate(
    HIC_SYNTH_TEMPLATE_CATEGORY category,
    const CHAR* name,
    const UINT8* templateCode,
    UINT32 templateSize,
    const UINT32* paramOffsets,
    UINT32 paramCount,
    UINT32 maxVariants,
    PUINT32 outTemplateIndex
);

NTSTATUS HicSynthLoadBuiltinTemplates(VOID);
NTSTATUS HicSynthVerifyTemplate(UINT32 templateIndex);

// Code Synthesis (Polymorphic Engine 2.0)
NTSTATUS HicSynthGenerateFunction(
    HIC_SYNTH_TEMPLATE_CATEGORY category,
    const UINT8* parameters,
    UINT32 paramSize,
    HIC_ISR_MODE isrMode,
    PHIC_SYNTHESIZED_FUNCTION* outFunction
);

NTSTATUS HicSynthMutateFunction(
    UINT32 functionId,
    HIC_ISR_MODE newIsrMode,
    PHIC_SYNTHESIZED_FUNCTION* outFunction
);

NTSTATUS HicSynthVerifyFunction(UINT32 functionId);
NTSTATUS HicSynthRunSelfTest(UINT32 functionId, BOOLEAN* outPassed);

// Instruction Set Randomization (ISR)
NTSTATUS HicIsrInitContext(UINT32 functionId, HIC_ISR_MODE mode);
NTSTATUS HicIsrRandomizeCode(
    UINT32 functionId,
    UINT8* code,
    UINT32 codeSize,
    PHIC_ISR_CONTEXT context,
    UINT8* outCode,
    PUINT32 outSize
);

NTSTATUS HicIsrGenerateSubstitution(
    const UINT8* original,
    UINT32 origSize,
    PHIC_ISR_CONTEXT context,
    UINT8* outCode,
    PUINT32 outSize
);

NTSTATUS HicIsrInjectJunk(
    UINT8* code,
    UINT32 codeSize,
    PHIC_ISR_CONTEXT context,
    UINT32 maxSize,
    UINT8* outCode,
    PUINT32 outSize
);

NTSTATUS HicIsrRemapRegisters(
    UINT8* code,
    UINT32 codeSize,
    const UINT8* regMap,
    UINT8* outCode,
    PUINT32 outSize
);

NTSTATUS HicIsrMaskConstants(
    UINT8* code,
    UINT32 codeSize,
    const UINT8* masks,
    UINT8* outCode,
    PUINT32 outSize
);

NTSTATUS HicIsrFlattenControlFlow(
    UINT8* code,
    UINT32 codeSize,
    UINT32 depth,
    UINT8* outCode,
    PUINT32 outSize
);

// Dynamic Function Re-mapping
NTSTATUS HicRemapRegisterFunction(
    PVOID originalAddress,
    UINT32 size,
    BOOLEAN isCritical,
    PVOID selfTestRoutine,
    PUINT32 outFunctionId
);

NTSTATUS HicRemapTrigger(UINT32 functionId);
NTSTATUS HicRemapTriggerAll(VOID);
NTSTATUS HicRemapExecuteRemap(UINT32 functionId, PVOID newAddress);
NTSTATUS HicRemapVerifyAndCommit(UINT32 functionId);
NTSTATUS HicRemapRollback(UINT32 functionId);
NTSTATUS HicRemapGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// TPM Attestation Emulation
NTSTATUS HicTpmAttestInit(const TPM_FAKE_PROFILE* profile);
VOID HicTpmAttestCleanup(VOID);
NTSTATUS HicTpmAttestGenerateQuote(
    const UINT8* nonce,
    UINT32 nonceSize,
    UINT16 pcrSelection,
    UINT8* outQuote,
    PUINT32 outQuoteSize
);

NTSTATUS HicTpmAttestSimulatePcrRead(
    UINT32 pcrIndex,
    UINT8* outDigest,
    PUINT32 outDigestSize
);

NTSTATUS HicTpmAttestSimulateGetCapability(
    UINT32 capability,
    UINT32 property,
    UINT8* outData,
    PUINT32 outDataSize
);

NTSTATUS HicTpmAttestSetProfile(const TPM_FAKE_PROFILE* profile);
VOID HicTpmAttestGetProfile(PTPM_FAKE_PROFILE outProfile);

// SEV-SNP Hardening
NTSTATUS HicSevSnpInit(HIC_SEV_SNP_FEATURE features);
VOID HicSevSnpCleanup(VOID);
NTSTATUS HicSevSnpEnableRmpValidation(BOOLEAN enable);
NTSTATUS HicSevSnpSetVmplPermissions(UINT32 vmpl, UINT64 gpaBase, UINT32 pages, UINT8 permissions);
NTSTATUS HicSevSnpHandleVmexit(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason);
NTSTATUS HicSevSnpProvisionKeys(VOID);
BOOLEAN HicSevSnpIsSnpGuest(VOID);

// DMA Covert Channels
NTSTATUS HicDmaInitChannel(
    HIC_DMA_CHANNEL_TYPE type,
    UINT32 bufferSize,
    BOOLEAN isTransmit,
    PUINT32 outBufferId
);

NTSTATUS HicDmaWriteBuffer(
    UINT32 bufferId,
    const UINT8* data,
    UINT32 size,
    BOOLEAN encrypt
);

NTSTATUS HicDmaReadBuffer(
    UINT32 bufferId,
    UINT8* outData,
    PUINT32 inOutSize,
    BOOLEAN decrypt
);

NTSTATUS HicDmaSignalDataReady(UINT32 bufferId);
BOOLEAN HicDmaWaitForData(UINT32 bufferId, UINT64 timeoutUs);
NTSTATUS HicDmaCleanupChannel(UINT32 bufferId);

// PCIe Configuration Space Masking
NTSTATUS HicPcieMaskRegisterDevice(
    UINT16 segment,
    UINT8 bus,
    UINT8 device,
    UINT8 function,
    UINT32 maskTargets,
    BOOLEAN isVirtual,
    PUINT32 outDeviceId
);

NTSTATUS HicPcieMaskApply(UINT32 deviceId);
NTSTATUS HicPcieMaskRemove(UINT32 deviceId);
NTSTATUS HicPcieMaskHandleConfigRead(
    UINT32 deviceId,
    UINT16 offset,
    UINT32* outValue
);

NTSTATUS HicPcieMaskHandleConfigWrite(
    UINT32 deviceId,
    UINT16 offset,
    UINT32 value
);

NTSTATUS HicPcieMaskCreateVirtualDevice(
    UINT16 vendorId,
    UINT16 deviceId,
    UINT8 classCode[3],
    PUINT32 outDeviceId
);

NTSTATUS HicPcieMaskEnumDevices(PVOID outList, UINT32 bufferSize, PUINT32 outCount);

// Integrated Mutation Cycle (master orchestrator)
NTSTATUS HicSynthRunMutationCycle(VOID);
NTSTATUS HicSynthScheduleMutationCycle(UINT64 intervalCycles);
VOID HicSynthCancelMutationCycle(VOID);

// Cross-module Integration
NTSTATUS HicSynthIntegrateWithPolymorphic(VOID);
NTSTATUS HicSynthIntegrateWithRelocation(VOID);
NTSTATUS HicSynthIntegrateWithTpmMask(VOID);
NTSTATUS HicSynthIntegrateWithEptShadow(VOID);

// Verification & Integrity
NTSTATUS HicSynthVerifyGlobalIntegrity(VOID);
NTSTATUS HicSynthComputeIntegrityHash(PUINT8 outHash);
BOOLEAN HicSynthIsIntegrityValid(VOID);

#if defined(__cplusplus)
}
#endif