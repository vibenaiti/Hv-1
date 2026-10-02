// ============================================================================
// hv_abi_shared_kernel.h — Kernel-mode ABI Definitions
// Sprint 28: Tactical Response Module
// Kernel-compatible version of hv_abi_shared.h (no user-mode headers)
// ============================================================================

#pragma once

// Use kernel types directly - no <windows.h> or <stdint.h> in kernel mode
// These are already defined in basetsd.h included by ntddk.h
// typedef unsigned char BOOLEAN;
// typedef unsigned long UINT32;
// typedef unsigned long long UINT64;
// typedef unsigned short UINT16;
// typedef signed char INT8;
// typedef signed short INT16;
// typedef signed long INT32;
// typedef signed long long INT64;
// typedef char CHAR;
// typedef unsigned char UCHAR;
// typedef unsigned char UINT8;

#define TRUE 1
#define FALSE 0

#pragma pack(push, 1)

// ---------------------------------------------------------------------------
// Magic/Version
// ---------------------------------------------------------------------------
#define HV_TACTICAL_MAGIC       0x54434154  // 'TACT'
#define HV_TACTICAL_VERSION     1

// ---------------------------------------------------------------------------
// Environmental Scanner — Configuração e Estado
// ---------------------------------------------------------------------------
#define HV_SCANNER_MAX_METRICS      16
#define HV_SCANNER_DEFAULT_INTERVAL_MS  100

// Métricas monitoradas pelo scanner (bitmask)
#define HV_SCAN_METRIC_IDT_IVT          (1ULL << 0)
#define HV_SCAN_METRIC_CACHE_MISS       (1ULL << 1)
#define HV_SCAN_METRIC_SYSTEM_TABLES    (1ULL << 2)
#define HV_SCAN_METRIC_DMA_ACTIVITY     (1ULL << 3)
#define HV_SCAN_METRIC_TIMERS           (1ULL << 4)
#define HV_SCAN_METRIC_INTERRUPT_RATE   (1ULL << 5)
#define HV_SCAN_METRIC_MSR_ACCESS       (1ULL << 6)
#define HV_SCAN_METRIC_CPUID_ENUM       (1ULL << 7)
#define HV_SCAN_METRIC_EPT_VIOLATIONS   (1ULL << 8)
#define HV_SCAN_METRIC_CACHE_TIMING     (1ULL << 9)
#define HV_SCAN_METRIC_ALL              0xFFFFFFFFFFFFFFFFULL

#define HV_SCANNER_FLAG_ENABLE          0x1

typedef struct _HV_SCANNER_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT32 IntervalMs;
    UINT64 MetricsMask;
    UINT32 SampleWindowSize;
    UINT32 Reserved;
} HV_SCANNER_CONFIG, *PHV_SCANNER_CONFIG;

typedef struct _HV_SCANNER_SNAPSHOT {
    UINT64 Timestamp;
    UINT64 IdtChanges;
    UINT64 CacheMissRateL1;
    UINT64 CacheMissRateL2;
    UINT64 CacheMissRateL3;
    UINT64 SystemTableChanges;
    UINT64 DmaOperations;
    UINT64 TimerAnomalies;
    UINT64 InterruptRate;
    UINT64 MsrAccessCount;
    UINT64 CpuidEnumCount;
    UINT64 EptViolationCount;
    UINT64 CacheTimingAnomalies;
} HV_SCANNER_SNAPSHOT, *PHV_SCANNER_SNAPSHOT;

typedef struct _HV_SCANNER_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Active;
    UINT32 IntervalMs;
    UINT64 MetricsMask;
    UINT32 SampleWindowSize;
    UINT64 TotalScans;
    UINT64 DroppedScans;
    HV_SCANNER_CONFIG Config;
    HV_SCANNER_SNAPSHOT LastSnapshot;
    HV_SCANNER_SNAPSHOT History[HV_SCANNER_MAX_METRICS];
    UINT32 HistoryHead;
    UINT32 HistoryCount;
} HV_SCANNER_STATE, *PHV_SCANNER_STATE;

// ---------------------------------------------------------------------------
// Threat Fingerprint Database
// ---------------------------------------------------------------------------
#define HV_FINGERPRINT_MAX_PATTERNS   64
#define HV_FINGERPRINT_MAX_NAME       64
#define HV_FINGERPRINT_MAX_DESC       256

#define HV_FINGERPRINT_TYPE_MEMORY_SCAN     0
#define HV_FINGERPRINT_TYPE_SYSCALL_TIMING  1
#define HV_FINGERPRINT_TYPE_CACHE_PATTERN   2
#define HV_FINGERPRINT_TYPE_CPUID_ENUM      3
#define HV_FINGERPRINT_TYPE_MSR_ENUM        4
#define HV_FINGERPRINT_TYPE_EPT_VIOLATION   5
#define HV_FINGERPRINT_TYPE_DMA_ACTIVITY    6
#define HV_FINGERPRINT_TYPE_TIMER_ANOMALY   7
#define HV_FINGERPRINT_TYPE_INTERRUPT_STORM 8

// Aliases matching kernel HV_FP_TYPE_*
#define HV_FP_TYPE_MEMORY_SCAN_SEQ    HV_FINGERPRINT_TYPE_MEMORY_SCAN
#define HV_FP_TYPE_MEMORY_SCAN_RAND   HV_FINGERPRINT_TYPE_MEMORY_SCAN
#define HV_FP_TYPE_SYSCALL_TIMING     HV_FINGERPRINT_TYPE_SYSCALL_TIMING
#define HV_FP_TYPE_CPUID_ENUM         HV_FINGERPRINT_TYPE_CPUID_ENUM
#define HV_FP_TYPE_MSR_ENUM           HV_FINGERPRINT_TYPE_MSR_ENUM
#define HV_FP_TYPE_EPT_VIOL_PATTERN   HV_FINGERPRINT_TYPE_EPT_VIOLATION
#define HV_FP_TYPE_CACHE_TIMING       HV_FINGERPRINT_TYPE_CACHE_PATTERN
#define HV_FP_TYPE_CUSTOM             0xFF

// Aliases for CLI usage
#define HV_FINGERPRINT_TYPE_MSR_ACCESS     HV_FINGERPRINT_TYPE_MSR_ENUM
#define HV_FINGERPRINT_TYPE_CACHE_TIMING   HV_FINGERPRINT_TYPE_CACHE_PATTERN

#define HV_FP_ACTION_NONE             0
#define HV_FP_ACTION_WARMING          1
#define HV_FP_ACTION_ARMED            2
#define HV_FP_ACTION_ACTIVE           3
#define HV_FP_ACTION_LOCKDOWN         4
#define HV_FP_ACTION_DECOY_MEMORY     (1U << 8)
#define HV_FP_ACTION_DECOY_TIMING     (1U << 9)
#define HV_FP_ACTION_DECOY_NETWORK    (1U << 10)
#define HV_FP_ACTION_DECOY_CPU        (1U << 11)
#define HV_FP_ACTION_MUTATION         (1U << 12)
#define HV_FP_ACTION_IDENTITY_ROTATE  (1U << 13)

typedef struct _HV_THREAT_FINGERPRINT {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Type;
    UINT32 Enabled;
    CHAR   Name[HV_FINGERPRINT_MAX_NAME];
    CHAR   Description[HV_FINGERPRINT_MAX_DESC];
    UINT32 PatternSize;
    UINT8  Pattern[256];
    UINT32 MinConfidence;
    UINT32 MinOccurrences;
    UINT32 WindowMs;
    UINT32 RecommendedActions;
    UINT32 Severity;
} HV_THREAT_FINGERPRINT;

typedef struct _HV_FINGERPRINT_MATCH {
    UINT64 Timestamp;
    UINT32 FingerprintIndex;
    UINT32 Confidence;
    UINT32 Occurrences;
    UINT64 WindowStart;
    UINT64 WindowEnd;
    UINT32 TriggeredActions;
} HV_FINGERPRINT_MATCH;

typedef struct _HV_FINGERPRINT_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 PatternCount;
    HV_THREAT_FINGERPRINT Patterns[HV_FINGERPRINT_MAX_PATTERNS];
    UINT32 MatchCount;
    HV_FINGERPRINT_MATCH RecentMatches[32];
    UINT32 MatchesHead;
    UINT32 LastThreatConfidence;
    UINT32 MatchedCount;
} HV_FINGERPRINT_STATE, *PHV_FINGERPRINT_STATE;

// ---------------------------------------------------------------------------
// Defense Stages — Máquina de Estados Tática
// ---------------------------------------------------------------------------
#define HV_STAGE_DORMANT      0
#define HV_STAGE_WARMING      1
#define HV_STAGE_ARMED        2
#define HV_STAGE_ACTIVE       3
#define HV_STAGE_LOCKDOWN     4
#define HV_STAGE_RECOVERY     5
#define HV_STAGE_MAX          6

typedef struct _HV_STAGE_TRANSITION_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT32 WarmingThreshold;
    UINT32 ArmedThreshold;
    UINT32 ActiveThreshold;
    UINT32 LockdownThreshold;
    UINT32 RecoveryThreshold;
    UINT32 HysteresisPercent;
    UINT32 MinTimeWarmingMs;
    UINT32 MinTimeArmedMs;
    UINT32 MinTimeActiveMs;
    UINT32 MinTimeLockdownMs;
    UINT32 MinTimeRecoveryMs;
    UINT32 TargetArmedToActiveUs;
} HV_STAGE_TRANSITION_CONFIG;

typedef struct _HV_STAGE_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 CurrentStage;
    UINT32 PreviousStage;
    UINT64 StageEnterTime;
    UINT64 LastTransitionTime;
    UINT32 TransitionCount;
    BOOLEAN AutoTransitionEnabled;
    HV_STAGE_TRANSITION_CONFIG Config;
    UINT64 TimeInStageMs[6];
    UINT32 TransitionTrigger[6];
    UINT32 ThreatConfidenceHistory[16];
    UINT32 HistoryIndex;
    UINT32 LowThreatSustained;
} HV_STAGE_STATE, *PHV_STAGE_STATE;

typedef struct _HV_STAGE_TRANSITION {
    UINT32 Magic;
    UINT32 Version;
    UINT32 TargetStage;
    UINT32 TriggerReason;
    UINT32 Force;
    UINT32 Reserved;
} HV_STAGE_TRANSITION;

// ---------------------------------------------------------------------------
// Adaptive Decoy Deployment
// ---------------------------------------------------------------------------
#define HV_DECOY_CHANNEL_MEMORY     (1U << 0)
#define HV_DECOY_CHANNEL_TIMING     (1U << 1)
#define HV_DECOY_CHANNEL_NETWORK    (1U << 2)
#define HV_DECOY_CHANNEL_CPU        (1U << 3)
#define HV_DECOY_CHANNEL_PCI        (1U << 4)
#define HV_DECOY_CHANNEL_MSR        (1U << 5)
#define HV_DECOY_CHANNEL_EPT        (1U << 6)
#define HV_DECOY_CHANNEL_SMBIOS     (1U << 7)
#define HV_DECOY_CHANNEL_ALL        0xFF

#define HV_DECOY_MAX_ACTIVE         32

#define HV_MAX_ACTIVE_DECOYS        HV_DECOY_MAX_ACTIVE

#define HV_DECOY_TYPE_RANDOM        1
#define HV_DECOY_TYPE_PATTERN       2
#define HV_DECOY_TYPE_MIRROR        3
#define HV_DECOY_TYPE_TRAP          4
#define HV_DECOY_TYPE_DELAY         5
#define HV_DECOY_TYPE_NOISE         6
#define HV_DECOY_TYPE_SHADOW        7

typedef struct _HV_DECOY_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ChannelMask;
    UINT32 Intensity;
    UINT32 DurationMs;
    UINT32 GeographicSpread;
    UINT32 Reserved;
} HV_DECOY_CONFIG;

typedef struct _HV_DECOY_TEMPLATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Channel;
    UINT32 Intensity;
    UINT32 Pattern[4];
} HV_DECOY_TEMPLATE;

typedef struct _HV_ACTIVE_DECOY {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Id;
    UINT32 ChannelMask;
    UINT32 Intensity;
    UINT64 StartTime;
    UINT64 DurationMs;
    BOOLEAN Active;
} HV_ACTIVE_DECOY;

typedef struct _HV_DECOY_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ActiveCount;
    HV_ACTIVE_DECOY ActiveDecoys[HV_DECOY_MAX_ACTIVE];
    HV_DECOY_TEMPLATE Templates[8];
    UINT32 TemplateCount;
    UINT64 TotalDeployed;
    BOOLEAN Initialized;
} HV_DECOY_STATE, *PHV_DECOY_STATE;

// ---------------------------------------------------------------------------
// Fast-Path Command Queue
// ---------------------------------------------------------------------------
#define HV_FASTPATH_MAX_CMDS        256
#define HV_FASTPATH_CMD_MAGIC       0x4650434D  // 'FPCM'

#define HV_CMD_PRIORITY_EMERGENCY   0
#define HV_CMD_PRIORITY_TACTICAL    1
#define HV_CMD_PRIORITY_OPERATIONAL 2
#define HV_CMD_PRIORITY_DIAGNOSTIC  3

// Aliases for CLI
#define TACTICAL_CMD_EMERGENCY       0x00
#define TACTICAL_CMD_TACTICAL        0x01
#define TACTICAL_CMD_OPERATIONAL     0x02
#define TACTICAL_CMD_DIAGNOSTIC      0x03

#define HV_FASTPATH_ACTION_NONE             0
#define HV_FASTPATH_ACTION_MUTATE_NOW       1
#define HV_FASTPATH_ACTION_DEPLOY_DECOYS    2
#define HV_FASTPATH_ACTION_ROTATE_IDENTITY  3
#define HV_FASTPATH_ACTION_ENTER_LOCKDOWN   4
#define HV_FASTPATH_ACTION_EMERGENCY_EJECT  5
#define HV_FASTPATH_ACTION_CUSTOM           0xFF

#define HV_SCANNER_FLAG_ENABLE          0x1

typedef struct _HV_FASTPATH_CMD {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Priority;
    UINT32 Action;
    UINT64 Timestamp;
    UINT32 SequenceNumber;
    UINT32 PayloadSize;
    UINT8  Payload[256];
    UINT32 Reserved;
} HV_FASTPATH_CMD;

typedef struct _HV_FASTPATH_STATS {
    UINT32 Magic;
    UINT32 Version;
    UINT64 TotalCommands;
    UINT64 EmergencyCommands;
    UINT64 TacticalCommands;
    UINT64 OperationalCommands;
    UINT64 DiagnosticCommands;
    UINT64 DroppedCommands;
    UINT64 AvgLatencyUs[4];
    UINT64 MaxLatencyUs[4];
    UINT32 QueueDepth;
    UINT32 QueuePeak;
} HV_FASTPATH_STATS, *PHV_FASTPATH_STATS;

// ---------------------------------------------------------------------------
// Estado Tático Consolidado (IOCTL_HV_TACTICAL_GET_TACTICAL_STATE)
// ---------------------------------------------------------------------------
typedef struct _HV_TACTICAL_STATE {
    UINT32 Magic;
    UINT32 Version;
    HV_SCANNER_STATE Scanner;
    HV_FINGERPRINT_STATE Fingerprints;
    HV_STAGE_STATE Stage;
    HV_DECOY_STATE Decoys;
    HV_FASTPATH_STATS FastPath;
} HV_TACTICAL_STATE, *PHV_TACTICAL_STATE;

#pragma pack(pop)

// ---------------------------------------------------------------------------
// IOCTL Codes (matching hvdef.h)
// ---------------------------------------------------------------------------
// IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB6, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_SCANNER_STATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB7, METHOD_BUFFERED, FILE_READ_DATA)
// IOCTL_HV_TACTICAL_ADD_FINGERPRINT        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB8, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB9, METHOD_BUFFERED, FILE_READ_DATA)
// IOCTL_HV_TACTICAL_SET_STAGE_CONFIG       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABA, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_STAGE_STATE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABB, METHOD_BUFFERED, FILE_READ_DATA)
// IOCTL_HV_TACTICAL_STAGE_TRANSITION       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABC, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_DEPLOY_DECOYS          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABD, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_DECOY_STATE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABE, METHOD_BUFFERED, FILE_READ_DATA)
// IOCTL_HV_TACTICAL_FASTPATH_CMD           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABF, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_FASTPATH_STATS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC0, METHOD_BUFFERED, FILE_READ_DATA)
// IOCTL_HV_TACTICAL_SET_PRIORITY_MAP       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC1, METHOD_BUFFERED, FILE_WRITE_DATA)
// IOCTL_HV_TACTICAL_GET_TACTICAL_STATE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC2, METHOD_BUFFERED, FILE_READ_DATA)