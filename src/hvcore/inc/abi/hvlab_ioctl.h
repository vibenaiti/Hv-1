// ============================================================================
// hvlab_ioctl.h — Lab-safe control contract
//
// Shared by the kernel diagnostic driver and the user-mode probe.
// ============================================================================
#pragma once

#define HVLAB_DEVICE_NAME     L"\\Device\\HvCoreR15"
#define HVLAB_DOS_NAME        L"\\DosDevices\\Global\\HvCoreR15"
#define HVLAB_DOS_PATH        L"\\\\.\\HvCoreR15"

#define HVLAB_IOCTL_BASE 0x800
#define HVLAB_IOCTL_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 0, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define HVLAB_IOCTL_CPUID \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 1, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define HVLAB_IOCTL_LAUNCH \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 2, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define HVLAB_IOCTL_TEST_SUPPORT \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 3, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define HVLAB_IOCTL_CONFIG_PROFILE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 4, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_GET_PROFILE_BUFFER \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 5, METHOD_BUFFERED, FILE_READ_ACCESS)
#define HVLAB_IOCTL_SELECT_IDENTITY_PROFILE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 6, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_MSR_TRANSFORM \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 7, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_GET_IDENTITY_PROFILE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 8, METHOD_BUFFERED, FILE_READ_ACCESS)
#define HVLAB_IOCTL_SMBIOS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 9, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_PCI \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 10, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_EDID \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 11, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define HVLAB_IOCTL_MSR_TSC_CONTROL \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 12, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
// R3 NPT write-watch: arm/disarm de pagina alvo + ring de escritores no status.
#define HVLAB_IOCTL_WATCH \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 13, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
// R3: resolucao VA->GPA (attach no processo, walk manual das page tables).
#define HVLAB_IOCTL_WATCH_RESOLVE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 14, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
// R3: leitura/escrita direta de PCI config space via CF8/CFC (para validacao do intercept).
#define HVLAB_IOCTL_PCI_CFG \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 15, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
// R3: diagnostic status do PCI spoof (target, enabled, counters).
#define HVLAB_IOCTL_PCI_SPOOF_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 16, METHOD_BUFFERED, FILE_READ_ACCESS)
// R3: read a DWORD from the shadowed ECAM config space of the target GPU.
#define HVLAB_IOCTL_PCI_ECAM_READ \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 20, METHOD_BUFFERED, FILE_READ_ACCESS)
// R3: load a different HIC hardware era profile (DORMANT state only).
#define HVLAB_IOCTL_LOAD_HIC_PROFILE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 17, METHOD_BUFFERED, FILE_WRITE_ACCESS)
// R3: read the MAC address chosen by the active HIC profile.
#define HVLAB_IOCTL_MAC_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 18, METHOD_BUFFERED, FILE_READ_ACCESS)
// R3: read the disk serial chosen by the active HIC profile.
#define HVLAB_IOCTL_DISK_SPOOF_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 19, METHOD_BUFFERED, FILE_READ_ACCESS)
// PROBE-PULL (NESTED_PROBE): drena o ring de observacao nested via pull
// (usermode chama; kernel NUNCA empurra — o flush por work item a partir do
// vmexit foi a causa raiz dos freezes pre-v0.36). Sem NESTED_PROBE_ENABLE o
// caso retorna STATUS_NOT_SUPPORTED.
#define HVLAB_IOCTL_PROBE_DUMP \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 21, METHOD_BUFFERED, FILE_READ_ACCESS)
// PROBE-PULL: leitura fisica tardia (dump do VMCB12 etc.) em PASSIVE —
// substitui a leitura no exit (v0.41; a leitura no exit travava em GIF=0).
#define HVLAB_IOCTL_PROBE_READPHYS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, HVLAB_IOCTL_BASE + 22, METHOD_BUFFERED, FILE_READ_ACCESS)

#define HVLAB_PROBE_READPHYS_MAX  4096U

typedef struct _HVLAB_PROBE_READPHYS_REQUEST {
    UINT64 Gpa;    // endereco fisico (com NPT 1:1, GPA==PA)
    UINT32 Size;   // 1..HVLAB_PROBE_READPHYS_MAX
} HVLAB_PROBE_READPHYS_REQUEST, *PHVLAB_PROBE_READPHYS_REQUEST;

typedef struct _HVLAB_PROBE_READPHYS_RESPONSE {
    UINT32 Status;  // 0 = ok
    UINT32 Size;    // bytes validos apos este header
    // seguido por Size bytes de dados
} HVLAB_PROBE_READPHYS_RESPONSE, *PHVLAB_PROBE_READPHYS_RESPONSE;

// Entrada do ring de probe (48B; layout identico ao ring kernel).
#pragma pack(push, 1)
typedef struct _HVLAB_PROBE_ENTRY {
    UINT64 Tsc;
    UINT32 Cpu;
    UINT32 Code;
    UINT64 A;
    UINT64 B;
    UINT64 C;
    UINT64 D;
} HVLAB_PROBE_ENTRY, *PHVLAB_PROBE_ENTRY;
#pragma pack(pop)

// Codes do ring (espelho dos SVM_PROBE_CODE_* do kernel).
#define HVLAB_PROBE_CODE_VMCB12_HDR    1U  // A=vmrunCount B=vmcb12Gpa C=rip D=readStatus
#define HVLAB_PROBE_CODE_VMCB12_FIELD  2U  // A=fieldId B=value
#define HVLAB_PROBE_CODE_INSTR         3U  // A=exitCode B=rip C=guestRax
#define HVLAB_PROBE_CODE_MSR_READ      4U  // A=msr B=valor devolvido C=rip
#define HVLAB_PROBE_CODE_MSR_WRITE     5U  // A=msr B=valor escrito (NAO aplicado) C=rip
#define HVLAB_PROBE_CODE_CPUID         6U  // A=leaf|subleaf<<32 B=eax|ebx<<32 C=ecx|edx<<32 D=rip
#define HVLAB_PROBE_CODE_VMRUN_SUMMARY 7U  // A=vmrunCount B=vmcb12Gpa C=rip
#define HVLAB_PROBE_CODE_MARKER        8U  // A=markerId (1=init 2=stop-flush 3=shutdown)

typedef struct _HVLAB_PROBE_DUMP_RESPONSE {
    UINT64 WrittenTotal;    // total produzido desde o boot
    UINT64 FlushedTotal;    // total drenado (pos-drain)
    UINT32 Overflow;        // 1 = produtor passou do consumidor (houve perda)
    UINT32 Count;           // entradas validas apos este header
    // seguido por Count * sizeof(HVLAB_PROBE_ENTRY)
} HVLAB_PROBE_DUMP_RESPONSE, *PHVLAB_PROBE_DUMP_RESPONSE;

#define IOCTL_HV_TACTICAL_INJECT_ANOMALY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB98, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HV_TACTICAL_RESET \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB99, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_HV_CPUID_BATCH \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HV_MSR_BATCH \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HV_NPT_QUERY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9C, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_NPT_RESET \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9D, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_HV_NPT_VALIDATE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9E, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_PHASEF_CONTROL \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB9F, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_HV_PHASEF_LOG_QUERY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA0, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_PHASEG_PERFORMANCE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA1, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_HV_BOOT_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA2, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_BOOT_QUERY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA3, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_TPM_TELEMETRY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA4, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_TPM_RESET \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA5, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_HV_TPM_VALIDATE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA6, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_HV_STATE_SAVE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA7, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_HV_STATE_LOAD \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA8, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_HV_STATE_VERIFY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBA9, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_SECURE_BOOT_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAA, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_FIRMWARE_PCR_QUERY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAB, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_SECURE_BOOT_VERIFY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAC, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_HV_AUDIT_REPORT \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAD, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_MEMORY_MAP \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAE, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_LATENCY_HISTOGRAM \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBAF, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_HIC_BRIDGE_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBB0, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_NPT_SHADOW_STATS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBB1, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HV_NPT_SHADOW_PEEK \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBB2, METHOD_BUFFERED, FILE_READ_ACCESS)

#define HVLAB_NPT_SHADOW_PEEK_SIZE 4104U

#define HVLAB_HIC_BRIDGE_VERSION                  1U
#define HVLAB_HIC_BRIDGE_STATUS_SIZE              128U
#define HVLAB_NPT_SHADOW_STATS_SIZE               128U

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_NPT_SHADOW_STATS {
    UINT32 Version;
    UINT32 Size;
    UINT32 Magic;
    UINT32 Initialized;
    UINT64 TotalViolations;
    UINT64 ReadViolations;
    UINT64 WriteViolations;
    UINT64 ExecViolations;
    UINT64 ShadowSwaps;
    UINT64 ShadowRestores;
    UINT64 TlbFlushes;
    UINT64 DecoyInjections;
    UINT64 PageCount;
    UINT64 RegionCount;
    UINT64 TotalIntercepts;
    UINT64 Reserved[3];
} HVLAB_NPT_SHADOW_STATS, *PHVLAB_NPT_SHADOW_STATS;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_NPT_SHADOW_STATS) == HVLAB_NPT_SHADOW_STATS_SIZE);
C_ASSERT(__alignof(HVLAB_NPT_SHADOW_STATS) == 64);

#pragma pack(push, 1)
typedef struct _HVLAB_NPT_SHADOW_PEEK {
    UINT64 Gpa;
    UINT8  Data[4096];
} HVLAB_NPT_SHADOW_PEEK, *PHVLAB_NPT_SHADOW_PEEK;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_NPT_SHADOW_PEEK) == HVLAB_NPT_SHADOW_PEEK_SIZE);

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_HIC_BRIDGE_STATUS {
    UINT32 Version;
    UINT32 Size;
    UINT32 CoreVersion;
    UINT32 DriverLoaded;
    UINT32 Initialized;
    UINT32 SvmEnabled;
    UINT32 NptEnabled;
    UINT32 NptPoolReady;
    UINT32 VirtualizationSupported;
    UINT32 Backend;
    UINT32 ActiveProcessorCount;
    UINT32 TacticalState;
    UINT64 TscFrequencyHz;
    UINT64 VmEntryCount;
    UINT64 VmExitCount;
    UINT64 EjectCount;
    UINT64 ConfigGeneration;
    UINT64 TacticalTotalAnomalyCount;
    UINT64 Reserved[4];
} HVLAB_HIC_BRIDGE_STATUS, *PHVLAB_HIC_BRIDGE_STATUS;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_HIC_BRIDGE_STATUS) == HVLAB_HIC_BRIDGE_STATUS_SIZE);
C_ASSERT(__alignof(HVLAB_HIC_BRIDGE_STATUS) == 64);

#define HVLAB_TPM_TELEMETRY_VERSION              1U
#define HVLAB_TPM_VERSION_20                      2U
#define HVLAB_TPM_PCR_COUNT                       24U
#define HVLAB_TPM_EXTEND_LOG_COUNT                32U
#define HVLAB_TPM_DIGEST_SIZE                     32U
#define HVLAB_TPM_CONTROL_AREA_PA                 0x00000000F7210510ULL
#define HVLAB_TPM_OPERATION_QUERY                 0U
#define HVLAB_TPM_OPERATION_RESET                 1U
#define HVLAB_TPM_OPERATION_VALIDATE              2U
#define HVLAB_TPM_REQUEST_ARM_VALIDATION          0x00000001U
#define HVLAB_TPM_REGISTER_CONTROL_AREA           1U
#define HVLAB_TPM_REGISTER_INTERFACE_ID           2U
#define HVLAB_TPM_REGISTER_COMMAND_READY          3U
#define HVLAB_TPM_REGISTER_STS                    4U
#define HVLAB_TPM_REGISTER_START                  5U
#define HVLAB_TPM_ACCESS_READ                     0x00000001U
#define HVLAB_TPM_ACCESS_WRITE                    0x00000002U
#define HVLAB_TPM_ENTRY_VALID                     0x80000000U
#define HVLAB_TPM_FLAG_CRB_MAPPED                 0x00000001U
#define HVLAB_TPM_FLAG_NPT_ACCESS_OBSERVED        0x00000002U
#define HVLAB_TPM_FLAG_PCR_VALUES_PRESENT         0x00000004U
#define HVLAB_TPM_FLAG_COMMAND_AUDIT_PRESENT      0x00000008U
#define HVLAB_TPM_VALIDATE_ABI                    0x00000001U
#define HVLAB_TPM_VALIDATE_CRB                    0x00000002U
#define HVLAB_TPM_VALIDATE_NPT_ACCESS             0x00000004U
#define HVLAB_TPM_VALIDATE_PCR_0_23               0x00000008U
#define HVLAB_TPM_VALIDATE_AUDIT_TRAIL             0x00000010U
#define HVLAB_TPM_REQUEST_SIZE                    64U
#define HVLAB_TPM_PCR_VALUE_SIZE                  64U
#define HVLAB_TPM_EXTEND_LOG_ENTRY_SIZE           64U
#define HVLAB_TPM_TELEMETRY_SIZE                  3840U

#define HVLAB_TPM2_CC_STARTUP                      0x00000144U
#define HVLAB_TPM2_CC_GET_RANDOM                   0x0000017BU
#define HVLAB_TPM2_CC_PCR_READ                     0x0000017EU
#define HVLAB_TPM2_CC_PCR_EXTEND                   0x00000182U
#define HVLAB_TPM2_ALG_SHA256                      0x000BU

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_TPM_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT64 Reserved[6];
} HVLAB_TPM_REQUEST, *PHVLAB_TPM_REQUEST;

typedef __declspec(align(64)) struct _HVLAB_TPM_PCR_VALUE {
    UINT32 Version;
    UINT32 Size;
    UINT32 PcrIndex;
    UINT32 Algorithm;
    UINT32 Valid;
    UINT32 DigestSize;
    UINT64 Timestamp;
    UINT8 Digest[HVLAB_TPM_DIGEST_SIZE];
} HVLAB_TPM_PCR_VALUE, *PHVLAB_TPM_PCR_VALUE;

typedef __declspec(align(64)) struct _HVLAB_TPM_EXTEND_LOG_ENTRY {
    UINT32 Version;
    UINT32 Size;
    UINT64 Timestamp;
    UINT32 CommandCode;
    UINT32 PcrIndex;
    UINT8 Digest[HVLAB_TPM_DIGEST_SIZE];
    UINT32 Sequence;
    UINT32 Flags;
} HVLAB_TPM_EXTEND_LOG_ENTRY, *PHVLAB_TPM_EXTEND_LOG_ENTRY;

typedef __declspec(align(64)) struct _HVLAB_TPM_TELEMETRY {
    UINT32 Version;
    UINT32 Size;
    UINT32 TPMVersion;
    UINT32 Flags;
    UINT8 HeaderPadding[48];
    HVLAB_TPM_PCR_VALUE PCRValues[HVLAB_TPM_PCR_COUNT];
    HVLAB_TPM_EXTEND_LOG_ENTRY ExtendLog[HVLAB_TPM_EXTEND_LOG_COUNT];
    UINT32 LastCommand;
    UINT32 Locality;
    UINT64 ControlAreaPa;
    UINT64 AccessCount;
    UINT64 ReadAccessCount;
    UINT64 WriteAccessCount;
    UINT64 CommandCount;
    UINT64 ExtendCount;
    UINT64 PcrReadCount;
    UINT64 StartupCount;
    UINT64 GetRandomCount;
    UINT64 LastTimestamp;
    UINT64 LastAccessPa;
    UINT64 MonitoringLatencyP50Cycles;
    UINT64 MonitoringLatencyP99Cycles;
    UINT64 TscFrequencyHz;
    INT32 Status;
    UINT32 ValidationMask;
    UINT64 Reserved[6];
} HVLAB_TPM_TELEMETRY, *PHVLAB_TPM_TELEMETRY;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_TPM_REQUEST) == HVLAB_TPM_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_PCR_VALUE) == HVLAB_TPM_PCR_VALUE_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_EXTEND_LOG_ENTRY) == HVLAB_TPM_EXTEND_LOG_ENTRY_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_TELEMETRY) == HVLAB_TPM_TELEMETRY_SIZE);
C_ASSERT(__alignof(HVLAB_TPM_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_TPM_PCR_VALUE) == 64);
C_ASSERT(__alignof(HVLAB_TPM_EXTEND_LOG_ENTRY) == 64);
C_ASSERT(__alignof(HVLAB_TPM_TELEMETRY) == 64);

#define HVLAB_BOOT_VERSION                       1U
#define HVLAB_BOOT_STATUS_SIZE                   64U

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_BOOT_STATUS {
    UINT32 Version;
    UINT32 Size;
    BOOLEAN Initialized;
    BOOLEAN SVMEnabled;
    BOOLEAN NPTEnabled;
    UINT64 FirstBootTimestamp;
    BOOLEAN NPTPoolReady;
    UINT8 Reserved[44];
} HVLAB_BOOT_STATUS, *PHVLAB_BOOT_STATUS;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_BOOT_STATUS) == HVLAB_BOOT_STATUS_SIZE);
C_ASSERT(__alignof(HVLAB_BOOT_STATUS) == 64);

#define HVLAB_PHASEG_VERSION                     3U
#define HVLAB_PHASEG_OPERATION_QUERY             0U
#define HVLAB_PHASEG_OPERATION_RESET             1U
#define HVLAB_PHASEG_OPERATION_RUN               2U
#define HVLAB_PHASEG_PATH_CPUID                  0U
#define HVLAB_PHASEG_PATH_MSR                    1U
#define HVLAB_PHASEG_PATH_COUNT                  2U
#define HVLAB_PHASEG_LOCK_CPUID                  0U
#define HVLAB_PHASEG_LOCK_MSR                    1U
#define HVLAB_PHASEG_LOCK_FIRMWARE               2U
#define HVLAB_PHASEG_LOCK_CONFIG                 3U
#define HVLAB_PHASEG_LOCK_TACTICAL               4U
#define HVLAB_PHASEG_LOCK_NPT                    5U
#define HVLAB_PHASEG_LOCK_TPM                    6U
#define HVLAB_PHASEG_LOCK_STATE                  7U
#define HVLAB_PHASEG_LOCK_SECURE_BOOT            8U
#define HVLAB_PHASEG_LOCK_AUDIT                  9U
#define HVLAB_PHASEG_LOCK_COUNT                  10U
#define HVLAB_PHASEG_BUCKET_COUNT                32U
#define HVLAB_PHASEG_MIN_SAMPLES                 100U
#define HVLAB_PHASEG_MAX_SAMPLES                 100000U
#define HVLAB_PHASEG_REQUEST_SIZE                32U
#define HVLAB_PHASEG_PATH_RESULT_SIZE            328U
#define HVLAB_PHASEG_LOCK_RESULT_SIZE            64U
#define HVLAB_PHASEG_RESULT_SIZE                 1632U
#define HVLAB_PHASEG_ALIGN_CPUID_LOCK            (1ULL << 0)
#define HVLAB_PHASEG_ALIGN_MSR_LOCK              (1ULL << 1)
#define HVLAB_PHASEG_ALIGN_FIRMWARE_LOCK         (1ULL << 2)
#define HVLAB_PHASEG_ALIGN_CONFIG_LOCK           (1ULL << 3)
#define HVLAB_PHASEG_ALIGN_TACTICAL_LOCK         (1ULL << 4)
#define HVLAB_PHASEG_ALIGN_NPT_LOCK              (1ULL << 5)
#define HVLAB_PHASEG_ALIGN_TACTICAL_STATE        (1ULL << 6)
#define HVLAB_PHASEG_ALIGN_LOCK_METRICS          (1ULL << 7)
#define HVLAB_PHASEG_ALIGN_CPUID_COUNTERS        (1ULL << 8)
#define HVLAB_PHASEG_ALIGN_MSR_COUNTERS          (1ULL << 9)
#define HVLAB_PHASEG_ALIGN_HAL_STATE              (1ULL << 10)
#define HVLAB_PHASEG_ALIGN_TPM_LOCK              (1ULL << 11)
#define HVLAB_PHASEG_ALIGN_STATE_LOCK            (1ULL << 12)
#define HVLAB_PHASEG_ALIGN_SECURE_BOOT_LOCK      (1ULL << 13)
#define HVLAB_PHASEG_ALIGN_AUDIT_LOCK            (1ULL << 14)
#define HVLAB_PHASEG_ALIGN_REQUIRED              ((1ULL << 15) - 1ULL)

#pragma pack(push, 1)
typedef struct _HVLAB_PHASEG_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT32 Path;
    UINT32 SampleCount;
    UINT64 Reserved;
} HVLAB_PHASEG_REQUEST, *PHVLAB_PHASEG_REQUEST;

typedef struct _HVLAB_PHASEG_PATH_RESULT {
    UINT32 Version;
    UINT32 Size;
    UINT32 Path;
    UINT32 Flags;
    UINT64 SampleCount;
    UINT64 MinimumCycles;
    UINT64 MaximumCycles;
    UINT64 TotalCycles;
    UINT64 P50Cycles;
    UINT64 P95Cycles;
    UINT64 P99Cycles;
    UINT64 Buckets[HVLAB_PHASEG_BUCKET_COUNT];
} HVLAB_PHASEG_PATH_RESULT, *PHVLAB_PHASEG_PATH_RESULT;

typedef struct _HVLAB_PHASEG_LOCK_RESULT {
    UINT32 Version;
    UINT32 Size;
    UINT32 LockId;
    UINT32 Flags;
    UINT64 AcquisitionCount;
    UINT64 ContentionCount;
    UINT64 WaitCycles;
    UINT64 MaximumWaitCycles;
    UINT64 Reserved[2];
} HVLAB_PHASEG_LOCK_RESULT, *PHVLAB_PHASEG_LOCK_RESULT;

typedef struct _HVLAB_PHASEG_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 Operation;
    UINT64 TscFrequencyHz;
    UINT64 Sequence;
    UINT64 BucketUpperBounds[HVLAB_PHASEG_BUCKET_COUNT];
    HVLAB_PHASEG_PATH_RESULT Paths[HVLAB_PHASEG_PATH_COUNT];
    HVLAB_PHASEG_LOCK_RESULT Locks[HVLAB_PHASEG_LOCK_COUNT];
    UINT64 CacheAlignmentMask;
    UINT64 CacheAlignmentRequiredMask;
    UINT64 Reserved[4];
} HVLAB_PHASEG_RESULT, *PHVLAB_PHASEG_RESULT;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_PHASEG_REQUEST) == HVLAB_PHASEG_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_PATH_RESULT) == HVLAB_PHASEG_PATH_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_LOCK_RESULT) == HVLAB_PHASEG_LOCK_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_RESULT) == HVLAB_PHASEG_RESULT_SIZE);

#define HVLAB_AUDIT_VERSION                       1U
#define HVLAB_AUDIT_PATH_CPUID                    0U
#define HVLAB_AUDIT_PATH_MSR                      1U
#define HVLAB_AUDIT_PATH_TPM                      2U
#define HVLAB_AUDIT_PATH_NPT                      3U
#define HVLAB_AUDIT_PATH_COUNT                    4U
#define HVLAB_AUDIT_BUCKET_COUNT                  32U
#define HVLAB_MEMORY_MAP_MAX_ENTRIES              32U
#define HVLAB_MEMORY_MAP_ENTRY_SIZE               64U
#define HVLAB_MEMORY_MAP_REPORT_SIZE              2112U
#define HVLAB_LATENCY_HISTOGRAM_SIZE              640U
#define HVLAB_LATENCY_HISTOGRAM_REPORT_SIZE       2624U
#define HVLAB_AUDIT_REPORT_SIZE                   4800U
#define HVLAB_AUDIT_INTEGRITY_HASH_SIZE           32U

#define HVLAB_MEMORY_TYPE_DRIVER_IMAGE            1U
#define HVLAB_MEMORY_TYPE_DRIVER_OBJECT           2U
#define HVLAB_MEMORY_TYPE_DEVICE_OBJECT           3U
#define HVLAB_MEMORY_TYPE_CORE_STATE              4U
#define HVLAB_MEMORY_TYPE_RESOURCE_LOCKS          5U
#define HVLAB_MEMORY_TYPE_CONFIGURATION           6U
#define HVLAB_MEMORY_TYPE_TELEMETRY               7U
#define HVLAB_MEMORY_TYPE_STATE_CACHE             8U
#define HVLAB_MEMORY_TYPE_AUDIT_STATE             9U
#define HVLAB_MEMORY_TYPE_HAL_STATE               10U
#define HVLAB_MEMORY_TYPE_SVM_STATE               11U
#define HVLAB_MEMORY_TYPE_VCPU_CONTEXT            12U

#define HVLAB_MEMORY_PERMISSION_READ              0x00000001U
#define HVLAB_MEMORY_PERMISSION_WRITE             0x00000002U
#define HVLAB_MEMORY_PERMISSION_EXECUTE           0x00000004U
#define HVLAB_MEMORY_MAP_FLAG_COMPLETE            0x00000001ULL
#define HVLAB_MEMORY_ENTRY_FLAG_DYNAMIC           0x00000001ULL
#define HVLAB_MEMORY_ENTRY_FLAG_CACHE_ALIGNED     0x00000002ULL

#define HVLAB_HISTOGRAM_FLAG_SNAPSHOT_RACED       0x00000001U
#define HVLAB_HISTOGRAM_FLAG_NO_SAMPLES           0x00000002U

#define HVLAB_AUDIT_VALIDATE_ABI                  0x00000001U
#define HVLAB_AUDIT_VALIDATE_MEMORY_MAP           0x00000002U
#define HVLAB_AUDIT_VALIDATE_LATENCY              0x00000004U
#define HVLAB_AUDIT_VALIDATE_CONFIGURATION        0x00000008U
#define HVLAB_AUDIT_VALIDATE_INTEGRITY            0x00000010U
#define HVLAB_AUDIT_VALIDATE_LOCK_HIERARCHY       0x00000020U
#define HVLAB_AUDIT_VALIDATE_REQUIRED             0x0000003FU

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_MEMORY_MAP_ENTRY {
    UINT32 Version;
    UINT32 Size;
    UINT64 Base;
    UINT64 RegionSize;
    UINT32 Type;
    UINT32 Permissions;
    UINT64 Flags;
    UINT64 Reserved[3];
} HVLAB_MEMORY_MAP_ENTRY, *PHVLAB_MEMORY_MAP_ENTRY;

typedef __declspec(align(64)) struct _HVLAB_MEMORY_MAP_REPORT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 EntryCount;
    UINT64 Generation;
    UINT64 Flags;
    UINT64 Reserved[4];
    HVLAB_MEMORY_MAP_ENTRY Entries[HVLAB_MEMORY_MAP_MAX_ENTRIES];
} HVLAB_MEMORY_MAP_REPORT, *PHVLAB_MEMORY_MAP_REPORT;

typedef __declspec(align(64)) struct _HVLAB_LATENCY_HISTOGRAM {
    UINT32 Version;
    UINT32 Size;
    UINT32 Path;
    UINT32 Flags;
    UINT64 TscFrequencyHz;
    UINT64 SampleCount;
    UINT64 MinimumCycles;
    UINT64 MaximumCycles;
    UINT64 TotalCycles;
    UINT64 P50Cycles;
    UINT64 P95Cycles;
    UINT64 P99Cycles;
    UINT64 BucketUpperBounds[HVLAB_AUDIT_BUCKET_COUNT];
    UINT64 Buckets[HVLAB_AUDIT_BUCKET_COUNT];
    UINT64 Reserved[6];
} HVLAB_LATENCY_HISTOGRAM, *PHVLAB_LATENCY_HISTOGRAM;

typedef __declspec(align(64)) struct _HVLAB_LATENCY_HISTOGRAM_REPORT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 HistogramCount;
    UINT64 Generation;
    UINT64 TscFrequencyHz;
    UINT64 Reserved[4];
    HVLAB_LATENCY_HISTOGRAM Histograms[HVLAB_AUDIT_PATH_COUNT];
} HVLAB_LATENCY_HISTOGRAM_REPORT, *PHVLAB_LATENCY_HISTOGRAM_REPORT;

typedef __declspec(align(64)) struct _HVLAB_AUDIT_REPORT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 ValidationMask;
    UINT64 TimestampTsc;
    UINT64 TscFrequencyHz;
    UINT64 Generation;
    UINT32 MemoryMapEntryCount;
    UINT32 ConfigurationValid;
    UINT64 CriticalStructureBytes;
    UINT64 ReservedHeader;
    HVLAB_MEMORY_MAP_REPORT MemoryMap;
    HVLAB_LATENCY_HISTOGRAM LatencyHistogramCPUID;
    HVLAB_LATENCY_HISTOGRAM LatencyHistogramMSR;
    HVLAB_LATENCY_HISTOGRAM LatencyHistogramTPM;
    HVLAB_LATENCY_HISTOGRAM LatencyHistogramNPT;
    UINT8 IntegrityHash[HVLAB_AUDIT_INTEGRITY_HASH_SIZE];
    UINT8 ReservedDigest[32];
} HVLAB_AUDIT_REPORT, *PHVLAB_AUDIT_REPORT;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_MEMORY_MAP_ENTRY) == HVLAB_MEMORY_MAP_ENTRY_SIZE);
C_ASSERT(sizeof(HVLAB_MEMORY_MAP_REPORT) == HVLAB_MEMORY_MAP_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_LATENCY_HISTOGRAM) == HVLAB_LATENCY_HISTOGRAM_SIZE);
C_ASSERT(sizeof(HVLAB_LATENCY_HISTOGRAM_REPORT) ==
         HVLAB_LATENCY_HISTOGRAM_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_AUDIT_REPORT) == HVLAB_AUDIT_REPORT_SIZE);
C_ASSERT(__alignof(HVLAB_MEMORY_MAP_ENTRY) == 64);
C_ASSERT(__alignof(HVLAB_MEMORY_MAP_REPORT) == 64);
C_ASSERT(__alignof(HVLAB_LATENCY_HISTOGRAM) == 64);
C_ASSERT(__alignof(HVLAB_LATENCY_HISTOGRAM_REPORT) == 64);
C_ASSERT(__alignof(HVLAB_AUDIT_REPORT) == 64);

#define HVLAB_NPT_VERSION                       1U
#define HVLAB_NPT_OPERATION_QUERY               0U
#define HVLAB_NPT_OPERATION_RESET               1U
#define HVLAB_NPT_OPERATION_VALIDATE            2U
#define HVLAB_NPT_REQUEST_FLAG_ARM_NPF           0x00000001U
#define HVLAB_NPT_FLAG_VALIDATION_ARMED         0x00000001U
#define HVLAB_NPT_FLAG_HARDWARE_NPF_OBSERVED    0x00000002U
#define HVLAB_NPT_VALIDATE_POOL_BALANCED         0x00000001U
#define HVLAB_NPT_VALIDATE_POOL_NO_FAILURES      0x00000002U
#define HVLAB_NPT_VALIDATE_NPF_RESUMED           0x00000004U
#define HVLAB_NPT_VALIDATE_NPF_NO_FAILURES       0x00000008U
#define HVLAB_NPT_VALIDATE_NPF_LATENCY           0x00000010U
#define HVLAB_NPT_VALIDATE_REQUIRED              0x0000001FU
#define HVLAB_NPT_ACTION_NONE                    0U
#define HVLAB_NPT_ACTION_RESUMED                 1U
#define HVLAB_NPT_ACTION_FAILED                  2U
#define HVLAB_NPT_REQUEST_SIZE                   64U
#define HVLAB_NPT_RESULT_SIZE                    256U

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_NPT_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT64 Reserved[6];
} HVLAB_NPT_REQUEST, *PHVLAB_NPT_REQUEST;

typedef __declspec(align(64)) struct _HVLAB_NPT_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32  Status;
    UINT32 Flags;
    UINT64 PoolCapacityPages;
    UINT64 PoolInUsePages;
    UINT64 PoolHighWaterPages;
    UINT64 PoolAcquireCount;
    UINT64 PoolReleaseCount;
    UINT64 PoolBuildFailures;
    UINT64 PoolActiveInstances;
    UINT64 PoolCreatedInstances;
    UINT64 PoolDestroyedInstances;
    UINT64 PoolOutstandingPages;
    UINT64 NpfInterceptCount;
    UINT64 NpfResumeCount;
    UINT64 NpfFailureCount;
    UINT64 NpfReadCount;
    UINT64 NpfWriteCount;
    UINT64 NpfExecuteCount;
    UINT64 NpfLatencyMinCycles;
    UINT64 NpfLatencyMaxCycles;
    UINT64 NpfLatencyTotalCycles;
    UINT64 NpfLatencyP50Cycles;
    UINT64 NpfLatencyP99Cycles;
    UINT64 NpfLastGpa;
    UINT64 NpfLastErrorCode;
    UINT64 TscFrequencyHz;
    UINT32 NpfLastCpu;
    UINT32 NpfLastAction;
    UINT32 ValidationMask;
    UINT32 SampleCount;
    UINT64 Reserved[4];
} HVLAB_NPT_RESULT, *PHVLAB_NPT_RESULT;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_NPT_REQUEST) == HVLAB_NPT_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_NPT_RESULT) == HVLAB_NPT_RESULT_SIZE);
C_ASSERT(__alignof(HVLAB_NPT_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_NPT_RESULT) == 64);

#define HVLAB_PHASEF_VERSION                    1U
#define HVLAB_PHASEF_REQUEST_SIZE               64U
#define HVLAB_PHASEF_REPORT_SIZE                256U
#define HVLAB_PHASEF_EVENT_SIZE                 64U
#define HVLAB_PHASEF_LOG_RESULT_SIZE            640U
#define HVLAB_PHASEF_MAX_EVENTS                 8U
#define HVLAB_PHASEF_OPERATION_QUERY            0U
#define HVLAB_PHASEF_OPERATION_APPLY_CONFIG     1U
#define HVLAB_PHASEF_OPERATION_SYNCHRONIZE      2U
#define HVLAB_PHASEF_OPERATION_RESET_TELEMETRY  3U
#define HVLAB_PHASEF_OPERATION_VALIDATE         4U
#define HVLAB_PHASEF_OPERATION_SECURE_TEARDOWN  5U
#define HVLAB_PHASEF_PROFILE_BALANCED           0U
#define HVLAB_PHASEF_PROFILE_PERFORMANCE        1U
#define HVLAB_PHASEF_PROFILE_DIAGNOSTIC         2U
#define HVLAB_PHASEF_LOG_DISABLED               0U
#define HVLAB_PHASEF_LOG_ANOMALIES               1U
#define HVLAB_PHASEF_LOG_ALL_NPF                2U
#define HVLAB_PHASEF_MIN_WINDOW_US              10U
#define HVLAB_PHASEF_MAX_WINDOW_US              1000000U
#define HVLAB_PHASEF_MIN_REPEAT_THRESHOLD       2U
#define HVLAB_PHASEF_MAX_REPEAT_THRESHOLD       1000000U
#define HVLAB_PHASEF_MIN_RATE_THRESHOLD         2U
#define HVLAB_PHASEF_MAX_RATE_THRESHOLD         1000000U
#define HVLAB_PHASEF_HEALTH_HEALTHY              0U
#define HVLAB_PHASEF_HEALTH_DEGRADED             1U
#define HVLAB_PHASEF_HEALTH_UNHEALTHY            2U
#define HVLAB_PHASEF_EVENT_NPF_ACCESS            1U
#define HVLAB_PHASEF_EVENT_REPEAT_ANOMALY        2U
#define HVLAB_PHASEF_EVENT_RATE_ANOMALY          3U
#define HVLAB_PHASEF_EVENT_PERMISSION_ANOMALY    4U
#define HVLAB_PHASEF_EVENT_SYNCHRONIZATION       5U
#define HVLAB_PHASEF_EVENT_TEARDOWN              6U
#define HVLAB_PHASEF_VALIDATE_PERMISSIONS        0x00000001U
#define HVLAB_PHASEF_VALIDATE_POOL_BALANCED      0x00000002U
#define HVLAB_PHASEF_VALIDATE_NO_NPF_FAILURES    0x00000004U
#define HVLAB_PHASEF_VALIDATE_SYNCHRONIZED       0x00000008U
#define HVLAB_PHASEF_VALIDATE_CONFIG             0x00000010U
#define HVLAB_PHASEF_VALIDATE_TEARDOWN           0x00000020U
#define HVLAB_PHASEF_VALIDATE_REQUIRED           0x0000003FU

#pragma pack(push, 1)
typedef struct _HVLAB_PHASEF_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT64 ConfigGeneration;
    UINT32 Profile;
    UINT32 LogLevel;
    UINT32 AnomalyWindowUs;
    UINT32 RepeatThreshold;
    UINT32 RateThreshold;
    UINT32 MaxEvents;
    UINT64 Reserved[2];
} HVLAB_PHASEF_REQUEST, *PHVLAB_PHASEF_REQUEST;

typedef struct _HVLAB_PHASEF_EVENT {
    UINT32 Version;
    UINT32 Size;
    UINT64 Sequence;
    UINT64 Tsc;
    UINT64 Gpa;
    UINT64 ErrorCode;
    UINT64 ConfigGeneration;
    UINT32 CpuIndex;
    UINT32 Type;
    UINT32 Action;
    UINT32 Flags;
} HVLAB_PHASEF_EVENT, *PHVLAB_PHASEF_EVENT;

typedef struct _HVLAB_PHASEF_REPORT {
    UINT32 Version;
    UINT32 Size;
    INT32  Status;
    UINT32 Flags;
    UINT64 ConfigGeneration;
    UINT32 Profile;
    UINT32 LogLevel;
    UINT32 AnomalyWindowUs;
    UINT32 RepeatThreshold;
    UINT32 RateThreshold;
    UINT32 HealthState;
    UINT32 ActiveVcpuCount;
    UINT32 ValidationMask;
    UINT64 NptPermissionChecks;
    UINT64 NptPermissionFailures;
    UINT64 NptTableValidationRuns;
    UINT64 NpfReadCount;
    UINT64 NpfWriteCount;
    UINT64 NpfExecuteCount;
    UINT64 SequentialAccessCount;
    UINT64 RepeatedAccessCount;
    UINT64 RateAnomalyCount;
    UINT64 PermissionAnomalyCount;
    UINT64 TotalAnomalyCount;
    UINT64 StructuredEventsWritten;
    UINT64 StructuredEventsDropped;
    UINT64 ConfigSwitchCount;
    UINT64 BarrierGeneration;
    UINT64 BarrierAckMask;
    UINT64 BarrierFailureCount;
    UINT64 HealthQueryCount;
    UINT64 TeardownAttemptCount;
    UINT64 TeardownSuccessCount;
    UINT64 TeardownFailureCount;
    UINT64 LastHeartbeatTsc;
    UINT64 LastEventSequence;
    UINT64 Reserved[2];
} HVLAB_PHASEF_REPORT, *PHVLAB_PHASEF_REPORT;

typedef struct _HVLAB_PHASEF_LOG_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32  Status;
    UINT32 Count;
    HVLAB_PHASEF_EVENT Events[HVLAB_PHASEF_MAX_EVENTS];
    UINT64 NextSequence;
    UINT64 Reserved[13];
} HVLAB_PHASEF_LOG_RESULT, *PHVLAB_PHASEF_LOG_RESULT;
#pragma pack(pop)

C_ASSERT(sizeof(HVLAB_PHASEF_REQUEST) == HVLAB_PHASEF_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_EVENT) == HVLAB_PHASEF_EVENT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_REPORT) == HVLAB_PHASEF_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_LOG_RESULT) == HVLAB_PHASEF_LOG_RESULT_SIZE);

#ifndef HV_TACTICAL_INJECT_ANOMALY_ABI_DEFINED
#define HV_TACTICAL_INJECT_ANOMALY_ABI_DEFINED
#ifndef HV_TACTICAL_MAGIC
#define HV_TACTICAL_MAGIC                    0x54434154U  // 'TACT'
#endif
#ifndef HV_TACTICAL_VERSION
#define HV_TACTICAL_VERSION                  1U
#endif
#define HV_TACTICAL_ANOMALY_EPT_VIOLATION   0U
#define HV_TACTICAL_ANOMALY_MSR_ACCESS      1U
#define HV_TACTICAL_ANOMALY_CPUID_ENUM      2U
#define HV_TACTICAL_ANOMALY_TYPE_COUNT      3U
#define HV_TACTICAL_FSM_DORMANT              0U
#define HV_TACTICAL_FSM_WARMING              1U
#define HV_TACTICAL_FSM_ARMED                2U

#pragma pack(push, 1)
typedef struct _HV_TACTICAL_INJECT_ANOMALY {
    UINT32 Magic;
    UINT32 Version;
    UINT32 AnomalyType;
    UINT64 Value;
} HV_TACTICAL_INJECT_ANOMALY, *PHV_TACTICAL_INJECT_ANOMALY;

typedef struct _HV_TACTICAL_INJECT_ANOMALY_RESULT {
    UINT32 Magic;
    UINT32 Version;
    INT32  Status;
    UINT32 AnomalyType;
    UINT64 Value;
    UINT32 InitialState;
    UINT32 IntermediateState;
    UINT32 FinalState;
    UINT32 TransitionCount;
    UINT64 EptViolationCount;
    UINT64 MsrAccessCount;
    UINT64 CpuidEnumCount;
    UINT64 TotalAnomalyCount;
} HV_TACTICAL_INJECT_ANOMALY_RESULT, *PHV_TACTICAL_INJECT_ANOMALY_RESULT;

typedef struct _HV_TACTICAL_RESET_REQUEST {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Flags;
    UINT32 Reserved;
} HV_TACTICAL_RESET_REQUEST, *PHV_TACTICAL_RESET_REQUEST;

typedef struct _HV_TACTICAL_RESET_RESULT {
    UINT32 Magic;
    UINT32 Version;
    INT32  Status;
    UINT32 PreviousState;
    UINT32 FinalState;
    UINT32 TransitionCount;
    UINT64 EptViolationCount;
    UINT64 MsrAccessCount;
    UINT64 CpuidEnumCount;
    UINT64 TotalAnomalyCount;
} HV_TACTICAL_RESET_RESULT, *PHV_TACTICAL_RESET_RESULT;
#pragma pack(pop)
#endif

#define HVLAB_IDENTITY_PROFILE_VERSION       2U
#define HVLAB_IDENTITY_MAX_CPUID_RULES       16U
#define HVLAB_IDENTITY_MAX_MSR_RULES         8U
#define HVLAB_IDENTITY_CPUID_ANY_SUBLEAF     0xFFFFFFFFU
#define HVLAB_IDENTITY_RULE_ENABLED          0x00000001U
#define HVLAB_IDENTITY_MSR_TRANSFORM_READ    0x00000001U
#define HVLAB_IDENTITY_MSR_TRANSFORM_WRITE   0x00000002U
#define HVLAB_MSR_TRANSFORM_READ             0U
#define HVLAB_MSR_TRANSFORM_WRITE            1U

#ifndef HV_IDENTITY_STATUS_DEFINED
#define HV_IDENTITY_STATUS_DEFINED 1
typedef enum _HV_IDENTITY_STATUS {
    HV_IDENTITY_STATUS_UNKNOWN = 0,
    HV_IDENTITY_STATUS_NATIVE = 1,
    HV_IDENTITY_STATUS_EMULATED = 2
} HV_IDENTITY_STATUS;
#endif

#ifndef HVLAB_IDENTITY_PROFILE_DEFINED
#define HVLAB_IDENTITY_PROFILE_DEFINED 1

typedef struct _HVLAB_IDENTITY_CPUID_RULE {
    UINT32 Leaf;
    UINT32 Subleaf;
    UINT32 EaxMask;
    UINT32 EaxReplace;
    UINT32 EbxMask;
    UINT32 EbxReplace;
    UINT32 EcxMask;
    UINT32 EcxReplace;
    UINT32 EdxMask;
    UINT32 EdxReplace;
    UINT32 Flags;
    UINT32 Reserved;
} HVLAB_IDENTITY_CPUID_RULE, *PHVLAB_IDENTITY_CPUID_RULE;

typedef struct _HVLAB_IDENTITY_MSR_RULE {
    UINT32 Msr;
    UINT32 Flags;
    UINT64 ReadMask;
    UINT64 ReadReplace;
    UINT64 WriteMask;
    UINT64 WriteReplace;
} HVLAB_IDENTITY_MSR_RULE, *PHVLAB_IDENTITY_MSR_RULE;

typedef struct _HVLAB_IDENTITY_VALUE_RULE {
    UINT32 Flags;
    UINT32 Reserved;
    UINT64 NativeValue;
    UINT64 EmulatedValue;
} HVLAB_IDENTITY_VALUE_RULE, *PHVLAB_IDENTITY_VALUE_RULE;

typedef struct _HVLAB_IDENTITY_PROFILE {
    UINT32 Version;
    UINT32 Size;
    UINT64 Generation;
    UINT32 ProfileId;
    UINT32 CpuidRuleCount;
    UINT32 MsrRuleCount;
    UINT32 Reserved;
    HVLAB_IDENTITY_CPUID_RULE CpuidRules[HVLAB_IDENTITY_MAX_CPUID_RULES];
    HVLAB_IDENTITY_MSR_RULE MsrRules[HVLAB_IDENTITY_MAX_MSR_RULES];
    HVLAB_IDENTITY_VALUE_RULE SmbiosRule;
    HVLAB_IDENTITY_VALUE_RULE PciRule;
    HVLAB_IDENTITY_VALUE_RULE EdidRule;
} HVLAB_IDENTITY_PROFILE, *PHVLAB_IDENTITY_PROFILE;

typedef struct _HVLAB_IDENTITY_PROFILE_RESULT {
    UINT32 Version;
    INT32 Status;
    UINT64 ActiveGeneration;
    UINT32 ActiveProfileId;
    UINT32 CpuidRuleCount;
    UINT32 MsrRuleCount;
    UINT32 SmbiosRuleActive;
    UINT32 PciRuleActive;
    UINT32 EdidRuleActive;
    UINT32 Reserved;
} HVLAB_IDENTITY_PROFILE_RESULT, *PHVLAB_IDENTITY_PROFILE_RESULT;

typedef struct _HVLAB_MSR_TRANSFORM_REQUEST {
    UINT32 Version;
    UINT32 Operation;
    UINT32 Msr;
    UINT32 Applied;
    UINT64 OriginalValue;
    UINT64 TransformedValue;
    UINT64 ProfileGeneration;
} HVLAB_MSR_TRANSFORM_REQUEST, *PHVLAB_MSR_TRANSFORM_REQUEST;

#define HVLAB_MSR_BATCH_VERSION 1U
#define HVLAB_MSR_BATCH_MAX     64U

typedef struct _HVLAB_MSR_BATCH_ITEM {
    UINT32 Operation;
    UINT32 Msr;
    UINT64 OriginalValue;
} HVLAB_MSR_BATCH_ITEM, *PHVLAB_MSR_BATCH_ITEM;

typedef struct _HVLAB_MSR_BATCH_REQUEST {
    UINT32 Version;
    UINT32 Count;
    HVLAB_MSR_BATCH_ITEM Requests[HVLAB_MSR_BATCH_MAX];
} HVLAB_MSR_BATCH_REQUEST, *PHVLAB_MSR_BATCH_REQUEST;

typedef struct _HVLAB_MSR_BATCH_RESULT {
    UINT32 Version;
    UINT32 Count;
    HVLAB_MSR_TRANSFORM_REQUEST Results[HVLAB_MSR_BATCH_MAX];
} HVLAB_MSR_BATCH_RESULT, *PHVLAB_MSR_BATCH_RESULT;

#define HVLAB_MSR_BATCH_REQUEST_SIZE 1032U
#define HVLAB_MSR_BATCH_RESULT_SIZE  2568U
C_ASSERT(sizeof(HVLAB_MSR_BATCH_REQUEST) == HVLAB_MSR_BATCH_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_MSR_BATCH_RESULT) == HVLAB_MSR_BATCH_RESULT_SIZE);

#ifndef HVLAB_MSR_TSC_ABI_DEFINED
#define HVLAB_MSR_TSC_ABI_DEFINED 1
#define HVLAB_MSR_TSC_VERSION                 1U
#define HVLAB_MSR_TSC_MAX_SAMPLES             256U
#define HVLAB_MSR_TSC_OPERATION_QUERY         0U
#define HVLAB_MSR_TSC_OPERATION_SET_OFFSET    1U
#define HVLAB_MSR_TSC_OPERATION_RESET_COUNTERS 2U
#define HVLAB_MSR_TSC_FLAG_OFFSET_VALID       0x00000001U
#define HVLAB_MSR_TSC_INTERCEPT_TSC           0x00000001U
#define HVLAB_MSR_TSC_INTERCEPT_APIC_BASE     0x00000002U
#define HVLAB_MSR_TSC_INTERCEPT_EFER          0x00000004U
#define HVLAB_MSR_TSC_VALIDATE_ONLY_REQUIRED  0x00000008U
#define HVLAB_MSR_TSC_VALIDATE_VMCB_OFFSET    0x00000010U
#define HVLAB_MSR_TSC_REQUIRED_INTERCEPTS \
    (HVLAB_MSR_TSC_INTERCEPT_TSC | HVLAB_MSR_TSC_INTERCEPT_APIC_BASE | \
     HVLAB_MSR_TSC_INTERCEPT_EFER)

typedef struct _HVLAB_MSR_TSC_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    INT64 TscOffset;
    UINT64 Reserved;
} HVLAB_MSR_TSC_REQUEST, *PHVLAB_MSR_TSC_REQUEST;

typedef struct _HVLAB_MSR_TSC_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 Flags;
    UINT32 ActiveCpuCount;
    UINT32 InterceptMask;
    UINT32 ValidationMask;
    UINT32 SampleCount;
    UINT32 SampleCapacity;
    UINT32 Reserved0;
    UINT64 Generation;
    INT64 TscOffset;
    INT64 LastVmcbTscOffset;
    UINT64 ShadowEfer;
    UINT64 ShadowApicBase;
    UINT64 MsrReadCount;
    UINT64 MsrWriteCount;
    UINT64 TscWriteCount;
    UINT64 VcpuPrepareCount;
    UINT64 VmcbProgramCycles[HVLAB_MSR_TSC_MAX_SAMPLES];
} HVLAB_MSR_TSC_RESULT, *PHVLAB_MSR_TSC_RESULT;

#define HVLAB_MSR_TSC_REQUEST_SIZE 32U
#define HVLAB_MSR_TSC_RESULT_SIZE  2160U
C_ASSERT(sizeof(HVLAB_MSR_TSC_REQUEST) == HVLAB_MSR_TSC_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_MSR_TSC_RESULT) == HVLAB_MSR_TSC_RESULT_SIZE);
#endif

#ifndef HVLAB_IDENTITY_VALUE_RESULTS_DEFINED
#define HVLAB_IDENTITY_VALUE_RESULTS_DEFINED 1
#define HVLAB_IDENTITY_VALUE_RESULT_FIELDS \
    UINT64 NativeValue;                     \
    UINT64 Value;                           \
    UINT64 ProfileGeneration;               \
    HV_IDENTITY_STATUS Status;              \
    UINT32 Reserved

typedef struct _HVLAB_SMBIOS_RESULT {
    HVLAB_IDENTITY_VALUE_RESULT_FIELDS;
} HVLAB_SMBIOS_RESULT, *PHVLAB_SMBIOS_RESULT;

typedef struct _HVLAB_PCI_RESULT {
    HVLAB_IDENTITY_VALUE_RESULT_FIELDS;
} HVLAB_PCI_RESULT, *PHVLAB_PCI_RESULT;

typedef struct _HVLAB_EDID_RESULT {
    HVLAB_IDENTITY_VALUE_RESULT_FIELDS;
} HVLAB_EDID_RESULT, *PHVLAB_EDID_RESULT;

#undef HVLAB_IDENTITY_VALUE_RESULT_FIELDS
#endif

// R3: PCI config-space direct access request (CF8/CFC).
typedef struct _HVLAB_PCI_CFG_REQUEST {
    UINT32 Bus;
    UINT32 Device;
    UINT32 Function;
    UINT32 Offset;
    UINT32 Width;          // 1, 2 or 4
    UINT32 WriteValue;     // valid if Write == TRUE
    BOOLEAN Write;
    UINT8  Reserved[7];
} HVLAB_PCI_CFG_REQUEST, *PHVLAB_PCI_CFG_REQUEST;

typedef struct _HVLAB_PCI_CFG_RESULT {
    UINT32 Value;
    UINT32 Status;         // 0 = success, 1 = invalid parameter, 2 = hardware error
} HVLAB_PCI_CFG_RESULT, *PHVLAB_PCI_CFG_RESULT;

// R3: diagnostic status do PCI spoof (returned by HVLAB_IOCTL_PCI_SPOOF_STATUS).
typedef struct _HVLAB_PCI_SPOOF_STATUS {
    UINT32 Version;
    UINT32 Size;
    UINT32 Enabled;
    UINT8  TargetBus;
    UINT8  TargetDevice;
    UINT8  TargetFunction;
    UINT8  Reserved0;
    UINT16 RealVendorId;
    UINT16 RealDeviceId;
    UINT16 SpoofVendorId;
    UINT16 SpoofDeviceId;
    UINT16 ProfileVendorId;
    UINT16 ProfileDeviceId;
    UINT32 ScanResult;
    UINT64 InterceptCount;
    UINT64 SpoofReadCount;
    UINT64 SpoofWriteCount;
    UINT64 SyncCount;
    UINT64 InitCount;
    UINT32 ConfigSpaceValid;
    UINT32 ProfileEra;
    UINT64 EcamBase;
    UINT64 EcamGpa;
    UINT32 EcamShadowActive;
    UINT32 Reserved1;
} HVLAB_PCI_SPOOF_STATUS, *PHVLAB_PCI_SPOOF_STATUS;

// R3: ECAM shadow read request/result.
typedef struct _HVLAB_PCI_ECAM_READ_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Offset;
    UINT32 Reserved;
} HVLAB_PCI_ECAM_READ_REQUEST, *PHVLAB_PCI_ECAM_READ_REQUEST;

typedef struct _HVLAB_PCI_ECAM_READ_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32  Status;
    UINT32 Value;
    UINT64 EcamBase;
    UINT64 EcamGpa;
    UINT32 Valid;
    UINT32 Reserved;
} HVLAB_PCI_ECAM_READ_RESULT, *PHVLAB_PCI_ECAM_READ_RESULT;

// R3: load a different HIC hardware era profile (DORMANT state only).
typedef struct _HVLAB_LOAD_HIC_PROFILE_REQUEST {
    UINT32 Version;
    UINT32 Era;          // HIC_HARDWARE_ERA (0-5)
    UINT32 Reserved0;
    UINT32 Reserved1;
} HVLAB_LOAD_HIC_PROFILE_REQUEST, *PHVLAB_LOAD_HIC_PROFILE_REQUEST;

typedef struct _HVLAB_LOAD_HIC_PROFILE_RESULT {
    UINT32 Version;
    INT32  Status;
    UINT32 ActiveEra;
    UINT32 Reserved;
} HVLAB_LOAD_HIC_PROFILE_RESULT, *PHVLAB_LOAD_HIC_PROFILE_RESULT;

#define HVLAB_MAC_STATUS_VERSION 1U

typedef struct _HVLAB_MAC_STATUS {
    UINT32 Size;
    UINT32 Version;
    UINT32 Status;
    UCHAR  MacAddress[6];
    UINT16 Era;
} HVLAB_MAC_STATUS, *PHVLAB_MAC_STATUS;

C_ASSERT(sizeof(HVLAB_MAC_STATUS) == 20);

#define HVLAB_DISK_SPOOF_STATUS_VERSION 1U
#define HVLAB_MAX_DISK_SERIAL_LEN       32U

typedef struct _HVLAB_DISK_SPOOF_STATUS {
    UINT32 Size;              // sizeof(HVLAB_DISK_SPOOF_STATUS)
    UINT32 Version;           // HVLAB_DISK_SPOOF_STATUS_VERSION
    UINT32 Status;            // 0=disabled/no-profile, 1=active
    CHAR   DiskSerial[HVLAB_MAX_DISK_SERIAL_LEN]; // active HIC disk serial
    UINT32 Era;               // HIC_HARDWARE_ERA (0-5)
} HVLAB_DISK_SPOOF_STATUS, *PHVLAB_DISK_SPOOF_STATUS;

C_ASSERT(sizeof(HVLAB_DISK_SPOOF_STATUS) == 48);

#endif

#define HVLAB_CONFIG_PROFILE_VERSION 1U
#define HVLAB_CONFIG_MAX_MSR_RULES   8U
#define HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH 0U
#define HVLAB_CONFIG_MODE_STRICT_NATIVE      1U
#define HVLAB_CONFIG_MODE_EMULATED_STRICT    2U
#define HVLAB_CONFIG_MODE_EMULATED_ACTIVE    3U
#define HVLAB_PROFILE_MSR_READ_NATIVE        1U
#define HVLAB_PROFILE_MSR_WRITE_REJECT       0U

#define HVLAB_CONFIG_MAX_CPUID_RULES         16U
#define HVLAB_CPUID_ANY_SUBLEAF              0xFFFFFFFFU

typedef struct _HVLAB_CPUID_RULE {
    UINT32 Leaf;
    UINT32 Subleaf;
    UINT32 EaxClear, EaxSet;
    UINT32 EbxClear, EbxSet;
    UINT32 EcxClear, EcxSet;
    UINT32 EdxClear, EdxSet;
    UINT32 Enabled;
    UINT32 Reserved;
} HVLAB_CPUID_RULE, *PHVLAB_CPUID_RULE;

typedef struct _HVLAB_MSR_RULE {
    UINT32 Msr;
    UINT32 ReadAction;
    UINT32 WriteAction;
    UINT32 Reserved;
} HVLAB_MSR_RULE, *PHVLAB_MSR_RULE;

typedef struct _HVLAB_CONFIG_PROFILE {
    UINT32 Version;
    UINT32 Size;
    UINT64 Generation;
    UINT32 Mode;
    UINT32 MsrRuleCount;
    UINT32 CpuidRuleCount;
    UINT32 Flags;
    UINT32 Reserved;
    HVLAB_MSR_RULE  MsrRules[HVLAB_CONFIG_MAX_MSR_RULES];
    HVLAB_CPUID_RULE CpuidRules[HVLAB_CONFIG_MAX_CPUID_RULES];
} HVLAB_CONFIG_PROFILE, *PHVLAB_CONFIG_PROFILE;

typedef struct _HVLAB_CONFIG_RESULT {
    UINT32 Version;
    INT32 Status;
    UINT64 ActiveGeneration;
    UINT32 ActiveMode;
    UINT32 ActiveMsrRuleCount;
} HVLAB_CONFIG_RESULT, *PHVLAB_CONFIG_RESULT;

#define HVLAB_STATE_VERSION                       1U
#define HVLAB_STATE_OPERATION_SAVE                0U
#define HVLAB_STATE_OPERATION_LOAD                1U
#define HVLAB_STATE_OPERATION_VERIFY              2U
#define HVLAB_STATE_HEADER_SIZE                   64U
#define HVLAB_STATE_REQUEST_SIZE                  64U
#define HVLAB_STATE_PROFILE_SIZE                  6400U
#define HVLAB_STATE_RESULT_SIZE                   128U
#define HVLAB_STATE_FILE_SIZE                     6464U
#define HVLAB_STATE_SHA256_SIZE                   32U
#define HVLAB_STATE_VALIDATE_HEADER               0x00000001U
#define HVLAB_STATE_VALIDATE_VERSION              0x00000002U
#define HVLAB_STATE_VALIDATE_SIZE                 0x00000004U
#define HVLAB_STATE_VALIDATE_SHA256               0x00000008U
#define HVLAB_STATE_VALIDATE_PROFILE              0x00000010U
#define HVLAB_STATE_VALIDATE_REQUIRED             0x0000001FU
#define HVLAB_STATE_FLAG_FILE_PRESENT             0x00000001U
#define HVLAB_STATE_FLAG_PROFILE_APPLIED          0x00000002U
#define HVLAB_STATE_FLAG_BOOT_RECOVERED           0x00000004U
#define HVLAB_STATE_PROFILE_FLAG_TPM_HISTORY       0x00000001U
#define HVLAB_STATE_FILE_NAME                     L"HvCore_v2.state"

#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_STATE_HEADER {
    UINT32 Version;
    UINT32 Size;
    UINT64 Timestamp;
    UINT8 SHA256[HVLAB_STATE_SHA256_SIZE];
    UINT32 ProfileSize;
    UINT32 Flags;
    UINT64 Reserved;
} HVLAB_STATE_HEADER, *PHVLAB_STATE_HEADER;

typedef __declspec(align(64)) struct _HVLAB_STATE_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT64 Reserved[6];
} HVLAB_STATE_REQUEST, *PHVLAB_STATE_REQUEST;

typedef __declspec(align(64)) struct _HVLAB_STATE_PROFILE {
    UINT32 Version;
    UINT32 Size;
    UINT64 Generation;
    HVLAB_IDENTITY_PROFILE Identity;
    HVLAB_CONFIG_PROFILE Configuration;
    HVLAB_TPM_TELEMETRY Tpm;
    HVLAB_PHASEF_REQUEST NptConfiguration;
    HVLAB_NPT_RESULT Npt;
    INT64 TscOffset;
    UINT64 TscGeneration;
    UINT32 TscFlags;
    UINT32 Flags;
    UINT64 Reserved;
} HVLAB_STATE_PROFILE, *PHVLAB_STATE_PROFILE;

typedef __declspec(align(64)) struct _HVLAB_STATE_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 Operation;
    UINT32 ValidationMask;
    UINT32 Flags;
    UINT64 Timestamp;
    UINT64 FileSize;
    UINT64 SaveCount;
    UINT64 LoadCount;
    UINT64 VerifyCount;
    UINT8 SHA256[HVLAB_STATE_SHA256_SIZE];
    UINT64 Reserved[4];
} HVLAB_STATE_RESULT, *PHVLAB_STATE_RESULT;
#pragma pack(pop)
#pragma warning(pop)

C_ASSERT(sizeof(HVLAB_STATE_HEADER) == HVLAB_STATE_HEADER_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_REQUEST) == HVLAB_STATE_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_PROFILE) == HVLAB_STATE_PROFILE_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_RESULT) == HVLAB_STATE_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_HEADER) + sizeof(HVLAB_STATE_PROFILE) ==
         HVLAB_STATE_FILE_SIZE);
C_ASSERT(__alignof(HVLAB_STATE_HEADER) == 64);
C_ASSERT(__alignof(HVLAB_STATE_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_STATE_PROFILE) == 64);
C_ASSERT(__alignof(HVLAB_STATE_RESULT) == 64);

#define HVLAB_SECURE_BOOT_VERSION                 1U
#define HVLAB_SECURE_BOOT_REQUEST_SIZE            64U
#define HVLAB_SECURE_BOOT_STATUS_SIZE             320U
#define HVLAB_FIRMWARE_PCR_STATE_SIZE             2624U
#define HVLAB_SECURE_BOOT_VARIABLE_COUNT          6U
#define HVLAB_FIRMWARE_PCR_COUNT                  8U
#define HVLAB_SECURE_BOOT_OPERATION_STATUS        0U
#define HVLAB_SECURE_BOOT_OPERATION_VERIFY        1U
#define HVLAB_SECURE_BOOT_OPERATION_PCR_QUERY     2U
#define HVLAB_SECURE_BOOT_FLAG_INITIALIZED        0x00000001U
#define HVLAB_SECURE_BOOT_FLAG_UEFI_AVAILABLE     0x00000002U
#define HVLAB_SECURE_BOOT_FLAG_ENABLED            0x00000004U
#define HVLAB_SECURE_BOOT_FLAG_SETUP_MODE         0x00000008U
#define HVLAB_SECURE_BOOT_FLAG_CHAIN_VALID        0x00000010U
#define HVLAB_SECURE_BOOT_FLAG_ACCESS_LOGGED      0x00000020U
#define HVLAB_SECURE_BOOT_VALIDATE_ABI             0x00000001U
#define HVLAB_SECURE_BOOT_VALIDATE_SECURE_BOOT     0x00000002U
#define HVLAB_SECURE_BOOT_VALIDATE_SETUP_MODE      0x00000004U
#define HVLAB_SECURE_BOOT_VALIDATE_PK              0x00000008U
#define HVLAB_SECURE_BOOT_VALIDATE_KEK             0x00000010U
#define HVLAB_SECURE_BOOT_VALIDATE_DB              0x00000020U
#define HVLAB_SECURE_BOOT_VALIDATE_DBX             0x00000040U
#define HVLAB_SECURE_BOOT_VALIDATE_CHAIN           0x00000080U
#define HVLAB_SECURE_BOOT_VALIDATE_ACCESS_LOG      0x00000100U
#define HVLAB_SECURE_BOOT_VALIDATE_REQUIRED        0x000001FFU
#define HVLAB_SECURE_BOOT_VARIABLE_SECURE_BOOT     (1U << 0)
#define HVLAB_SECURE_BOOT_VARIABLE_SETUP_MODE      (1U << 1)
#define HVLAB_SECURE_BOOT_VARIABLE_PK              (1U << 2)
#define HVLAB_SECURE_BOOT_VARIABLE_KEK             (1U << 3)
#define HVLAB_SECURE_BOOT_VARIABLE_DB              (1U << 4)
#define HVLAB_SECURE_BOOT_VARIABLE_DBX             (1U << 5)
#define HVLAB_FIRMWARE_PCR_FLAG_INITIALIZED        0x00000001U
#define HVLAB_FIRMWARE_PCR_FLAG_VALUES_PRESENT     0x00000002U
#define HVLAB_FIRMWARE_PCR_FLAG_EXTEND_LOG_PRESENT 0x00000004U
#define HVLAB_FIRMWARE_PCR_FLAG_PERSISTED          0x00000008U
#define HVLAB_FIRMWARE_PCR_FLAG_CHAIN_VALID        0x00000010U
#define HVLAB_FIRMWARE_PCR_VALIDATE_ABI             0x00000001U
#define HVLAB_FIRMWARE_PCR_VALIDATE_PCR_0_7         0x00000002U
#define HVLAB_FIRMWARE_PCR_VALIDATE_EXTEND_LOG      0x00000004U
#define HVLAB_FIRMWARE_PCR_VALIDATE_INDICES         0x00000008U
#define HVLAB_FIRMWARE_PCR_VALIDATE_CHAIN           0x00000010U
#define HVLAB_FIRMWARE_PCR_VALIDATE_REQUIRED        0x0000001FU

#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HVLAB_SECURE_BOOT_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Operation;
    UINT32 Flags;
    UINT64 Reserved[6];
} HVLAB_SECURE_BOOT_REQUEST, *PHVLAB_SECURE_BOOT_REQUEST;

typedef __declspec(align(64)) struct _HVLAB_SECURE_BOOT_STATUS {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 Flags;
    UINT32 ValidationMask;
    UINT32 VariableAccessMask;
    UINT8 SecureBootEnabled;
    UINT8 SetupMode;
    UINT8 ReservedState[6];
    UINT32 VariableSizes[HVLAB_SECURE_BOOT_VARIABLE_COUNT];
    UINT32 VariableAttributes[HVLAB_SECURE_BOOT_VARIABLE_COUNT];
    UINT64 VariableReadCount;
    UINT64 ValidationCount;
    UINT64 LastTimestamp;
    UINT64 ValidationLatencyP50Cycles;
    UINT64 ValidationLatencyP99Cycles;
    UINT64 TscFrequencyHz;
    UINT8 PKHash[HVLAB_STATE_SHA256_SIZE];
    UINT8 KEKHash[HVLAB_STATE_SHA256_SIZE];
    UINT8 dbHash[HVLAB_STATE_SHA256_SIZE];
    UINT8 dbxHash[HVLAB_STATE_SHA256_SIZE];
    UINT64 Reserved[8];
} HVLAB_SECURE_BOOT_STATUS, *PHVLAB_SECURE_BOOT_STATUS;

typedef __declspec(align(64)) struct _HVLAB_FIRMWARE_PCR_STATE {
    UINT32 Version;
    UINT32 Size;
    INT32 Status;
    UINT32 Flags;
    UINT32 ValidationMask;
    UINT32 PcrValidMask;
    UINT32 ExtendCount;
    UINT32 Reserved0;
    UINT64 Generation;
    UINT64 TransitionCount;
    UINT64 LastTimestamp;
    UINT64 ReservedHeader;
    HVLAB_TPM_PCR_VALUE PCRValues[HVLAB_FIRMWARE_PCR_COUNT];
    HVLAB_TPM_EXTEND_LOG_ENTRY ExtendLog[HVLAB_TPM_EXTEND_LOG_COUNT];
} HVLAB_FIRMWARE_PCR_STATE, *PHVLAB_FIRMWARE_PCR_STATE;
#pragma pack(pop)
#pragma warning(pop)

C_ASSERT(sizeof(HVLAB_SECURE_BOOT_REQUEST) == HVLAB_SECURE_BOOT_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_STATUS) == HVLAB_SECURE_BOOT_STATUS_SIZE);
C_ASSERT(sizeof(HVLAB_FIRMWARE_PCR_STATE) == HVLAB_FIRMWARE_PCR_STATE_SIZE);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_STATUS) == 64);
C_ASSERT(__alignof(HVLAB_FIRMWARE_PCR_STATE) == 64);
C_ASSERT((sizeof(HVLAB_SECURE_BOOT_REQUEST) & 63U) == 0U);
C_ASSERT((sizeof(HVLAB_SECURE_BOOT_STATUS) & 63U) == 0U);
C_ASSERT((sizeof(HVLAB_FIRMWARE_PCR_STATE) & 63U) == 0U);

#define HVLAB_PHASEC_TELEMETRY_VERSION  5
#define HVLAB_PHASEC_TIMING_VERSION     1U
#define HVLAB_PHASEC_TIMING_BUCKETS     16U
#define HVLAB_PHASEC_TIMING_STAGES      4U
#define HVLAB_PHASEC_EXIT_CAUSES        6U

typedef enum _HVLAB_TIMING_STAGE {
    HVLAB_TIMING_STAGE_EXIT_TO_DISPATCH = 0,
    HVLAB_TIMING_STAGE_DISPATCH = 1,
    HVLAB_TIMING_STAGE_DISPATCH_TO_REENTRY = 2,
    HVLAB_TIMING_STAGE_VMENTRY_TO_VMEXIT = 3
} HVLAB_TIMING_STAGE;

typedef enum _HVLAB_EXIT_CAUSE {
    HVLAB_EXIT_CAUSE_CPUID = 0,
    HVLAB_EXIT_CAUSE_MSR = 1,
    HVLAB_EXIT_CAUSE_NPF = 2,
    HVLAB_EXIT_CAUSE_VMMCALL = 3,
    HVLAB_EXIT_CAUSE_INTERRUPT = 4,
    HVLAB_EXIT_CAUSE_OTHER = 5
} HVLAB_EXIT_CAUSE;

// Phase C launch is intentionally a single-CPU, one-entry probe.  Empty
// requests from legacy clients fail before EFER.SVME/VM_HSAVE_PA are touched.
#define HVLAB_PHASEC_LAUNCH_VERSION     1U
#define HVLAB_PHASEC_MODE_PROBE_ONLY    1U
#define HVLAB_PHASEC_MODE_PERSISTENT    2U
#define HVLAB_PHASEC_MODE_RESIDENT      3U   // Fase R1: guest continuation real
#define HVLAB_PHASEC_ARM_TOKEN          0x43564D53U  // 'SMVC'
#define HVLAB_PHASEC_ARM_TOKEN_V2       0x5643534DU  // 'MSCV' v2

typedef enum _HVLAB_PHASEC_STAGE {
    HVLAB_PHASEC_STAGE_IDLE = 0,
    HVLAB_PHASEC_STAGE_ALLOCATED = 1,
    HVLAB_PHASEC_STAGE_ROOT_ENTER_BEGIN = 2,
    HVLAB_PHASEC_STAGE_HSAVE_INSTALLED = 3,
    HVLAB_PHASEC_STAGE_SVME_ENABLED = 4,
    HVLAB_PHASEC_STAGE_PRE_VMRUN = 5,
    HVLAB_PHASEC_STAGE_VMEXIT = 6,
    HVLAB_PHASEC_STAGE_RESTORE_BEGIN = 7,
    HVLAB_PHASEC_STAGE_RESTORE_DONE = 8,
    HVLAB_PHASEC_STAGE_COMPLETE = 9,
    HVLAB_PHASEC_STAGE_FAILED = 10,
    HVLAB_PHASEC_STAGE_RESIDENT = 11,   // Fase R1: CPU virtualizada e residente
    HVLAB_PHASEC_STAGE_EJECTED = 12,    // Fase R1: eject via DPC concluido
    HVLAB_PHASEC_STAGE_EJECTING = 13    // Fase R1: eject enfileirado (CAS guard)
} HVLAB_PHASEC_STAGE;

typedef struct _HVLAB_PHASEC_LAUNCH_REQUEST {
    UINT32 Version;
    UINT32 Mode;
    UINT32 TargetCpu;
    UINT32 ArmToken;
} HVLAB_PHASEC_LAUNCH_REQUEST, *PHVLAB_PHASEC_LAUNCH_REQUEST;

// LAUNCH v2 — multi-CPU persistent start/stop
typedef struct _HVLAB_PHASEC_LAUNCH_REQUEST_V2 {
    UINT32 Version;
    UINT32 Mode;              // HVLAB_PHASEC_MODE_PERSISTENT
    UINT64 TargetCpuBitmap;   // bitmask of target CPUs (bit 0 = CPU 0)
    UINT32 ArmToken;          // HVLAB_PHASEC_ARM_TOKEN_V2
    UINT32 WatchdogEjectSeconds; // resident: eject em N s (0 = default 45, clamp 10..3600; bugcheck = +30s)
} HVLAB_PHASEC_LAUNCH_REQUEST_V2, *PHVLAB_PHASEC_LAUNCH_REQUEST_V2;

typedef struct _HVLAB_PHASEC_LAUNCH_RESULT {
    UINT32 Version;
    UINT32 TargetCpu;
    UINT32 FinalStatus;
    UINT32 WorkerCode;
    UINT32 LaunchError;
    UINT32 Stage;
    UINT64 ExitCode;
    UINT64 ExitInfo1;
    UINT64 ExitInfo2;
    UINT64 GuestRip;
} HVLAB_PHASEC_LAUNCH_RESULT, *PHVLAB_PHASEC_LAUNCH_RESULT;

// LAUNCH v2 result — per-CPU results for multi-CPU persistent
#define HVLAB_PHASEC_MAX_CPUS 64

typedef struct _HVLAB_PHASEC_LAUNCH_RESULT_V2 {
    UINT32 Version;
    UINT32 TargetCpuCount;
    UINT64 TargetCpuBitmap;
    UINT32 FinalStatus;
    UINT32 Reserved;
    UINT64 WorkerCode[HVLAB_PHASEC_MAX_CPUS];
    UINT64 LaunchError[HVLAB_PHASEC_MAX_CPUS];
    UINT64 Stage[HVLAB_PHASEC_MAX_CPUS];
    UINT64 ExitCode[HVLAB_PHASEC_MAX_CPUS];
    UINT64 ExitInfo1[HVLAB_PHASEC_MAX_CPUS];
    UINT64 ExitInfo2[HVLAB_PHASEC_MAX_CPUS];
    UINT64 GuestRip[HVLAB_PHASEC_MAX_CPUS];
} HVLAB_PHASEC_LAUNCH_RESULT_V2, *PHVLAB_PHASEC_LAUNCH_RESULT_V2;

// ---------------------------------------------------------------------------
// R3 NPT write-watch (append-only ABI). Um GPA por vez, slots per-CPU no
// driver; ring circular de 64 escritores exposto via HVLAB_STATUS.Watch.
// ---------------------------------------------------------------------------
#define HVLAB_WATCH_RING_CAPACITY   64
#define HVLAB_WATCH_OPERATION_DISARM 0
#define HVLAB_WATCH_OPERATION_ARM    1
#define HVLAB_WATCH_OPERATION_QUERY  2
#define HVLAB_WATCH_FLAG_FREEZE_ON_HIT 0x1   // bugcheck HVR3 no 1o NPF do alvo

typedef struct _HVLAB_WATCH_REQUEST {
    UINT32 Version;
    UINT32 Operation;         // HVLAB_WATCH_OPERATION_*
    UINT32 Flags;             // HVLAB_WATCH_FLAG_*
    UINT32 Reserved;
    UINT64 Gpa;               // page-aligned alvo (arm)
} HVLAB_WATCH_REQUEST, *PHVLAB_WATCH_REQUEST;
C_ASSERT(sizeof(HVLAB_WATCH_REQUEST) == 24);

typedef struct _HVLAB_WATCH_RESULT {
    UINT32 Status;            // 0 = ok
    UINT32 Armed;
    UINT32 CpuSlotsArmed;
    UINT32 Reserved;
    UINT64 Gpa;
    UINT64 HitCount;
    UINT64 RearmCount;
    UINT64 RingTotal;
} HVLAB_WATCH_RESULT, *PHVLAB_WATCH_RESULT;
C_ASSERT(sizeof(HVLAB_WATCH_RESULT) == 48);

typedef struct _HVLAB_WATCH_ENTRY {
    UINT64 Gpa;
    UINT64 GuestRip;
    UINT64 GuestCr3;
    UINT64 ErrorCode;
    UINT64 Tsc;
    UINT32 CpuIndex;
    UINT32 Flags;             // bit0 = re-hit com re-arm pendente
} HVLAB_WATCH_ENTRY, *PHVLAB_WATCH_ENTRY;
C_ASSERT(sizeof(HVLAB_WATCH_ENTRY) == 48);

typedef struct _HVLAB_WATCH_SNAPSHOT {
    UINT64 ArmedGpa;          // 0 = desarmado
    UINT64 HitCount;
    UINT64 RearmCount;
    UINT64 RingTotal;
    UINT32 WriteIndex;        // proximo slot a sobrescrever
    UINT32 Overflow;
    UINT32 Reserved0;
    UINT32 Reserved1;
    HVLAB_WATCH_ENTRY Ring[HVLAB_WATCH_RING_CAPACITY];  // ordem bruta circular
} HVLAB_WATCH_SNAPSHOT, *PHVLAB_WATCH_SNAPSHOT;
C_ASSERT(sizeof(HVLAB_WATCH_SNAPSHOT) == 3120);

// Resolucao VA->GPA para o write-watch. Attach no processo alvo + walk
// manual das page tables via MmMapIoSpace (cr3 -> pml4 -> ... -> pt).
typedef struct _HVLAB_WATCH_RESOLVE_REQUEST {
    UINT32 Version;
    UINT32 ProcessId;         // 0 = processo atual
    UINT32 Reserved0;
    UINT32 Reserved1;
    UINT64 Va;
} HVLAB_WATCH_RESOLVE_REQUEST, *PHVLAB_WATCH_RESOLVE_REQUEST;
C_ASSERT(sizeof(HVLAB_WATCH_RESOLVE_REQUEST) == 24);

typedef struct _HVLAB_WATCH_RESOLVE_RESULT {
    UINT32 Status;            // 0 = ok (estrutura valida)
    UINT32 Translated;        // 1 = Va presente e traduzido
    UINT32 Reserved0;
    UINT32 Reserved1;
    UINT64 Va;
    UINT64 TargetGpa;         // 0 se nao traduzido
    UINT64 PteGpa;            // endereco fisico do PTE (0 em large page)
    UINT64 PteValue;          // conteudo atual do PTE (ou large-page entry)
    UINT64 DbgSelfRefJ;       // indice self-ref derivado em runtime
    UINT64 DbgPxeBase;        // PXE base usada no walk
    UINT64 DbgPxe;            // PML4E lido no walk
    UINT64 DbgPpe;            // PDPTE lida no walk
    UINT64 DbgPde;            // PDE lida no walk
    UINT64 DbgPte;            // PTE lido no walk
} HVLAB_WATCH_RESOLVE_RESULT, *PHVLAB_WATCH_RESOLVE_RESULT;
C_ASSERT(sizeof(HVLAB_WATCH_RESOLVE_RESULT) == 96);

typedef struct _HVLAB_STATUS {
    UINT32 Version;
    UINT32 DriverLoaded;
    UINT32 ActiveProcessorCount;
    UINT32 ProcessorCount;
    UINT32 VirtualizationVendor;
    UINT32 VirtualizationSupported;
    UINT32 NestedPagingSupported;
    UINT32 Backend;

    // Phase C telemetry (appended for backward compatibility)
    UINT32 TelemetryVersion;
    UINT64 VmEntryCount;
    UINT64 VmExitCount;
    UINT64 EjectCount;
    UINT64 HvStartLatencyCycles;
    UINT64 HvStopLatencyCycles;
    UINT64 VmExitLatencyMinCycles;
    UINT64 VmExitLatencyMaxCycles;
    UINT64 VmExitLatencySumCycles;
    UINT32 WorkerCode[7];
    UINT32 LaunchError[7];
    UINT64 TscFrequencyHz;

    // Multi-CPU persistent telemetry (v2)
    UINT64 PerCpuHvStartLatency[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuVmEntryCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuVmExitCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuVmExitMinCycles[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuVmExitMaxCycles[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuVmExitSumCycles[HVLAB_PHASEC_MAX_CPUS];

    // Sprint 1 restore/NPT telemetry (v2, appended for prefix compatibility)
    UINT64 PerCpuRestoreAttemptCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuRestoreSuccessCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuRestoreFailureCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuCr3MismatchCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuCr3RepairCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuNptAlignmentFailureCount[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuRestoreLatencyMinCycles[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuRestoreLatencyMaxCycles[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuRestoreLatencySumCycles[HVLAB_PHASEC_MAX_CPUS];

    // Sprint 2 raw timing profiles (v3, appended; native values only).
    UINT32 TimingVersion;
    UINT32 TimingBucketCount;
    UINT64 TimingBucketUpperBounds[HVLAB_PHASEC_TIMING_BUCKETS];
    UINT64 PerCpuTimingSampleCount[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingMinCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingMaxCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingSumCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingSumSquares[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingBucketCount[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES][HVLAB_PHASEC_TIMING_BUCKETS];

    // Sprint 3 interception efficiency profiles (v4, append-only).
    UINT64 PerCpuExitCauseCount[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencyMinCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencyMaxCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencySumCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];

    // Sprint 5A component profiles: dispatcher decision vs. handler cost.
    UINT64 PerCpuExitCauseDispatchMinCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchMaxCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchSumCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchSumSquares[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchBucketCount[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES][HVLAB_PHASEC_TIMING_BUCKETS];
    UINT64 PerCpuExitCauseHandlerMinCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerMaxCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerSumCycles[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerSumSquares[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerBucketCount[HVLAB_PHASEC_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES][HVLAB_PHASEC_TIMING_BUCKETS];

    // Sprint 4 control-plane profile (append-only; native values by default).
    UINT64 ConfigGeneration;
    UINT32 ConfigMode;
    UINT32 ConfigReserved;

    // Phase C tactical anomaly reporting telemetry (append-only).
    UINT32 TacticalVersion;
    UINT32 TacticalInitialState;
    UINT32 TacticalIntermediateState;
    UINT32 TacticalFsmState;
    UINT32 TacticalTransitionCount;
    UINT32 TacticalReserved;
    UINT64 TacticalEptViolationCount;
    UINT64 TacticalMsrAccessCount;
    UINT64 TacticalCpuidEnumCount;
    UINT64 TacticalTotalAnomalyCount;

    // R1 freeze-hunt debug (append-only): janela do ultimo VMEXIT por CPU.
    UINT64 PerCpuLastExitBeginTsc[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuLastExitEndTsc[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuLastExitCode[HVLAB_PHASEC_MAX_CPUS];
    UINT32 PerCpuExitInFlight[HVLAB_PHASEC_MAX_CPUS];
    UINT32 LastExitDebugReserved;
    UINT64 PerCpuLastGuestRip[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuLastGuestRflags[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuLastExitInfo2[HVLAB_PHASEC_MAX_CPUS];
    UINT64 PerCpuPfPendingEventCount[HVLAB_PHASEC_MAX_CPUS];

    // R3 NPT write-watch (append-only): ring de escritores da pagina armada.
    HVLAB_WATCH_SNAPSHOT Watch;

    // v0.14 SystemFirmwareTableInformation patch diagnostics
    UINT32 SmbiosFirmwareTablePatched;
    UINT64 SmbiosFirmwareTableObject;
    INT32  SmbiosFirmwareTablePatchStatus;
    INT32  SmbiosFirmwareTableScanStatus;
    UINT64 SmbiosFirmwareTableScanModuleBase;
    UINT32 SmbiosFirmwareTableScanModuleSize;
    UINT32 SmbiosFirmwareTableScanGuidMatches;
    UINT32 SmbiosFirmwareTableScanSignatureHits;
    UINT64 SmbiosFirmwareTableScanFirstCandidate;
    INT32  SmbiosFirmwareTableScanQueryStatus;
    UINT32 SmbiosFirmwareTableScanModuleCount;
    UINT8  SmbiosFirmwareTableScanFirstName[32];
    UINT8  SmbiosFirmwareTableScanFoundName[32];
    UINT64 SmbiosFirmwareTableScanRdataBase;
    UINT32 SmbiosFirmwareTableScanRdataSize;
    UINT32 SmbiosFirmwareTableScanGuidRdataOffset;
    UINT64 SmbiosFirmwareTableScanDataBase;
    UINT32 SmbiosFirmwareTableScanDataSize;
    UINT8  SmbiosFirmwareTableScanObjectSnapshot[64];
    UINT32 SmbiosFirmwareTableOriginalLength;
    UINT32 SmbiosFirmwareTableShadowLength;
    UINT32 SmbiosFirmwareTableBufferSize;
    // NtQuerySystemInformation hook diagnostics
    UINT32 SmbiosHookInstalled;
    UINT32 SmbiosHookCallCount;
    UINT64 SmbiosHookTarget;
    UINT8  SmbiosHookPrologue[16];
    // R1 freeze-hunt 3 (append-only): ExitInfo1 do ultimo exit por CPU,
    // capturado no entry do fast dispatch antes de qualquer handler.
    UINT64 PerCpuLastExitInfo1[HVLAB_PHASEC_MAX_CPUS];
} HVLAB_STATUS, *PHVLAB_STATUS;

#ifndef HVLAB_CPUID_RESULT_DEFINED
#define HVLAB_CPUID_RESULT_DEFINED 1
typedef struct _HVLAB_CPUID_RESULT {
    UINT32 Leaf;
    UINT32 Subleaf;
    UINT32 Eax;
    UINT32 Ebx;
    UINT32 Ecx;
    UINT32 Edx;
    HV_IDENTITY_STATUS Status;
    UINT32 Reserved;
} HVLAB_CPUID_RESULT, *PHVLAB_CPUID_RESULT;
#endif

#ifndef HVLAB_CPUID_BATCH_DEFINED
#define HVLAB_CPUID_BATCH_DEFINED 1
#define HVLAB_CPUID_BATCH_VERSION 1U
#define HVLAB_CPUID_BATCH_MAX     64U

typedef struct _HVLAB_CPUID_BATCH_ITEM {
    UINT32 Leaf;
    UINT32 Subleaf;
} HVLAB_CPUID_BATCH_ITEM, *PHVLAB_CPUID_BATCH_ITEM;

typedef struct _HVLAB_CPUID_BATCH_REQUEST {
    UINT32 Version;
    UINT32 Count;
    HVLAB_CPUID_BATCH_ITEM Requests[HVLAB_CPUID_BATCH_MAX];
} HVLAB_CPUID_BATCH_REQUEST, *PHVLAB_CPUID_BATCH_REQUEST;

typedef struct _HVLAB_CPUID_BATCH_RESULT {
    UINT32 Version;
    UINT32 Count;
    HVLAB_CPUID_RESULT Results[HVLAB_CPUID_BATCH_MAX];
} HVLAB_CPUID_BATCH_RESULT, *PHVLAB_CPUID_BATCH_RESULT;

#define HVLAB_CPUID_BATCH_REQUEST_SIZE 520U
#define HVLAB_CPUID_BATCH_RESULT_SIZE  2056U
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_REQUEST) == HVLAB_CPUID_BATCH_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_RESULT) == HVLAB_CPUID_BATCH_RESULT_SIZE);
#endif

#define HVLAB_VENDOR_UNKNOWN 0
#define HVLAB_VENDOR_INTEL   1
#define HVLAB_VENDOR_AMD     2

#define HVLAB_BACKEND_NONE   0
#define HVLAB_BACKEND_VMX    1
#define HVLAB_BACKEND_SVM    2

// Profile buffer retrieval for bounded T0-T3 profiling
#define HVLAB_PROFILE_BUFFER_VERSION 1U
#define HVLAB_PROFILE_MAX_CPUS 64
#define HVLAB_PROFILE_SAMPLE_LIMIT 256U

typedef struct _HVLAB_PROFILE_BUFFER_REQUEST {
    UINT32 Version;
    UINT32 CpuIndex;
    UINT32 Reserved[2];
} HVLAB_PROFILE_BUFFER_REQUEST, *PHVLAB_PROFILE_BUFFER_REQUEST;

typedef struct _HVLAB_PROFILE_SAMPLE {
    UINT64 T0;
    UINT64 T1;
    UINT64 T2;
    UINT64 T3;
} HVLAB_PROFILE_SAMPLE, *PHVLAB_PROFILE_SAMPLE;

typedef struct _HVLAB_PROFILE_BUFFER_RESULT {
    UINT32 Version;
    UINT32 CpuIndex;
    UINT32 PublishedCount;
    UINT32 Capacity;
    UINT32 Reserved;
    HVLAB_PROFILE_SAMPLE Samples[HVLAB_PROFILE_SAMPLE_LIMIT];
} HVLAB_PROFILE_BUFFER_RESULT, *PHVLAB_PROFILE_BUFFER_RESULT;
