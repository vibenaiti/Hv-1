// ============================================================================
// hvcore_abi_kernel.h — HVCore v2.0 Kernel-Mode ABI Definitions
// SINGLE SOURCE OF TRUTH for kernel/user ABI (kernel-side with NTDDK types)
// ============================================================================
#pragma once

#include <ntddk.h>
#include "../core/hvcore_types.h"

#pragma pack(push, 1)

// ============================================================================
// Magic/Version
// ============================================================================
#define HV_TACTICAL_MAGIC       0x54434154  // 'TACT'
#define HV_TACTICAL_VERSION     1

// ============================================================================
// Environmental Scanner
// ============================================================================
#define HV_SCANNER_MAX_METRICS      16
#define HV_SCANNER_DEFAULT_INTERVAL_MS  100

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
    HV_SCANNER_SNAPSHOT History[16];
    UINT32 HistoryHead;
    UINT32 HistoryCount;
} HV_SCANNER_STATE, *PHV_SCANNER_STATE;

// Fingerprint
#define HV_FINGERPRINT_MAX_PATTERNS   64
#define HV_FINGERPRINT_MAX_NAME       64
#define HV_FINGERPRINT_MAX_DESC       256

#define HV_FINGERPRINT_TYPE_MEMORY_SCAN     0
#define HV_FINGERPRINT_TYPE_SYSCALL_TIMING  1
#define HV_FINGERPRINT_TYPE_CPUID_ENUM      2
#define HV_FINGERPRINT_TYPE_MSR_ENUM        3
#define HV_FINGERPRINT_TYPE_EPT_VIOLATION   4
#define HV_FINGERPRINT_TYPE_CACHE_PATTERN   5
#define HV_FINGERPRINT_TYPE_TIMER_ANOMALY   6
#define HV_FINGERPRINT_TYPE_INTERRUPT_STORM 7

// Response actions (bitmask) - use #ifndef to avoid redefinition
#ifndef HV_FP_ACTION_NONE
#define HV_FP_ACTION_NONE             0
#endif
#ifndef HV_FP_ACTION_MUTATE_NOW
#define HV_FP_ACTION_MUTATE_NOW       (1U << 0)
#endif
#ifndef HV_FP_ACTION_DEPLOY_DECOYS
#define HV_FP_ACTION_DEPLOY_DECOYS    (1U << 1)
#endif
#ifndef HV_FP_ACTION_ROTATE_IDENTITY
#define HV_FP_ACTION_ROTATE_IDENTITY  (1U << 2)
#endif
#ifndef HV_FP_ACTION_ENTER_LOCKDOWN
#define HV_FP_ACTION_ENTER_LOCKDOWN   (1U << 3)
#endif
#ifndef HV_FP_ACTION_EMERGENCY_EJECT
#define HV_FP_ACTION_EMERGENCY_EJECT  (1U << 4)
#endif
#ifndef HV_FP_ACTION_CUSTOM
#define HV_FP_ACTION_CUSTOM           0xFF
#endif
#ifndef HV_FP_ACTION_DECOY_MEMORY
#define HV_FP_ACTION_DECOY_MEMORY     (1U << 5)
#endif
#ifndef HV_FP_ACTION_DECOY_TIMING
#define HV_FP_ACTION_DECOY_TIMING     (1U << 6)
#endif
#ifndef HV_FP_ACTION_DECOY_NETWORK
#define HV_FP_ACTION_DECOY_NETWORK    (1U << 2)
#endif
#ifndef HV_FP_ACTION_DECOY_CPU
#define HV_FP_ACTION_DECOY_CPU        (1U << 3)
#endif
#ifndef HV_FP_ACTION_MUTATION
#define HV_FP_ACTION_MUTATION         (1U << 7)
#endif
#ifndef HV_FP_ACTION_WARNING
#define HV_FP_ACTION_WARNING          (1U << 4)
#endif
#ifndef HV_FP_ACTION_ALERT
#define HV_FP_ACTION_ALERT            (1U << 5)
#endif
#ifndef HV_FP_ACTION_LOCKDOWN
#define HV_FP_ACTION_LOCKDOWN         (1U << 5)
#endif
#ifndef HV_FP_ACTION_IDENTITY_ROTATE
#define HV_FP_ACTION_IDENTITY_ROTATE  (1U << 8)
#endif
#ifndef HV_FP_ACTION_PROFILE_SWITCH
#define HV_FP_ACTION_PROFILE_SWITCH   (1U << 9)
#endif
#ifndef HV_FP_ACTION_MEMORY_SCRUB
#define HV_FP_ACTION_MEMORY_SCRUB     (1U << 10)
#endif

typedef struct _HV_THREAT_FINGERPRINT {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Type;
    UINT32 Enabled;
    CHAR   Name[64];
    CHAR   Description[256];
    UINT32 PatternSize;
    UINT8  Pattern[256];
    UINT32 MinConfidence;
    UINT32 MinOccurrences;
    UINT32 WindowMs;
    UINT32 RecommendedActions;
    UINT32 Severity;
} HV_THREAT_FINGERPRINT, *PHV_THREAT_FINGERPRINT;

typedef struct _HV_FINGERPRINT_MATCH {
    UINT64 Timestamp;
    UINT32 FingerprintIndex;
    UINT32 Confidence;
    UINT32 Occurrences;
    UINT64 WindowStart;
    UINT64 WindowEnd;
    UINT32 TriggeredActions;
} HV_FINGERPRINT_MATCH, *PHV_FINGERPRINT_MATCH;

typedef struct _HV_FINGERPRINT_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 PatternCount;
    HV_THREAT_FINGERPRINT Patterns[64];
    UINT32 MatchCount;
    HV_FINGERPRINT_MATCH RecentMatches[32];
    UINT32 MatchesHead;
    UINT32 LastThreatConfidence;
    UINT32 MatchedCount;
} HV_FINGERPRINT_STATE, *PHV_FINGERPRINT_STATE;

// Stages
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
} HV_STAGE_TRANSITION_CONFIG, *PHV_STAGE_TRANSITION_CONFIG;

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
} HV_STAGE_TRANSITION, *PHV_STAGE_TRANSITION;

// Decoys
#define HV_DECOY_CHANNEL_MEMORY     (1U << 0)
#define HV_DECOY_CHANNEL_TIMING     (1U << 1)
#define HV_DECOY_CHANNEL_NETWORK    (1U << 2)
#define HV_DECOY_CHANNEL_CPU        (1U << 3)
#define HV_DECOY_MAX_ACTIVE         32

typedef struct _HV_DECOY_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ChannelMask;
    UINT32 Intensity;
    UINT32 DurationMs;
    UINT32 GeographicSpread;
    UINT32 Reserved;
} HV_DECOY_CONFIG, *PHV_DECOY_CONFIG;

typedef struct _HV_DECOY_TEMPLATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Channel;
    UINT32 Intensity;
    UINT32 Pattern[4];
} HV_DECOY_TEMPLATE, *PHV_DECOY_TEMPLATE;

typedef struct _HV_ACTIVE_DECOY {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Id;
    UINT32 ChannelMask;
    UINT32 Intensity;
    UINT64 StartTime;
    UINT64 DurationMs;
    BOOLEAN Active;
} HV_ACTIVE_DECOY, *PHV_ACTIVE_DECOY;

#define HV_DECOY_MAX_ACTIVE         32

typedef struct _HV_DECOY_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 ActiveCount;
    HV_ACTIVE_DECOY ActiveDecoys[32];
    HV_DECOY_TEMPLATE Templates[8];
    UINT32 TemplateCount;
    UINT64 TotalDeployed;
    BOOLEAN Initialized;
} HV_DECOY_STATE, *PHV_DECOY_STATE;

// Fast-Path
#define HV_FASTPATH_MAX_CMDS        256
#define HV_FASTPATH_CMD_MAGIC       0x4650434D  // 'FPCM'

#ifndef HV_CMD_PRIORITY_EMERGENCY
#define HV_CMD_PRIORITY_EMERGENCY   0
#endif
#ifndef HV_CMD_PRIORITY_TACTICAL
#define HV_CMD_PRIORITY_TACTICAL    1
#endif
#ifndef HV_CMD_PRIORITY_OPERATIONAL
#define HV_CMD_PRIORITY_OPERATIONAL 2
#endif
#ifndef HV_CMD_PRIORITY_DIAGNOSTIC
#define HV_CMD_PRIORITY_DIAGNOSTIC  3
#endif

#ifndef HV_FASTPATH_ACTION_NONE
#define HV_FASTPATH_ACTION_NONE             0
#endif
#ifndef HV_FASTPATH_ACTION_MUTATE_NOW
#define HV_FASTPATH_ACTION_MUTATE_NOW       1
#endif
#ifndef HV_FASTPATH_ACTION_DEPLOY_DECOYS
#define HV_FASTPATH_ACTION_DEPLOY_DECOYS    2
#endif
#ifndef HV_FASTPATH_ACTION_ROTATE_IDENTITY
#define HV_FASTPATH_ACTION_ROTATE_IDENTITY  3
#endif
#ifndef HV_FASTPATH_ACTION_ENTER_LOCKDOWN
#define HV_FASTPATH_ACTION_ENTER_LOCKDOWN   4
#endif
#ifndef HV_FASTPATH_ACTION_EMERGENCY_EJECT
#define HV_FASTPATH_ACTION_EMERGENCY_EJECT  5
#endif
#ifndef HV_FASTPATH_ACTION_CUSTOM
#define HV_FASTPATH_ACTION_CUSTOM           0xFF
#endif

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
} HV_FASTPATH_CMD, *PHV_FASTPATH_CMD;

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

// Consolidated Tactical State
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

// ============================================================================
// IOCTL Codes (matching hvdef.h)
// ============================================================================
#define IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB6, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_SCANNER_STATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB7, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_ADD_FINGERPRINT        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB8, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB9, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_SET_STAGE_CONFIG       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABA, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_STAGE_STATE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABB, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_STAGE_TRANSITION       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABC, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_DEPLOY_DECOYS          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABD, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_DECOY_STATE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABE, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_FASTPATH_CMD           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xABF, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_FASTPATH_STATS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC0, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_SET_PRIORITY_MAP       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC1, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TACTICAL_GET_TACTICAL_STATE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC2, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TACTICAL_FORCE_ANOMALY          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAC3, METHOD_BUFFERED, FILE_WRITE_DATA)

