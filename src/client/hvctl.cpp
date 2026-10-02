// hvctl.cpp — controle do HvCore.sys: start | stop | status
// Build: ver build-stageB.bat. Contrato espelhado de hvcore/inc/hvcore.h.
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include "../netspoof/ns_control.h"
#include "../macspoof/ms_control.h"
#include <iphlpapi.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cctype>
#include "hv_types.h"
// Tactical ABI shared header (Sprint 28)
#include "hv_abi_shared.h"

// Validation Suite structures (mirrored from hvcore/inc/hvcore.h for user-mode)
typedef struct _HV_VALIDATION_CONFIG {
    UINT32 JitterThresholdUs;
    BOOLEAN EnableProfiling;
    BOOLEAN EnableStressTest;
    BOOLEAN EnableStealthAudit;
    UINT32 StressDurationMs;
    UINT32 WorkerCount;
} HV_VALIDATION_CONFIG, *PHV_VALIDATION_CONFIG;

typedef struct _PROFILE_REPORT {
    UINT64 Timestamp;
    UINT32 TotalRegions;
    UINT64 TotalSamples;
    // PROFILE_REGION_STATS Regions[256]; // Too large for stack, simplified
    CHAR Summary[1024];
} PROFILE_REPORT, *PPROFILE_REPORT;

typedef struct _STEALTH_ENTROPY_SCAN {
    PVOID BaseAddress;
    UINT32 Size;
    UINT64 EntropyScore;
    UINT32 NopCount;
    UINT32 NopRunMaxLength;
    UINT32 PredictableJumpCount;
    UINT32 InstructionDiversity;
    BOOLEAN SuspiciousPattern;
    CHAR Details[256];
} STEALTH_ENTROPY_SCAN, *PSTEALTH_ENTROPY_SCAN;

typedef struct _STEALTH_PCIE_SCAN {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT8  Bus, Device, Function;
    BOOLEAN ConfigSpaceVisible;
    BOOLEAN MaskingActive;
    UINT32 VisibleRegisters;
    UINT32 HiddenRegisters;
    BOOLEAN HasHoles;
    CHAR HoleDetails[256];
} STEALTH_PCIE_SCAN, *PSTEALTH_PCIE_SCAN;

typedef struct _STEALTH_AUDIT_RESULTS {
    UINT64 Timestamp;
    UINT32 CodeRegionsScanned;
    UINT32 SuspiciousRegions;
    STEALTH_ENTROPY_SCAN CodeScans[128];
    UINT32 PcieDevicesScanned;
    UINT32 DevicesWithHoles;
    STEALTH_PCIE_SCAN PcieScans[256];
    BOOLEAN EntropyPass;
    BOOLEAN PciMaskingPass;
    CHAR Summary[512];
} STEALTH_AUDIT_RESULTS, *PSTEALTH_AUDIT_RESULTS;

typedef struct _STRESS_TEST_RESULTS {
    UINT64 TotalIterations;
    UINT64 TotalErrors;
    UINT64 StartTimestamp;
    UINT64 EndTimestamp;
    UINT64 AvgJitterUs;
    UINT64 MaxJitterUs;
    UINT64 JitterExceedCount;
    UINT64 P99JitterUs;
    UINT64 P999JitterUs;
    struct {
        UINT32 Scenario;
        UINT64 Iterations;
        UINT64 Errors;
        UINT64 AvgCycles;
        UINT64 MaxCycles;
        UINT64 AvgJitterUs;
        UINT64 MaxJitterUs;
    } ScenarioResults[32];
    UINT32 ScenarioCount;
    UINT64 L1MissRate;
    UINT64 L2MissRate;
    UINT64 TlbMissRate;
    BOOLEAN JitterPass;
    BOOLEAN StabilityPass;
    BOOLEAN StealthPass;
    CHAR Summary[512];
} STRESS_TEST_RESULTS, *PSTRESS_TEST_RESULTS;

typedef struct _HV_VALIDATION_REPORT {
    STRESS_TEST_RESULTS StressResults;
    STEALTH_AUDIT_RESULTS StealthResults;
    PROFILE_REPORT ProfileReport;
    BOOLEAN OverallPass;
    CHAR Summary[512];
} HV_VALIDATION_REPORT, *PHV_VALIDATION_REPORT;

// Policy Engine structures (Sprint 23) - mirrored from hvcore/inc/hv_policy_engine.h
#define POLICY_HISTORY_SIZE 128
#define POLICY_MAX_PROFILES 16
#define POLICY_MAX_THROTTLE_RULES 16

typedef enum _POLICY_OPERATIONAL_PROFILE {
    POLICY_PROFILE_ULTRA_STEALTH    = 0,
    POLICY_PROFILE_HIGH_EVASION     = 1,
    POLICY_PROFILE_EMERGENCY_COMBAT = 2,
    POLICY_PROFILE_BALANCED         = 3,
    POLICY_PROFILE_PERFORMANCE      = 4,
    POLICY_PROFILE_CUSTOM           = 5,
    POLICY_PROFILE_COUNT            = 6
} POLICY_OPERATIONAL_PROFILE;

typedef enum _POLICY_DECISION_SOURCE {
    POLICY_SOURCE_MANUAL            = 0,
    POLICY_SOURCE_PROFILER          = 1,
    POLICY_SOURCE_COMBAT_ENGINE     = 2,
    POLICY_SOURCE_AI_COMBAT         = 3,
    POLICY_SOURCE_STEALTH_AUDIT     = 4,
    POLICY_SOURCE_SELF_HEALING      = 5
} POLICY_DECISION_SOURCE;

typedef enum _POLICY_THROTTLE_TARGET {
    POLICY_THROTTLE_SYNTHESIS_RATE  = 0,
    POLICY_THROTTLE_REMAP_RATE      = 1,
    POLICY_THROTTLE_DMA_THROUGHPUT  = 2,
    POLICY_THROTTLE_IDENTITY_ROTATION = 3,
    POLICY_THROTTLE_TPM_ATTESTATION = 4,
    POLICY_THROTTLE_SEV_SNP_OPS     = 5,
    POLICY_THROTTLE_STEALTH_COMMS   = 6,
    POLICY_THROTTLE_HOTPATCH_RATE   = 7,
    POLICY_THROTTLE_COUNT           = 8
} POLICY_THROTTLE_TARGET;

typedef enum _HIC_POLICY_ACTION {
    HIC_POLICY_ACTION_NONE                 = 0,
    HIC_POLICY_ACTION_SWITCH_PROFILE       = 1 << 0,
    HIC_POLICY_ACTION_THROTTLE_MUTATION    = 1 << 1,
    HIC_POLICY_ACTION_THROTTLE_REMAP       = 1 << 2,
    HIC_POLICY_ACTION_THROTTLE_DMA         = 1 << 3,
    HIC_POLICY_ACTION_THROTTLE_IDENTITY_ROTATION = 1 << 4,
    HIC_POLICY_ACTION_EMERGENCY_MUTATE     = 1 << 5,
    HIC_POLICY_ACTION_INCREASE_JITTER      = 1 << 6,
    HIC_POLICY_ACTION_SANITIZE_CACHE       = 1 << 7,
    HIC_POLICY_ACTION_SANITIZE_BRANCH      = 1 << 8,
    HIC_POLICY_ACTION_ROTATE_IDENTITY      = 1 << 9,
    HIC_POLICY_ACTION_PAUSE_ALL            = 1 << 10,
    HIC_POLICY_ACTION_RESUME_ALL           = 1 << 11
} HIC_POLICY_ACTION;

typedef enum _HIC_THREAT_SOURCE {
    HIC_THREAT_SOURCE_MEMORY_SCAN     = 0,
    HIC_THREAT_SOURCE_TIMING          = 1,
    HIC_THREAT_SOURCE_CPUID           = 2,
    HIC_THREAT_SOURCE_MSR             = 3,
    HIC_THREAT_SOURCE_EPT_VIOLATION   = 4,
    HIC_THREAT_SOURCE_IO_INSTR        = 5,
    HIC_THREAT_SOURCE_EXTERNAL_INTEL  = 6,
    HIC_THREAT_SOURCE_INTEGRITY       = 7
} HIC_THREAT_SOURCE;

typedef enum _HIC_THREAT_LEVEL {
    HIC_THREAT_NONE       = 0,
    HIC_THREAT_LOW        = 1,
    HIC_THREAT_MEDIUM     = 2,
    HIC_THREAT_HIGH       = 3,
    HIC_THREAT_CRITICAL   = 4
} HIC_THREAT_LEVEL;

typedef struct _POLICY_DYNAMIC_THRESHOLDS {
    UINT32 JitterWarningUs;
    UINT32 JitterThrottleUs;
    UINT32 JitterCriticalUs;
    UINT32 CacheMissWarning;
    UINT32 CacheMissThrottle;
    UINT32 TlbMissWarning;
    UINT32 TlbMissThrottle;
    UINT32 EntropyWarning;
    UINT32 EntropyCritical;
    UINT32 CpuWarningPercent;
    UINT32 CpuThrottlePercent;
    UINT32 CpuCriticalPercent;
    BOOLEAN Calibrated;
    UINT64 BaselineTimestamp;
    UINT32 SampleCount;
} POLICY_DYNAMIC_THRESHOLDS, *PPOLICY_DYNAMIC_THRESHOLDS;

typedef struct _HIC_PERFORMANCE_SENSORS {
    UINT64 AvgJitterUs;
    UINT64 MaxJitterUs;
    UINT32 L1MissRatePct;
    UINT32 L2MissRatePct;
    UINT32 TlbMissRatePct;
    UINT32 EntropyScore;
    UINT32 CpuUtilizationPct;
    UINT32 NopRunMaxLength;
    UINT32 PredictableJumpPct;
    BOOLEAN SuspiciousPatternDetected;
    BOOLEAN EntropyDropping;
    UINT32 ThreatLevel;
    BOOLEAN ActiveMemoryScan;
    BOOLEAN ActiveTimingAttack;
    BOOLEAN IntegrityViolationRecent;
    UINT32 ThreatsLastMinute;
    UINT64 LastUpdateTimestamp;
} HIC_PERFORMANCE_SENSORS, *PHIC_PERFORMANCE_SENSORS;

typedef struct _HIC_POLICY_DECISION {
    UINT32 ActionMask;
    POLICY_OPERATIONAL_PROFILE TargetProfile;
    UINT32 ThrottleFactorPct;
    UINT32 EmergencyMutationPriority;
    UINT64 DecisionTimestamp;
    CHAR Reason[256];
} HIC_POLICY_DECISION, *PHIC_POLICY_DECISION;

typedef struct _POLICY_DECISION_RECORD {
    UINT64 Timestamp;
    POLICY_DECISION_SOURCE Source;
    POLICY_OPERATIONAL_PROFILE PreviousProfile;
    POLICY_OPERATIONAL_PROFILE NewProfile;
    CHAR TriggerMetric[64];
    UINT32 TriggerValue;
    UINT32 ThresholdValue;
    CHAR ActionTaken[256];
    BOOLEAN WasAutomatic;
    NTSTATUS ResultStatus;
} POLICY_DECISION_RECORD, *PPOLICY_DECISION_RECORD;

typedef struct _POLICY_ENGINE_CONTEXT {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    BOOLEAN AutoMode;
    POLICY_OPERATIONAL_PROFILE ActiveProfile;
    POLICY_OPERATIONAL_PROFILE PendingProfile;
    UINT64 TotalDecisions;
    UINT64 AutoDecisions;
    UINT64 ThrottleAdjustments;
    UINT64 EmergencyMutations;
    UINT64 EmergencySwitches;
    UINT64 ProfileSwitchCount;
    UINT64 ProfileSwitchTimestamp;
    UINT64 CalibrationCycles;
    POLICY_DYNAMIC_THRESHOLDS Thresholds;
    POLICY_DYNAMIC_THRESHOLDS EffectiveThresholds;
    HIC_PERFORMANCE_SENSORS Sensors;
    HIC_POLICY_DECISION LastDecision;
    // History arrays would be here but omitted for size
} POLICY_ENGINE_CONTEXT, *PPOLICY_ENGINE_CONTEXT;

#define HV_MAX_CPUS 64
#define IOCTL_HV_START   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STOP    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA01, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STATUS  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_SHADOW_TEST CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA03, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SHADOW_LOAD_PROFILE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA04, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SHADOW_UNLOAD_PROFILE CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA05, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SMBIOS_DISCOVER  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA06, METHOD_BUFFERED, FILE_READ_DATA)

// Hardware Self-Diagnostic (P5d)
#define IOCTL_HV_HW_DIAG_RUN        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA40, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_HW_DIAG_GET_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA41, METHOD_BUFFERED, FILE_READ_DATA)

// Stress Test Framework (P5d)
#define IOCTL_HV_STRESS_TEST_GET_STATE CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA50, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_STRESS_TEST_RUN       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA51, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STRESS_TEST_CONFIG    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA52, METHOD_BUFFERED, FILE_WRITE_DATA)

// Validation Suite IOCTLs (Sprint 22 - Performance & Stealth Audit)
#define IOCTL_HV_VALIDATION_RUN          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA60, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_VALIDATION_GET_STATE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA61, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_PROFILE_START           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA62, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_PROFILE_STOP            CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA63, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_PROFILE_GET_REPORT      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA64, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_STEALTH_AUDIT_RUN       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA65, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STEALTH_AUDIT_GET_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA66, METHOD_BUFFERED, FILE_READ_DATA)

// Policy Engine IOCTLs (Sprint 23 - Autonomous Performance Calibration)
#define IOCTL_HV_POLICY_GET_STATE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA70, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_SET_PROFILE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA71, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_PROFILE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA72, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_SET_THRESHOLDS   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA73, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_THRESHOLDS   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA74, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_GET_HISTORY      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA75, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_SET_AUTO_MODE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA76, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_DECISIONS    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA77, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_RECALIBRATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA78, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_SET_THROTTLE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA79, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_THROTTLE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7A, METHOD_BUFFERED, FILE_READ_DATA)

// Sprint 24: Decision Hysteresis & Hardened Command Path IOCTLs
#define IOCTL_HV_POLICY_GET_SMOOTHED_METRICS    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7B, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_GET_HYSTERESIS_STATE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7C, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_SET_HYSTERESIS_CONFIG   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7D, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_STABILITY_STATE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7E, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_ENTER_SAFE_MODE         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA7F, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_EXIT_SAFE_MODE          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA80, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_VERIFY_COMMAND          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA81, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_EXECUTE_COMMAND         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA82, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_SIGN_COMMAND            CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA83, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_ENABLE_TUNNEL           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA84, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_ENABLE_LOGGING          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA85, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_DECISION_LOG        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA86, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_CLEAR_LOG               CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA87, METHOD_BUFFERED, FILE_WRITE_DATA)

// Sprint 25: Mission-Aware Orchestration IOCTLs
#define IOCTL_HV_POLICY_SET_MISSION_STATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA88, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_MISSION_STATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA89, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_GET_MISSION_ORCH       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8A, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_ENABLE_MUTATION_SYNC   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8B, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GET_MUTATION_WINDOW    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8C, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_ENABLE_PROACTIVE_DEF   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8D, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_TRIGGER_PREEMPTIVE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8E, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_CONFIGURE_DECOY        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA8F, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_GENERATE_DECOY         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA90, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_INITIATE_ATTESTATION   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA91, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_RESPOND_ATTESTATION    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA92, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_VERIFY_ATTESTATION     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA93, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_POLICY_ENABLE_STATE_MIRROR    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA94, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_PUSH_STATE             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA95, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_POLICY_REGISTER_MISSION_CB    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA96, METHOD_BUFFERED, FILE_WRITE_DATA)

// Sprint 26: Instinctive Survival & Autonomous Threat Mitigation IOCTLs
#define IOCTL_HV_INSTINCT_GET_ASSESSMENT      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA97, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_GET_DANGER_HISTORY  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA98, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_REGISTER_REFLEX     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA99, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_EXECUTE_REFLEX      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9A, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_SET_AMR_CONFIG      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9B, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_AMR_STATE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9C, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_CONFIGURE_DECOY     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9D, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GENERATE_DECOY      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9E, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_SET_DANGER          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA9F, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_STATE           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA0, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_ENABLE_REFLEX       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA1, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_TRIGGER_HEALING     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA2, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_AUTO_CALIBRATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA3, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_STATS           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA4, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_CHECK_MISSION_MISMATCH CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA5, METHOD_BUFFERED, FILE_WRITE_DATA)

// Sprint 27: Feedback Regulation & Hysteresis Stabilization IOCTLs
#define IOCTL_HV_INSTINCT_SET_DAMPING_CONFIG     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA6, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_DAMPING_STATE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA7, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SET_PROPORTIONALITY    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA8, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_PROPORTIONALITY    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAA9, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SET_COOLDOWN_CONFIG    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAA, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_COOLDOWN_STATE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAB, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SET_AOG_CONFIG         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAC, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_AOG_STATE          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAD, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SET_BUDGET_CONFIG      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAE, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_BUDGET_STATE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAAF, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SHADOW_TEST            CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB0, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_SHADOW_RESULT      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB1, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_SET_TELEMETRY_FILTER   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB2, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_TELEMETRY_FILTER   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB3, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INSTINCT_ENABLE_SHADOW_MODE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB4, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INSTINCT_GET_REGULATION_STATS   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xAB5, METHOD_BUFFERED, FILE_READ_DATA)

// ---------------------------------------------------------------------------

// BOOT, antes do hvcore existir — manifesto compartilhado em kernel é
// impossível nesse estágio. O acoplamento correto é user-mode: hvctl traduz


// ---------------------------------------------------------------------------
#define HW_PROFILE_MAGIC    'FPSH'
#define HW_PROFILE_VERSION  1
#define MAX_PCI_OVERRIDES   16
#define MAX_MSR_OVERRIDES   16
#define IOCTL_SPOOF_LOAD_PROFILE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_ENABLE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_DISABLE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_STATUS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_READ_DATA)

#pragma pack(push, 1)
struct DS_PCI_ID_OVERRIDE { uint8_t Bus, Device, Function, _rsv; uint16_t VendorId, DeviceId; };
struct DS_MSR_OVERRIDE    { uint32_t Index; uint64_t AndMask, OrValue; };
struct DS_HW_PROFILE {
    uint32_t Magic, Version, Size, Checksum;
    uint32_t Flags;
    uint8_t  SystemUuid[16];
    char     BaseboardSerial[64];
    char     ChassisSerial[64];
    char     BiosVersion[64];
    int64_t  TscOffset;
    uint8_t  MacAddress[6];
    char     DiskSerial[32];
    uint32_t PciOverrideCount;
    DS_PCI_ID_OVERRIDE PciOverrides[MAX_PCI_OVERRIDES];
    uint32_t MsrOverrideCount;
    DS_MSR_OVERRIDE MsrOverrides[MAX_MSR_OVERRIDES];
};
struct DS_SPOOF_STATUS {
    uint32_t VirtualizedCpus;
    uint8_t  SpoofEnabled;
    uint64_t ExitCounts[64];
    uint64_t EptSwaps;
    uint64_t TscReads;
    uint64_t PatchCount[4];
    uint64_t NvmeArmFailures;
    uint64_t AddDeviceCalls;
    uint64_t AddDeviceOk;
    uint64_t AddDeviceFail;
    uint32_t LastAddDeviceStatus;
};
#pragma pack(pop)

#define IOCTL_NETSPOOF_P4TRACE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91C, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_NETSPOOF_PHYWRITE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91D, METHOD_BUFFERED, FILE_WRITE_DATA)
#define NS_P4_TRACE_VERSION 1
#define NS_P4_RING_COUNT 32
#define NS_MACCFG_ENABLED UINT64_C(0x8000000000000000)

struct NS_P4_EVENT {
    uint64_t CommitSequence;
    uint64_t Timestamp;
    uint32_t TraceId;
    uint32_t Phase;
    uint32_t RequestType;
    uint32_t Oid;
    uint32_t Status;
    uint32_t BufferLength;
    uint32_t BytesWritten;
    uint32_t Flags;
};

struct NS_P4_TRACE_SNAPSHOT {
    uint32_t Version;
    uint32_t Size;
    uint64_t MacConfig;
    uint64_t NextSequence;
    uint64_t RequestSeen;
    uint64_t RequestPermanent;
    uint64_t CompletionSeen;
    uint64_t CompletionPermanent;
    uint64_t CompletionSuccess;
    uint64_t PatchApplied;
    uint64_t BypassDisabled;
    uint64_t BypassStatus;
    uint64_t BypassType;
    uint64_t BypassOid;
    uint64_t BypassNullBuffer;
    uint64_t BypassBufferMismatch;
    uint64_t BypassBufferLength;
    uint64_t BypassBytesWritten;
    uint64_t InvariantFailure;
    uint64_t CloneAllocationFailure;
    uint32_t EventCount;
    uint32_t Reserved;
    NS_P4_EVENT Events[NS_P4_RING_COUNT];
};

static_assert(sizeof(NS_P4_EVENT) == 48, "P4 event ABI drift");
static_assert(sizeof(NS_P4_TRACE_SNAPSHOT) == 1696, "P4 trace ABI drift");

static uint32_t DsCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320 & -(int)(crc & 1));
    }
    return ~crc;
}

#pragma pack(push, 1)
struct HV_SHADOW_TEST_RESULT {
    uint32_t ReadMatchedDecoy;
    uint32_t ExecMagic;
    uint64_t ShadowSwaps;
    uint64_t ShadowRestores;
    uint32_t MsrMaskedMatch;
    uint32_t MsrRestoredMatch;
    uint32_t MsrBitmapArmed;
    uint32_t MsrpmPaOk;
    uint32_t MsrExitSeen;
    uint32_t CpuidMaskedMatch;
    uint32_t CpuidRestoredMatch;
    uint32_t CpuidExitSeen;
    uint32_t CpuidRuleApplied;
};
#pragma pack(pop)

struct HV_STATUS {
    uint32_t State, CpuCount, GuestCount, VmxOnCount;
    uint32_t LastStartStatus, Vendor;   // Vendor: 1=Intel 2=AMD (era Reserved)
    uint32_t WorkerCode[HV_MAX_CPUS];
    uint32_t LaunchError[HV_MAX_CPUS];
    uint64_t ExitCounts[64];
    int64_t  TscOffset[HV_MAX_CPUS];
    uint64_t BackendPageAlloc, BackendPageFree;
    uint64_t VmEntryCount, VmExitCount, EjectCount;
};

// Hardware Self-Diagnostic (P5d) - Client-side mirror
#define HW_DIAG_MAX_MODULES 16

struct HW_DIAG_MODULE_STATUS {
    char Name[32];
    uint32_t Status;           // 0=OK, 1=WARNING, 2=FAIL, 3=NOT_INITIALIZED
    uint64_t Value;            // Measured value (cycles, latency, etc.)
    uint64_t Threshold;        // Safety threshold
    char Details[128];
};

struct HW_DIAG_HEALTH_REPORT {
    uint32_t Magic;            // 'HWDI' = 0x49445748
    uint32_t Version;          // 1
    uint64_t Timestamp;        // KeQueryPerformanceCounter
    
    // Environment Integrity
    uint32_t IsVm;             // 1=VM detected (FAIL), 0=Bare metal (OK)
    uint32_t VmType;           // 0=None, 1=VirtualBox, 2=VMware, 3=Hyper-V, 4=QEMU, 5=Unknown
    char VmEvidence[128];      // Detection artifacts
    
    // Latency Benchmark
    uint64_t AvgVmExitLatency; // Average VM-exit latency (cycles)
    uint64_t MaxVmExitLatency; // Maximum VM-exit latency (cycles)
    uint64_t AvgVmEntryLatency; // Average VM-entry latency (cycles)
    uint64_t MaxVmEntryLatency; // Maximum VM-entry latency (cycles)
    uint64_t LatencyThreshold; // Safety threshold from stress test
    uint32_t LatencyPass;      // 1=PASS, 0=FAIL
    
    // Masking Validation
    uint32_t CpuidMaskingOk;   // 1=PASS, 0=FAIL
    uint32_t MsrMaskingOk;     // 1=PASS, 0=FAIL
    uint32_t CrMaskingOk;      // 1=PASS, 0=FAIL
    uint32_t MaskingDetails[4]; // Per-leaf/register details
    
    // Module Health
    uint32_t ModuleCount;
    HW_DIAG_MODULE_STATUS Modules[HW_DIAG_MAX_MODULES];
    
    // Overall
    uint32_t OverallStatus;    // 0=HEALTHY, 1=DEGRADED, 2=FAIL_CLOSED
    uint32_t StealthReady;     // 1=Ready for stealth mode, 0=Not ready
    char Summary[256];         // Human-readable summary
};

// Stress Test Framework State (P5d) - Client-side mirror
struct HV_STRESS_TEST_STATE {
    bool Running;
    uint32_t ActiveTests;
    uint32_t ThreatsDetected;
    uint64_t LastTestTimestamp;
    uint64_t AvgVmExitLatency;
    uint64_t MaxVmExitLatency;
    uint64_t CacheHitLatency;
    uint64_t CacheMissLatency;
    uint64_t TscDrift;
    char StatusMessage[256];
};

static const char* ReasonName(int i) {
    switch (i) {
    case 10: return "CPUID";   case 16: return "RDTSC";  case 18: return "VMCALL";
    case 22: return "CPUID_PROF"; case 23: return "CPUID_MASK";
    case 31: return "RDMSR";   case 32: return "WRMSR";  case 37: return "MTF";
    case 48: return "EPT_VIOL"; case 49: return "EPT_MISCFG"; case 51: return "RDTSCP";
    default: return nullptr;
    }
}

// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
static const char* SmbiosFieldName(uint32_t f) {
    switch (f) {
    case HV_SMBIOS_FIELD_VENDOR:   return "Vendor";
    case HV_SMBIOS_FIELD_VERSION:  return "Version";
    case HV_SMBIOS_FIELD_MANUF:    return "Manufacturer";
    case HV_SMBIOS_FIELD_PRODUCT:  return "Product";
    case HV_SMBIOS_FIELD_SERIAL:   return "Serial";
    case HV_SMBIOS_FIELD_UUID:     return "UUID";
    case HV_SMBIOS_FIELD_SKU:      return "SKU";
    case HV_SMBIOS_FIELD_FAMILY:   return "Family";
    case HV_SMBIOS_FIELD_ASSETTAG: return "AssetTag";
    default: return "?";
    }
}

static void SmbiosPrintValue(const HV_SMBIOS_ITEM& it, char* out, size_t outSz) {
    if (it.Field == HV_SMBIOS_FIELD_UUID) {
        // UUID no wire DMI: 3 primeiros campos little-endian
        const uint8_t* u = it.Value;
        snprintf(out, outSz,
                 "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                 u[3], u[2], u[1], u[0], u[5], u[4], u[7], u[6],
                 u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    } else {
        size_t n = it.Length < outSz - 1 ? it.Length : outSz - 1;
        for (size_t i = 0; i < n; i++)
            out[i] = isprint(it.Value[i]) ? (char)it.Value[i] : '.';
        out[n] = 0;
    }
}

// GetSystemFirmwareTable('RSMB') — probe do que o WINDOWS serve. Se o
// Windows cacheou a tabela no boot, máscara física não muda este buffer

static uint8_t* RsmbRead(uint32_t* outSize) {
    uint32_t sz = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);
    if (!sz) return nullptr;
    uint8_t* b = (uint8_t*)malloc(sz);
    if (GetSystemFirmwareTable('RSMB', 0, b, sz) != sz) { free(b); return nullptr; }
    *outSize = sz;
    return b;
}

static bool BufContains(const uint8_t* hay, uint32_t hayLen,
                        const uint8_t* needle, uint32_t n) {
    if (!n || n > hayLen) return false;
    for (uint32_t i = 0; i + n <= hayLen; i++)
        if (!memcmp(hay + i, needle, n)) return true;
    return false;
}

// ---------------------------------------------------------------------------



// ---------------------------------------------------------------------------
static const wchar_t* kDsParamsKey = L"SYSTEM\\CurrentControlSet\\Services\\DiskSpoof\\Parameters";

static bool DsPersistSerial(const char* serial) {   // nullptr => remove
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kDsParamsKey, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LONG st;
    if (serial) {
        wchar_t w[32] = {};
        for (size_t i = 0; i < 31 && serial[i]; i++) w[i] = (wchar_t)serial[i];
        st = RegSetValueExW(k, L"DiskSerial", 0, REG_SZ, (const BYTE*)w,
                            (DWORD)((wcslen(w) + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(k, L"DiskSerial");
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return st == ERROR_SUCCESS;
}

static int DiskCmd(int argc, char** argv) {
    const char* cmd = argv[1];
    DWORD ret = 0;
    if (!strcmp(cmd, "diskscan")) {
        int dIdx = (argc > 2) ? atoi(argv[2]) : 0;
        wchar_t path[32];
        swprintf(path, 32, L"\\\\.\\PhysicalDrive%d", dIdx);
        HANDLE d = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (d == INVALID_HANDLE_VALUE) { printf("ERRO PhysicalDrive gle=%lu\n", GetLastError()); return 2; }
        STORAGE_PROPERTY_QUERY q = {};
        q.PropertyId = StorageDeviceProperty;
        q.QueryType  = PropertyStandardQuery;
        uint8_t buf[1024] = {};
        DWORD rd = 0;
        int rc = 0;
        if (DeviceIoControl(d, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                            buf, sizeof(buf), &rd, nullptr)) {
            auto* desc = (STORAGE_DEVICE_DESCRIPTOR*)buf;
            const char* s = (desc->SerialNumberOffset && desc->SerialNumberOffset < sizeof(buf))
                          ? (const char*)(buf + desc->SerialNumberOffset) : "";
            printf("HWID_OBSERVATION {Category=DISK Channel=QPROP Drive=%d Serial=\"%s\"}\n", dIdx, s);
        } else { printf("ERRO QPROP gle=%lu\n", GetLastError()); rc = 2; }
        CloseHandle(d);
        return rc;
    }
    HANDLE ds = CreateFileW(L"\\\\.\\DiskSpoofCtl", GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (ds == INVALID_HANDLE_VALUE) {
        printf("ERRO DiskSpoofCtl gle=%lu (filtro armado no boot?)\n", GetLastError());
        return 2;
    }
    int rc = 0;
    if (!strcmp(cmd, "diskstatus")) {
        DS_SPOOF_STATUS st = {};
        if (DeviceIoControl(ds, IOCTL_SPOOF_STATUS, nullptr, 0, &st, sizeof(st), &ret, nullptr))
            printf("spoof=%u PatchCount[Q=%llu ATA=%llu NVMe=%llu SMART=%llu] NvmeArmFail=%llu AddDev=%llu/%llu\n",
                   st.SpoofEnabled, st.PatchCount[0], st.PatchCount[1], st.PatchCount[2],
                   st.PatchCount[3], st.NvmeArmFailures, st.AddDeviceOk, st.AddDeviceCalls);
        else { printf("ERRO status gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(cmd, "diskoff")) {
        if (DeviceIoControl(ds, IOCTL_SPOOF_DISABLE, nullptr, 0, nullptr, 0, &ret, nullptr))
            printf("[OK] disk spoof OFF\n");
        else { printf("ERRO disable gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(cmd, "diskspoof")) {
        if (argc < 3) { printf("uso: hvctl diskspoof <serial>\n"); rc = 1; }
        else {
            bool persisted = DsPersistSerial(argv[2]);
            DS_HW_PROFILE p = {};
            p.Magic = HW_PROFILE_MAGIC; p.Version = HW_PROFILE_VERSION;
            p.Size = sizeof(p);
            strncpy_s(p.DiskSerial, argv[2], _TRUNCATE);
            p.Checksum = DsCrc32((uint8_t*)&p + 16, sizeof(p) - 16);
            BOOL ok = DeviceIoControl(ds, IOCTL_SPOOF_LOAD_PROFILE, &p, sizeof(p), nullptr, 0, &ret, nullptr)
                   && DeviceIoControl(ds, IOCTL_SPOOF_ENABLE, nullptr, 0, nullptr, 0, &ret, nullptr);
            if (ok) printf("[OK] disk serial armado: \"%s\" (persistido=%s — ativo desde o próximo boot; verifique: hvctl diskscan)\n",
                           argv[2], persisted ? "sim" : "NAO");
            else { printf("ERRO load/enable gle=%lu\n", GetLastError()); rc = 2; }
        }
    } else if (!strcmp(cmd, "diskunarm")) {
        bool cleared = DsPersistSerial(nullptr);
        BOOL ok = DeviceIoControl(ds, IOCTL_SPOOF_DISABLE, nullptr, 0, nullptr, 0, &ret, nullptr);
        if (ok && cleared) printf("[OK] disk spoof OFF + persistência removida\n");
        else { printf("ERRO unarm gle=%lu cleared=%d\n", GetLastError(), (int)cleared); rc = 2; }
    } else {
        printf("uso: hvctl diskscan [drive]|diskspoof <serial>|diskoff|diskstatus\n"); rc = 1;
    }
    CloseHandle(ds);
    return rc;
}

// ---------------------------------------------------------------------------


// — o LWF arma DESDE O BOOT (protocols/caches nascem com o fake).
// ---------------------------------------------------------------------------
#define IOCTL_NETSPOOF_LOAD     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x910, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_NETSPOOF_ENABLE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x911, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_NETSPOOF_DISABLE  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x912, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_NETSPOOF_STATUS   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x913, METHOD_BUFFERED, FILE_READ_DATA)

#pragma pack(push, 1)
struct NS_CONFIG {
    uint8_t FakeMac[6];
};
struct NS_STATUS {
    uint32_t SpoofEnabled;
    uint32_t AttachCount;
    uint64_t OidPatchedCurrent;
    uint64_t OidPatchedPermanent;
    uint64_t OidSeen;
    uint64_t OidQueryCurrent;
    uint64_t OidQueryPermanent;
};
#pragma pack(pop)

static const wchar_t* kNsParamsKey = L"SYSTEM\\CurrentControlSet\\Services\\NetSpoof\\Parameters";
static const wchar_t* kNetClassKey = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E972-E325-11CE-BFC1-08002BE10318}";

// Adaptador físico primário (Ethernet, não-vEthernet). Retorna false se não achar.
static bool NsFindPhysAdapter(char guid[64], wchar_t friendly[256]) {
    ULONG sz = 0;
    GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, nullptr, &sz);
    auto* buf = (IP_ADAPTER_ADDRESSES*)malloc(sz);
    if (!buf) return false;
    bool found = false;
    if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, buf, &sz) == NO_ERROR) {
        for (auto* a = buf; a; a = a->Next) {
            if (a->IfType != IF_TYPE_ETHERNET_CSMACD) continue;
            if (wcsstr(a->FriendlyName, L"vEthernet")) continue;
            strncpy_s(guid, 64, a->AdapterName, _TRUNCATE);
            wcsncpy_s(friendly, 256, a->FriendlyName, _TRUNCATE);
            found = true;
            break;
        }
    }
    free(buf);
    return found;
}

// Grava (mac != nullptr) ou remove o NetworkAddress nativo da NIC cujo
// NetCfgInstanceId == guid. MAC no formato "02AC3E01B650" (sem separadores).
static bool NsSetNativeMac(const char* guid, const uint8_t mac[6]) {
    HKEY cls = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kNetClassKey, 0,
                      KEY_READ | KEY_SET_VALUE, &cls) != ERROR_SUCCESS)
        return false;
    bool done = false;
    wchar_t sub[64]; DWORD subLen;
    for (DWORD i = 0; ; i++) {
        subLen = _countof(sub);
        if (RegEnumKeyExW(cls, i, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        HKEY inst = nullptr;
        if (RegOpenKeyExW(cls, sub, 0, KEY_READ | KEY_SET_VALUE, &inst) != ERROR_SUCCESS)
            continue;
        wchar_t instGuid[64] = {}; DWORD cb = sizeof(instGuid); DWORD type = 0;
        LONG qr = RegQueryValueExW(inst, L"NetCfgInstanceId", nullptr, &type,
                                   (LPBYTE)instGuid, &cb);
        if (qr == ERROR_SUCCESS && type == REG_SZ) {
            char g[64]; WideCharToMultiByte(CP_ACP, 0, instGuid, -1, g, sizeof(g), nullptr, nullptr);
            if (!_stricmp(g, guid)) {
                LONG wr;
                if (mac) {
                    wchar_t macStr[13];
                    swprintf_s(macStr, L"%02X%02X%02X%02X%02X%02X",
                               mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                    wr = RegSetValueExW(inst, L"NetworkAddress", 0, REG_SZ,
                                        (const BYTE*)macStr, sizeof(macStr));
                } else {
                    wr = RegDeleteValueW(inst, L"NetworkAddress");
                    if (wr == ERROR_FILE_NOT_FOUND) wr = ERROR_SUCCESS;
                }
                done = (wr == ERROR_SUCCESS);
            }
        }
        RegCloseKey(inst);
        if (done) break;
    }
    RegCloseKey(cls);
    return done;
}

// Rebind do adaptador (fresh OIDs + aplica NetworkAddress). Queda breve de rede.
static void NsRebind(const wchar_t* friendly) {
    wchar_t cmd[512];
    swprintf_s(cmd, L"powershell -NoProfile -Command \"Restart-NetAdapter -Name '%ls' -Confirm:$false\"",
               friendly);
    _wsystem(cmd);
}

static bool NsParseMac(const char* s, uint8_t mac[6]) {
    // aceita "AABBCCDDEEFF" ou "AA-BB-CC-DD-EE-FF"
    uint32_t v[6];
    int n = sscanf_s(s, "%02x%02x%02x%02x%02x%02x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
    if (n != 6)
        n = sscanf_s(s, "%02x-%02x-%02x-%02x-%02x-%02x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
    if (n != 6) return false;
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)v[i];
    return true;
}

static bool NsPersistMac(const uint8_t mac[6]) {   // nullptr => remove
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kNsParamsKey, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LONG st;
    if (mac) st = RegSetValueExW(k, L"MacAddress", 0, REG_BINARY, mac, 6);
    else {
        st = RegDeleteValueW(k, L"MacAddress");
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return st == ERROR_SUCCESS;
}

static int NetCmd(int argc, char** argv) {
    const char* cmd = argv[1];
    DWORD ret = 0;
    if (!strcmp(cmd, "netscan")) {
        // HWID_OBSERVATION: MACs via GetAdaptersAddresses (API que AC usa)
        ULONG sz = 0;
        GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, nullptr, &sz);
        auto* buf = (IP_ADAPTER_ADDRESSES*)malloc(sz);
        if (!buf) return 2;
        int rc = 0;
        if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, buf, &sz) == NO_ERROR) {
            for (auto* a = buf; a; a = a->Next) {
                if (a->PhysicalAddressLength != 6) continue;
                printf("HWID_OBSERVATION {Category=NET Channel=GAA Adapter=\"%ls\" MAC=%02X-%02X-%02X-%02X-%02X-%02X}\n",
                       a->FriendlyName,
                       a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
                       a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
            }
        } else { printf("ERRO GetAdaptersAddresses gle=%lu\n", GetLastError()); rc = 2; }
        free(buf);
        return rc;
    }
    HANDLE ns = CreateFileW(NS_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (ns == INVALID_HANDLE_VALUE) {
        printf("ERRO NetSpoof gle=%lu (filtro instalado? install-netspoof.ps1)\n", GetLastError());
        return 2;
    }
    int rc = 0;
    if (!strcmp(cmd, "p4trace")) {
        NS_P4_TRACE_SNAPSHOT q = {};
        if (!DeviceIoControl(ns, IOCTL_NETSPOOF_P4TRACE,
                             nullptr, 0, &q, sizeof(q), &ret, nullptr)) {
            printf("[ERRO] p4trace gle=%lu\n", GetLastError());
            rc = 2;
        } else if (ret != sizeof(q) || q.Version != NS_P4_TRACE_VERSION ||
                   q.Size != sizeof(q) || q.EventCount > NS_P4_RING_COUNT) {
            printf("[ERRO] p4trace ABI invalida ret=%lu version=%u size=%u events=%u\n",
                   ret, q.Version, q.Size, q.EventCount);
            rc = 3;
        } else {
            uint64_t mac = q.MacConfig;
            printf("P4 config: enabled=%u mac=%02llX-%02llX-%02llX-%02llX-%02llX-%02llX seq=%llu\n",
                   (mac & NS_MACCFG_ENABLED) ? 1u : 0u,
                   (mac >> 0) & 0xFF, (mac >> 8) & 0xFF,
                   (mac >> 16) & 0xFF, (mac >> 24) & 0xFF,
                   (mac >> 32) & 0xFF, (mac >> 40) & 0xFF,
                   q.NextSequence);
            printf("req=%llu permReq=%llu comp=%llu permComp=%llu ok=%llu patched=%llu\n",
                   q.RequestSeen, q.RequestPermanent, q.CompletionSeen,
                   q.CompletionPermanent, q.CompletionSuccess, q.PatchApplied);
            printf("bypass disabled=%llu status=%llu type=%llu oid=%llu null=%llu mismatch=%llu len=%llu bytes=%llu invariant=%llu allocFail=%llu\n",
                   q.BypassDisabled, q.BypassStatus, q.BypassType, q.BypassOid,
                   q.BypassNullBuffer, q.BypassBufferMismatch,
                   q.BypassBufferLength, q.BypassBytesWritten,
                   q.InvariantFailure, q.CloneAllocationFailure);
            for (uint32_t i = 0; i < q.EventCount; ++i) {
                const NS_P4_EVENT& e = q.Events[i];
                printf("  seq=%llu trace=%u phase=%s type=%u oid=%08X st=%08X len=%u bytes=%u flags=%03X qpc=%llu\n",
                       e.CommitSequence, e.TraceId,
                       e.Phase == 1 ? "REQ" : (e.Phase == 2 ? "CMP" : "?"),
                       e.RequestType, e.Oid, e.Status, e.BufferLength,
                       e.BytesWritten, e.Flags, e.Timestamp);
            }
        }
    }
    else if (!strcmp(cmd, "blkdump")) {
        // Recon P1: dump anotado filter block + miniport block (read-only)
        #define IOCTL_NETSPOOF_BLKDUMP CTL_CODE(FILE_DEVICE_UNKNOWN, 0x916, METHOD_BUFFERED, FILE_READ_DATA)
        #pragma pack(push, 1)
        struct MOD { uint64_t Base; uint32_t Size; char Name[24]; };
        struct PTR { uint32_t Region, Offset; uint64_t Value; int32_t ModIdx; uint32_t ModOffset; };
        struct HUNT { uint32_t FbIdx, FbOffset; uint64_t BlockAddr; uint32_t QOffset, RtOffset; };
        struct RES { uint64_t FilterBlock, MiniportBlock; uint32_t ModCount, PtrCount, HuntCount;
                     MOD Mods[24]; PTR Ptrs[112]; HUNT Hunts[48]; } r = {};
        #pragma pack(pop)
        uint64_t direct = (argc > 2) ? _strtoui64(argv[2], nullptr, 16) : 0;
        if (!DeviceIoControl(ns, IOCTL_NETSPOOF_BLKDUMP, &direct, 8, &r, sizeof(r), &ret, nullptr)) {
            printf("[ERRO] blkdump gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("fb=0x%llX mods=%u ptrs=%u hunts=%u\n", r.FilterBlock, r.ModCount, r.PtrCount, r.HuntCount);
            for (uint32_t i = 0; i < r.ModCount; i++)
                printf("  mod[%u] %-16s base=0x%llX size=0x%X\n", i, r.Mods[i].Name, r.Mods[i].Base, r.Mods[i].Size);
            for (uint32_t i = 0; i < r.PtrCount; i++) {
                PTR& p = r.Ptrs[i];
                printf("  fb +0x%03X -> %s+0x%X\n", p.Offset, r.Mods[p.ModIdx].Name, p.ModOffset);
            }
            for (uint32_t i = 0; i < r.HuntCount; i++) {
                HUNT& h = r.Hunts[i];
                if (h.FbIdx == 0xFF) {   // modo direto: RtOffset = off | (modIdx<<24)
                    printf("  blk+0x%03X -> %s+0x%X\n", h.QOffset,
                           r.Mods[h.RtOffset >> 24].Name, h.RtOffset & 0xFFFFFF);
                } else {
                    printf("  fb[%u] +0x%03X -> blk=0x%llX  rt@+0x%03X = rt640x64+0x%X\n",
                           h.FbIdx, h.FbOffset, h.BlockAddr, h.QOffset, h.RtOffset);
                }
            }
        }
    }
    else if (!strcmp(cmd, "physcan")) {
     // Observação: physcan <hexbytes(8-32)> — busca pattern em TODA a RAM física (read-only)
     #define IOCTL_NETSPOOF_PHYSCAN CTL_CODE(FILE_DEVICE_UNKNOWN, 0x917, METHOD_BUFFERED, FILE_READ_DATA)
     #pragma pack(push, 1)
     struct { uint8_t Pattern[16]; uint32_t Len, HitCount; uint64_t Hits[8], ScannedBytes, Cycles; } q = {};
     #pragma pack(pop)
     if (argc < 3) { printf("uso: hvctl physcan <hexbytes(8-32)>\n"); rc = 1; }
     else {
         const char* hex = argv[2];
         size_t hl = strlen(hex);
         if (hl < 8 || hl > 32 || hl % 2) { printf("[ERRO] hexbytes invalido (8-32 chars, par)\n"); rc = 1; }
         else {
             q.Len = (uint32_t)(hl / 2);
             for (uint32_t i = 0; i < q.Len; i++) { char b[3] = { hex[i*2], hex[i*2+1], 0 }; q.Pattern[i] = (uint8_t)strtoul(b, nullptr, 16); }
             printf("[i] varrendo RAM física (one-shot, pode levar ~1 min)...\n");
             if (!DeviceIoControl(ns, IOCTL_NETSPOOF_PHYSCAN, &q, sizeof(q), &q, sizeof(q), &ret, nullptr)) {
                 printf("[ERRO] physcan gle=%lu\n", GetLastError()); rc = 2;
             } else {
                 printf("hits=%u scanned=%llu MB ciclos=%llu\n", q.HitCount,
                        q.ScannedBytes / (1024*1024), q.Cycles);
                 for (uint32_t i = 0; i < q.HitCount; i++)
                     printf("  [%u] PA=0x%llX\n", i, q.Hits[i]);
             }
         }
     }
 }
 else if (!strcmp(cmd, "phyread")) {
     // Observação: phyread <pa_hex> [len<=256] — lê bytes de um endereço físico
     #define IOCTL_NETSPOOF_PHYREAD CTL_CODE(FILE_DEVICE_UNKNOWN, 0x918, METHOD_BUFFERED, FILE_READ_DATA)
     struct { uint64_t Pa; uint32_t Len; uint8_t Data[256]; } q = {};
     if (argc < 3) { printf("uso: hvctl phyread <pa_hex> [len<=256]\n"); rc = 1; }
     else {
         q.Pa = _strtoui64(argv[2], nullptr, 16);
         q.Len = (argc > 3) ? strtoul(argv[3], nullptr, 0) : 64;
         if (!DeviceIoControl(ns, IOCTL_NETSPOOF_PHYREAD, &q, 16, &q, sizeof(q), &ret, nullptr)) {
             printf("[ERRO] phyread gle=%lu\n", GetLastError()); rc = 2;
         } else {
             for (uint32_t i = 0; i < q.Len; i++) {
                 if (i % 16 == 0) printf("  +0x%02X: ", i);
                 printf("%02X ", q.Data[i]);
                 if (i % 16 == 15) printf("\n");
             }
             if (q.Len % 16) printf("\n");
         }
     }
     }
     else if (!strcmp(cmd, "phywrite")) {
         // Observação: phywrite <pa_hex> <hexbytes> — escreve bytes em endereço físico (fail-closed até P5d)
         #define IOCTL_NETSPOOF_PHYWRITE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91D, METHOD_BUFFERED, FILE_WRITE_DATA)
         if (argc < 4) { printf("uso: hvctl phywrite <pa_hex> <hexbytes(2-512)>\n"); rc = 1; }
         else {
             uint64_t pa = _strtoui64(argv[2], nullptr, 16);
             const char* hex = argv[3];
             size_t hl = strlen(hex);
             if (hl < 2 || hl > 512 || hl % 2) { printf("[ERRO] hexbytes invalido (2-512 chars, par)\n"); rc = 1; }
             else {
                 struct { uint64_t Pa; uint32_t Len; uint8_t Data[256]; } q = {};
                 q.Pa = pa;
                 q.Len = (uint32_t)(hl / 2);
                 if (q.Len > 256) { printf("[ERRO] max 256 bytes por chamada\n"); rc = 1; }
                 else {
                     for (uint32_t i = 0; i < q.Len; i++) {
                         char b[3] = { hex[i*2], hex[i*2+1], 0 };
                         q.Data[i] = (uint8_t)strtoul(b, nullptr, 16);
                     }
                     if (!DeviceIoControl(ns, IOCTL_NETSPOOF_PHYWRITE, &q, 16 + q.Len, nullptr, 0, &ret, nullptr)) {
                         printf("[ERRO] phywrite gle=%lu\n", GetLastError()); rc = 2;
                     } else {
                         printf("[OK] phywrite %u bytes em PA=0x%llX\n", q.Len, pa);
                     }
                 }
             }
         }
     }
     else if (!strcmp(cmd, "vread")) {
     // Observação: vread <va_hex> [len<=256] — lê VA kernel segura + reporta PA
     #define IOCTL_NETSPOOF_VREAD CTL_CODE(FILE_DEVICE_UNKNOWN, 0x919, METHOD_BUFFERED, FILE_READ_DATA)
     struct { uint64_t Pa; uint64_t Len; uint8_t Data[256]; } q = {};
     if (argc < 3) { printf("uso: hvctl vread <va_hex> [len<=256]\n"); rc = 1; }
     else {
         uint64_t va = _strtoui64(argv[2], nullptr, 16);
         uint32_t len = (argc > 3) ? strtoul(argv[3], nullptr, 0) : 64;
         struct { uint64_t Va; uint32_t Len; } in = { va, len };
         if (!DeviceIoControl(ns, IOCTL_NETSPOOF_VREAD, &in, sizeof(in), &q, sizeof(q), &ret, nullptr)) {
             printf("[ERRO] vread gle=%lu\n", GetLastError()); rc = 2;
         } else {
             printf("PA=0x%llX\n", q.Pa);
             for (uint32_t i = 0; i < q.Len; i++) {
                 if (i % 16 == 0) printf("  +0x%02X: ", i);
                 printf("%02X ", q.Data[i]);
                 if (i % 16 == 15) printf("\n");
             }
             if (q.Len % 16) printf("\n");
         }
     }
 }
 else if (!strcmp(cmd, "ctxhunt")) {
     // Observação: ctxhunt <block_va_hex> <perm_hex12> — acha ponteiro cujo alvo tem perm@+0x1C
     #define IOCTL_NETSPOOF_CTXHUNT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91A, METHOD_BUFFERED, FILE_READ_DATA)
     #pragma pack(push, 1)
     struct { uint64_t BlockVa; uint8_t Mac[6]; uint8_t pad[2]; } in = {};
     struct { uint64_t ContextVa, ContextPa; uint8_t Head[64]; } q = {};
     #pragma pack(pop)
     if (argc < 4 || strlen(argv[3]) != 12) { printf("uso: hvctl ctxhunt <block_va_hex> <perm_hex12>\n"); rc = 1; }
     else {
         in.BlockVa = _strtoui64(argv[2], nullptr, 16);
         for (int i = 0; i < 6; i++) { char b[3] = { argv[3][i*2], argv[3][i*2+1], 0 }; in.Mac[i] = (uint8_t)strtoul(b, nullptr, 16); }
         if (!DeviceIoControl(ns, IOCTL_NETSPOOF_CTXHUNT, &in, sizeof(in), &q, sizeof(q), &ret, nullptr)) {
             printf("[ERRO] ctxhunt gle=%lu\n", GetLastError()); rc = 2;
         } else if (!q.ContextVa) {
             printf("contexto NAO achado no bloco\n"); rc = 3;
         } else {
             printf("CONTEXT VA=0x%llX PA=0x%llX\n", q.ContextVa, q.ContextPa);
             for (int i = 0; i < 64; i++) {
                 if (i % 16 == 0) printf("  +0x%02X: ", i);
                 printf("%02X ", q.Head[i]);
                 if (i % 16 == 15) printf("\n");
             }
         }
     }
 }
     else if (!strcmp(cmd, "ctxpatch")) {
             // Encerrado após bugcheck 0xA: não existe escrita segura em VA opaco.
             // Não emitir o IOCTL nem manter ramo de sucesso no cliente.
             UNREFERENCED_PARAMETER(argc);
             UNREFERENCED_PARAMETER(argv);
             printf("[ERRO] ctxpatch desabilitado permanentemente (fail-closed; STATUS_NOT_SUPPORTED)\n");
             rc = 2;
         }
         else if (!strcmp(cmd, "hookinstall")) {
             // Hook inline no handler OID do miniport (rt640x64+0x7510)
             #define IOCTL_NETSPOOF_HOOK_INSTALL CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91E, METHOD_BUFFERED, FILE_WRITE_DATA)
             if (!DeviceIoControl(ns, IOCTL_NETSPOOF_HOOK_INSTALL, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                 printf("[ERRO] hookinstall gle=%lu\n", GetLastError()); rc = 2;
             } else {
                 printf("[OK] hook inline instalado\n");
             }
         }
         else if (!strcmp(cmd, "hookremove")) {
             // Remove hook inline
             #define IOCTL_NETSPOOF_HOOK_REMOVE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91F, METHOD_BUFFERED, FILE_WRITE_DATA)
             if (!DeviceIoControl(ns, IOCTL_NETSPOOF_HOOK_REMOVE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                 printf("[ERRO] hookremove gle=%lu\n", GetLastError()); rc = 2;
             } else {
                 printf("[OK] hook inline removido\n");
             }
         }
         else if (!strcmp(cmd, "hookstatus")) {
             // Status do hook inline
             #define IOCTL_NETSPOOF_HOOK_STATUS CTL_CODE(FILE_DEVICE_UNKNOWN, 0x920, METHOD_BUFFERED, FILE_READ_DATA)
             struct { uint32_t hooked, origLen; uint64_t targetVa, trampolineVa; } st = {};
             if (!DeviceIoControl(ns, IOCTL_NETSPOOF_HOOK_STATUS, nullptr, 0, &st, sizeof(st), &ret, nullptr)) {
                 printf("[ERRO] hookstatus gle=%lu\n", GetLastError()); rc = 2;
             } else {
                 printf("hooked=%u origLen=%u targetVa=0x%llX trampolineVa=0x%llX\n",
                        st.hooked, st.origLen, st.targetVa, st.trampolineVa);
             }
         }
         else if (!strcmp(cmd, "macpatch")) {
        // PoC P1: macpatch <old_hex12> <new_hex12> — replace por padrão nas estruturas NDIS
        #define IOCTL_NETSPOOF_MACPATCH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x915, METHOD_BUFFERED, FILE_WRITE_DATA)
        struct { uint8_t OldMac[6], NewMac[6]; uint32_t Patched, _pad; uint64_t Cycles; } q = {};
        if (argc < 4 || strlen(argv[2]) != 12 || strlen(argv[3]) != 12) {
            printf("uso: hvctl macpatch <old_hex12> <new_hex12>\n"); rc = 1;
        } else {
            for (int i = 0; i < 6; i++) {
                char b1[3] = { argv[2][i*2], argv[2][i*2+1], 0 }, b2[3] = { argv[3][i*2], argv[3][i*2+1], 0 };
                q.OldMac[i] = (uint8_t)strtoul(b1, nullptr, 16);
                q.NewMac[i] = (uint8_t)strtoul(b2, nullptr, 16);
            }
            if (!DeviceIoControl(ns, IOCTL_NETSPOOF_MACPATCH, &q, sizeof(q), &q, sizeof(q), &ret, nullptr)) {
                printf("[ERRO] macpatch gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("[OK] macpatch: %lu ocorrencias %s->%s em %llu ciclos%s\n", q.Patched,
                       argv[2], argv[3], q.Cycles == ~0ULL ? 0 : q.Cycles,
                       q.Cycles == ~0ULL ? " (ABORTADO — parcial)" : "");
            }
        }
    }
    else if (!strcmp(cmd, "macscan")) {
        // PoC P1-universal: macscan <mac_real_hex12> — scan read-only p/ validar offset do cache
        #define IOCTL_NETSPOOF_MACSCAN CTL_CODE(FILE_DEVICE_UNKNOWN, 0x914, METHOD_BUFFERED, FILE_READ_DATA)
        struct HIT { uint64_t FilterBlock; uint32_t FbOffset, HitOffset; uint64_t BlockAddr; uint8_t Context[48]; };
        struct RES { uint32_t FilterCount, HitCount; uint64_t ScanCycles; HIT Hits[8]; } r = {};
        uint8_t mac[6] = {};
        if (argc < 3 || strlen(argv[2]) != 12) { printf("uso: hvctl macscan <mac_real_hex12>\n"); rc = 1; }
        else {
            for (int i = 0; i < 6; i++) { char b[3] = { argv[2][i*2], argv[2][i*2+1], 0 }; mac[i] = (uint8_t)strtoul(b, nullptr, 16); }
            if (!DeviceIoControl(ns, IOCTL_NETSPOOF_MACSCAN, mac, 6, &r, sizeof(r), &ret, nullptr)) {
                printf("[ERRO] macscan gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("filters=%u hits=%u scan=%llu ciclos%s\n", r.FilterCount, r.HitCount,
                       r.ScanCycles == ~0ULL ? 0 : r.ScanCycles,
                       r.ScanCycles == ~0ULL ? " (ABORTADO por excecao — parcial)" : "");
                for (uint32_t i = 0; i < r.HitCount; i++) {
                    HIT& h = r.Hits[i];
                    printf("[%u] fb=0x%llX+0x%X -> blk=0x%llX hit@+0x%X\n     ctx: ", i,
                           h.FilterBlock, h.FbOffset, h.BlockAddr, h.HitOffset);
                    for (int j = 0; j < 48; j++) printf("%s%02X", j == 21 ? "|" : (j == 27 ? "|" : " "), h.Context[j]);
                    printf("\n");
                }
            }
        }
        rc = (rc == 1) ? 1 : rc;
    }
    else if (!strcmp(cmd, "netstatus")) {
        NS_STATUS st = {};
        if (DeviceIoControl(ns, IOCTL_NETSPOOF_STATUS, nullptr, 0, &st, sizeof(st), &ret, nullptr))
            printf("spoof=%u attach=%u patched[perm=%llu] oidSeen=%llu qCur=%llu qPerm=%llu\n",
                   st.SpoofEnabled, st.AttachCount,
                   st.OidPatchedPermanent, st.OidSeen,
                   st.OidQueryCurrent, st.OidQueryPermanent);
        else { printf("ERRO status gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(cmd, "netoff")) {
        if (DeviceIoControl(ns, IOCTL_NETSPOOF_DISABLE, nullptr, 0, nullptr, 0, &ret, nullptr))
            printf("[OK] net spoof OFF\n");
        else { printf("ERRO disable gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(cmd, "netunarm")) {
        char guid[64]; wchar_t friendly[256];
        bool cleared = NsPersistMac(nullptr);
        bool nativeCleared = false;
        if (NsFindPhysAdapter(guid, friendly)) nativeCleared = NsSetNativeMac(guid, nullptr);
        BOOL ok = DeviceIoControl(ns, IOCTL_NETSPOOF_DISABLE, nullptr, 0, nullptr, 0, &ret, nullptr);
        if (ok && cleared) {
            printf("[OK] net spoof OFF + persistencia removida + NetworkAddress %s\n",
                   nativeCleared ? "removido" : "NAO-removido (adapter?)");
            if (nativeCleared) { printf("[i] rebind (queda breve)...\n"); NsRebind(friendly); }
        } else { printf("ERRO unarm gle=%lu cleared=%d\n", GetLastError(), (int)cleared); rc = 2; }
    } else if (!strcmp(cmd, "netspoof")) {
        if (argc < 3) { printf("uso: hvctl netspoof <AABBCCDDEEFF>\n"); rc = 1; }
        else {
            NS_CONFIG c = {};
            if (!NsParseMac(argv[2], c.FakeMac)) { printf("ERRO MAC invalido\n"); rc = 1; }
            else if ((c.FakeMac[0] & 0x01) || !(c.FakeMac[0] & 0x02)) {
                printf("ERRO MAC deve ser unicast (bit0=0) + locally administered (bit1=1), ex.: 02-XX-XX-XX-XX-XX\n"); rc = 1;
            } else {
                char guid[64]; wchar_t friendly[256];
                if (!NsFindPhysAdapter(guid, friendly)) { printf("ERRO adapter fisico nao achado\n"); rc = 2; }
                else {
                    bool nativeSet = NsSetNativeMac(guid, c.FakeMac);
                    bool persisted = NsPersistMac(c.FakeMac);
                    BOOL ok = DeviceIoControl(ns, IOCTL_NETSPOOF_LOAD, &c, sizeof(c), nullptr, 0, &ret, nullptr)
                           && DeviceIoControl(ns, IOCTL_NETSPOOF_ENABLE, nullptr, 0, nullptr, 0, &ret, nullptr);
                    if (ok) {
                        printf("[OK] net MAC armado: %s (NetworkAddress=%s persistido=%s; PERMANENT via LWF)\n",
                               argv[2], nativeSet ? "sim" : "NAO", persisted ? "sim" : "NAO");
                        printf("[i] rebind (queda breve de rede)...\n");
                        NsRebind(friendly);
                        printf("[i] verifique: hvctl netscan / getmac\n");
                    } else { printf("ERRO load/enable gle=%lu\n", GetLastError()); rc = 2; }
                }
            }
        }
    } else {
        printf("uso: hvctl netscan|netspoof <mac>|netoff|netunarm|netstatus\n"); rc = 1;
    }
    CloseHandle(ns);
    return rc;
}




int MacSpoofCmd(int argc, char** argv)
{
    if (argc < 2) { printf("uso: hvctl macspoof <subcomando>\\n"); return 1; }
    
    HANDLE ms = CreateFileW(MS_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (ms == INVALID_HANDLE_VALUE) {
        printf("[ERRO] macspoof CreateFile gle=%lu (driver instalado? install-macspoof.ps1)\\n", GetLastError());
        return 2;
    }
    DWORD ret = 0;
    int rc = 0;
    const char* sub = argv[1];
    
    if (!strcmp(sub, "ping")) {
        ULONG magic = 0;
        DWORD bytes = 0;
        BOOL ok = DeviceIoControl(ms, MS_IOCTL_PING, nullptr, 0,
            &magic, sizeof(magic), &bytes, nullptr);
        if (!ok || bytes != sizeof(magic) || magic != MS_PING_MAGIC) {
            printf("[ERRO] ping gle=%lu bytes=%lu magic=%08lx\\n", GetLastError(), bytes, magic);
            rc = 2;
        } else {
            printf("[OK] macspoof ping magic=0x%08lX\\n", magic);
        }
    }
    else if (!strcmp(sub, "setmac")) {
        if (argc < 3 || strlen(argv[2]) != 12) {
            printf("uso: hvctl macspoof setmac <AABBCCDDEEFF>\\n"); rc = 1;
        } else {
            MS_SET_MAC_INPUT in = {};
            for (int i = 0; i < 6; i++) {
                char b[3] = { argv[2][i*2], argv[2][i*2+1], 0 };
                in.MacAddress[i] = (uint8_t)strtoul(b, nullptr, 16);
            }
            if (!DeviceIoControl(ms, MS_IOCTL_SET_MAC, &in, sizeof(in), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] setmac gle=%lu\\n", GetLastError()); rc = 2;
            } else {
                printf("[OK] MAC spoof definido: %02X-%02X-%02X-%02X-%02X-%02X\\n",
                    in.MacAddress[0], in.MacAddress[1], in.MacAddress[2],
                    in.MacAddress[3], in.MacAddress[4], in.MacAddress[5]);
            }
        }
    }
    else if (!strcmp(sub, "enable")) {
        MS_ENABLE_INPUT in = {};
        in.Enable = TRUE;
        if (argc >= 4 && strlen(argv[3]) == 12) {
            for (int i = 0; i < 6; i++) {
                char b[3] = { argv[3][i*2], argv[3][i*2+1], 0 };
                in.TargetAdapter[i] = (uint8_t)strtoul(b, nullptr, 16);
            }
            printf("[i] target adapter: %02X-%02X-%02X-%02X-%02X-%02X\\n",
                in.TargetAdapter[0], in.TargetAdapter[1], in.TargetAdapter[2],
                in.TargetAdapter[3], in.TargetAdapter[4], in.TargetAdapter[5]);
        }
        if (!DeviceIoControl(ms, MS_IOCTL_ENABLE, &in, sizeof(in), nullptr, 0, &ret, nullptr)) {
            printf("[ERRO] enable gle=%lu\\n", GetLastError()); rc = 2;
        } else {
            printf("[OK] macspoof ENABLED\\n");
        }
    }
    else if (!strcmp(sub, "disable")) {
        if (!DeviceIoControl(ms, MS_IOCTL_DISABLE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
            printf("[ERRO] disable gle=%lu\\n", GetLastError()); rc = 2;
        } else {
            printf("[OK] macspoof DISABLED\\n");
        }
    }
    else if (!strcmp(sub, "status")) {
        MS_STATUS_OUTPUT out = {};
        if (!DeviceIoControl(ms, MS_IOCTL_GET_STATUS, nullptr, 0, &out, sizeof(out), &ret, nullptr)) {
            printf("[ERRO] status gle=%lu\\n", GetLastError()); rc = 2;
        } else {
            printf("Enabled: %s\\n", out.Enabled ? "YES" : "NO");
            printf("Registry Callback: %s\\n", out.RegistryCallbackActive ? "ACTIVE" : "INACTIVE");
            printf("NDIS Hook: %s\\n", out.NdisHookActive ? "ACTIVE" : "INACTIVE");
            printf("Spoofed MAC: %02X-%02X-%02X-%02X-%02X-%02X\\n",
                out.SpoofedMac[0], out.SpoofedMac[1], out.SpoofedMac[2],
                out.SpoofedMac[3], out.SpoofedMac[4], out.SpoofedMac[5]);
            printf("Original MAC: %02X-%02X-%02X-%02X-%02X-%02X\\n",
                out.OriginalMac[0], out.OriginalMac[1], out.OriginalMac[2],
                out.OriginalMac[3], out.OriginalMac[4], out.OriginalMac[5]);
            printf("Total Intercepts: %lu\\n", out.InterceptCount);
        }
    }
    else {
        printf("uso: hvctl macspoof ping|setmac <mac>|enable [adapter_mac]|disable|status\\n"); rc = 1;
    }
    CloseHandle(ms);
    return rc;
}


// ---------------------------------------------------------------------------
// TacticalCmd — Sprint 28 Tactical Response Module
// Uses shared ABI header (hv_abi_shared.h) for kernel/user ABI consistency
// ---------------------------------------------------------------------------
static int TacticalCmd(int argc, char** argv) {
    if (argc < 2) {
        printf("uso: hvctl tactical scanner|fingerprint|stage|decoy|fastpath|priority|state\n"); return 1;
    }
    HANDLE h = CreateFileW(L"\\\\.\\HvCoreCtl", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        printf("ERRO HvCoreCtl gle=%lu (servico HvCore carregado? sc start HvCore)\n", GetLastError());
        return 1;
    }
    DWORD ret = 0; int rc = 0;
    const char* sub = argv[1];

    if (!strcmp(sub, "scanner")) {
        if (argc < 3) { printf("uso: hvctl tactical scanner config|start|stop|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "config")) {
            HV_SCANNER_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.IntervalMs = argc >= 4 ? atoi(argv[3]) : 100;
            cfg.MetricsMask = HV_SCAN_METRIC_ALL;
            cfg.SampleWindowSize = 100;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner config gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner config: Interval=%u Mask=0x%llX\n", cfg.IntervalMs, cfg.MetricsMask); }
        } else if (!strcmp(argv[2], "start")) {
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner start gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner started\n"); }
        } else if (!strcmp(argv[2], "stop")) {
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner stop gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner stopped\n"); }
        } else if (!strcmp(argv[2], "state")) {
            HV_SCANNER_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_SCANNER_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] scanner state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Scanner State:\n");
                printf("  Magic=0x%08X Version=%u Active=%u IntervalMs=%u MetricsMask=0x%llX\n",
                       state.Magic, state.Version, state.Active, state.IntervalMs, state.MetricsMask);
                printf("  TotalScans=%llu Dropped=%u HistoryHead=%u HistoryCount=%u\n",
                       state.TotalScans, state.DroppedScans, state.HistoryHead, state.HistoryCount);
            }
        } else { printf("subcomando scanner invalido: %s\n", argv[2]); rc = 1; }
    }
    // Fingerprint
    else if (!strcmp(sub, "fingerprint")) {
        if (argc < 3) { printf("uso: hvctl tactical fingerprint add|remove|clear|match|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "add")) {
            if (argc < 4) { printf("uso: hvctl tactical fingerprint add <type>\n"); rc = 1; }
            else {
                HV_THREAT_FINGERPRINT fp = {0};
                fp.Magic = HV_TACTICAL_MAGIC;
                fp.Version = HV_TACTICAL_VERSION;
                fp.Enabled = TRUE;
                if (!strcmp(argv[3], "memory_scan")) fp.Type = HV_FINGERPRINT_TYPE_MEMORY_SCAN;
                else if (!strcmp(argv[3], "syscall_timing")) fp.Type = HV_FINGERPRINT_TYPE_SYSCALL_TIMING;
                else if (!strcmp(argv[3], "cache_pattern")) fp.Type = HV_FINGERPRINT_TYPE_CACHE_PATTERN;
                else if (!strcmp(argv[3], "cpuid_enum")) fp.Type = HV_FINGERPRINT_TYPE_CPUID_ENUM;
                else if (!strcmp(argv[3], "msr_enum")) fp.Type = HV_FINGERPRINT_TYPE_MSR_ENUM;
                else if (!strcmp(argv[3], "ept_violation")) fp.Type = HV_FINGERPRINT_TYPE_EPT_VIOLATION;
                else if (!strcmp(argv[3], "dma_activity")) fp.Type = HV_FINGERPRINT_TYPE_DMA_ACTIVITY;
                else if (!strcmp(argv[3], "timer_anomaly")) fp.Type = HV_FINGERPRINT_TYPE_TIMER_ANOMALY;
                else if (!strcmp(argv[3], "interrupt_storm")) fp.Type = HV_FINGERPRINT_TYPE_INTERRUPT_STORM;
                else { printf("tipo invalido\n"); rc = 1; }
                if (!rc) {
                    strcpy_s(fp.Name, sizeof(fp.Name), argv[3]);
                    fp.PatternSize = 1;
                    fp.Pattern[0] = argc >= 5 ? atoi(argv[4]) : 100;
                    fp.MinConfidence = 30;
                    fp.MinOccurrences = 3;
                    fp.WindowMs = 1000;
                    fp.RecommendedActions = HV_FP_ACTION_WARMING;
                    fp.Severity = 5;
                    if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_ADD_FINGERPRINT, &fp, sizeof(fp), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] fingerprint add gle=%lu\n", GetLastError()); rc = 2;
                    } else { printf("[OK] fingerprint added: %s\n", fp.Name); }
                }
            }
        } else if (!strcmp(argv[2], "match")) {
            HV_FINGERPRINT_MATCH match = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH, nullptr, 0, &match, sizeof(match), &ret, nullptr)) {
                printf("[ERRO] fingerprint match gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Fingerprint Match:\n  FingerprintIndex=%u Confidence=%u Timestamp=%llu\n",
                       match.FingerprintIndex, match.Confidence, match.Timestamp);
            }
        } else if (!strcmp(argv[2], "state")) {
            HV_FINGERPRINT_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] fingerprint state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Fingerprint State:\n  PatternCount=%u MatchCount=%u MatchesHead=%u MatchedCount=%u ThreatConf=%u\n",
                       state.PatternCount, state.MatchCount, state.MatchesHead, state.MatchedCount, state.LastThreatConfidence);
            }
        } else { printf("subcomando fingerprint invalido: %s\n", argv[2]); rc = 1; }
    }
    // Stage
    else if (!strcmp(sub, "stage")) {
        if (argc < 3) { printf("uso: hvctl tactical stage config|force|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "config")) {
            HV_STAGE_TRANSITION_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.WarmingThreshold = 20;
            cfg.ArmedThreshold = 40;
            cfg.ActiveThreshold = 60;
            cfg.LockdownThreshold = 80;
            cfg.RecoveryThreshold = 90;
            cfg.HysteresisPercent = 10;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_STAGE_CONFIG, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] stage config gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] stage config applied\n"); }
        } else if (!strcmp(argv[2], "force")) {
            if (argc < 4) { printf("uso: hvctl tactical stage force <DORMANT|WARMING|ARMED|ACTIVE|LOCKDOWN|RECOVERY>\n"); rc = 1; }
            else {
                uint32_t target = 0;
                if (!strcmp(argv[3], "DORMANT")) target = HV_STAGE_DORMANT;
                else if (!strcmp(argv[3], "WARMING")) target = HV_STAGE_WARMING;
                else if (!strcmp(argv[3], "ARMED")) target = HV_STAGE_ARMED;
                else if (!strcmp(argv[3], "ACTIVE")) target = HV_STAGE_ACTIVE;
                else if (!strcmp(argv[3], "LOCKDOWN")) target = HV_STAGE_LOCKDOWN;
                else if (!strcmp(argv[3], "RECOVERY")) target = HV_STAGE_RECOVERY;
                else { printf("stage invalido\n"); rc = 1; }
                if (!rc) {
                    HV_STAGE_TRANSITION t = {0};
                    t.Magic = HV_TACTICAL_MAGIC; t.Version = HV_TACTICAL_VERSION;
                    t.TargetStage = target; t.Force = TRUE;
                    if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_STAGE_TRANSITION, &t, sizeof(t), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] stage force gle=%lu\n", GetLastError()); rc = 2;
                    } else { printf("[OK] stage forced to %s\n", argv[3]); }
                }
            }
        } else if (!strcmp(argv[2], "state")) {
            HV_STAGE_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_STAGE_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] stage state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                const char* stages[] = {"DORMANT","WARMING","ARMED","ACTIVE","LOCKDOWN","RECOVERY"};
                printf("Stage State:\n  Magic=0x%08X Version=%u Current=%s Previous=%s Auto=%u\n",
                       state.Magic, state.Version, stages[state.CurrentStage], stages[state.PreviousStage], state.AutoTransitionEnabled);
                printf("  StageEnterTime=%llu\n", state.StageEnterTime);
                for (int i = 0; i < 6; i++) {
                    printf("  %s: TimeInStage=%llu Trigger=%u\n", stages[i], state.TimeInStageMs[i], state.TransitionTrigger[i]);
                }
            }
        } else { printf("subcomando stage invalido: %s\n", argv[2]); rc = 1; }
    }
    // Decoy
    else if (!strcmp(sub, "decoy")) {
        if (argc < 3) { printf("uso: hvctl tactical decoy deploy|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "deploy")) {
            HV_DECOY_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_TIMING;
            cfg.Intensity = argc >= 4 ? atoi(argv[3]) : 50;
            cfg.DurationMs = 5000;
            cfg.GeographicSpread = 2;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_DEPLOY_DECOYS, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] decoy deploy gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] decoys deployed\n"); }
        } else if (!strcmp(argv[2], "state")) {
            HV_DECOY_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_DECOY_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] decoy state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Decoy State:\n  ActiveCount=%u TotalDeployed=%llu\n", state.ActiveCount, state.TotalDeployed);
            }
        } else { printf("subcomando decoy invalido: %s\n", argv[2]); rc = 1; }
    }
    // FastPath
    else if (!strcmp(sub, "fastpath")) {
        if (argc < 3) { printf("uso: hvctl tactical fastpath stats|cmd <emergency|tactical|operational|diagnostic>\n"); rc = 1; }
        else if (!strcmp(argv[2], "stats")) {
            HV_FASTPATH_STATS stats = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FASTPATH_STATS, nullptr, 0, &stats, sizeof(stats), &ret, nullptr)) {
                printf("[ERRO] fastpath stats gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("FastPath Stats:\n");
                printf("  Total=%llu Emerg=%llu Tact=%llu Ops=%llu Diag=%llu Drop=%llu\n",
                       stats.TotalCommands, stats.EmergencyCommands, stats.TacticalCommands,
                       stats.OperationalCommands, stats.DiagnosticCommands, stats.DroppedCommands);
                printf("  QueueDepth=%u QueuePeak=%u AvgLat[0]=%llu MaxLat[0]=%llu\n",
                       stats.QueueDepth, stats.QueuePeak, stats.AvgLatencyUs[0], stats.MaxLatencyUs[0]);
            }
        } else if (!strcmp(argv[2], "cmd") && argc >= 4) {
            uint32_t cmd_type = !strcmp(argv[3], "emergency") ? TACTICAL_CMD_EMERGENCY :
                                !strcmp(argv[3], "tactical") ? TACTICAL_CMD_TACTICAL :
                                !strcmp(argv[3], "operational") ? TACTICAL_CMD_OPERATIONAL :
                                !strcmp(argv[3], "diagnostic") ? TACTICAL_CMD_DIAGNOSTIC : 0xFF;
            if (cmd_type != 0xFF) {
                HV_FASTPATH_CMD cmd = {0};
                cmd.Magic = HV_FASTPATH_CMD_MAGIC;
                cmd.Version = HV_TACTICAL_VERSION;
                cmd.Priority = cmd_type;
                cmd.Action = HV_FASTPATH_ACTION_NONE;
                if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_FASTPATH_CMD, &cmd, sizeof(cmd), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] fastpath cmd gle=%lu\n", GetLastError()); rc = 2;
                } else { printf("[OK] fastpath cmd %s sent\n", argv[3]); }
            } else { printf("tipo invalido: emergency|tactical|operational|diagnostic\n"); rc = 1; }
        } else { printf("subcomando fastpath invalido: %s\n", argv[2]); rc = 1; }
    }
    // Priority
    else if (!strcmp(sub, "priority")) {
        if (argc < 3) { printf("uso: hvctl tactical priority set|map\n"); rc = 1; }
        else { printf("[TODO] priority\n"); }
    }
    // State
    else if (!strcmp(sub, "state")) {
        PHV_TACTICAL_STATE pState = (PHV_TACTICAL_STATE)malloc(sizeof(HV_TACTICAL_STATE));
        if (!pState) { printf("[ERRO] malloc failed\n"); rc = 2; }
        else {
            memset(pState, 0, sizeof(HV_TACTICAL_STATE));
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_TACTICAL_STATE, nullptr, 0, pState, sizeof(HV_TACTICAL_STATE), &ret, nullptr)) {
                printf("[ERRO] tactical state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                HV_TACTICAL_STATE state = *pState;
                const char* stages[] = {"DORMANT","WARMING","ARMED","ACTIVE","LOCKDOWN","RECOVERY"};
                printf("=== TACTICAL STATE ===\n");
                printf("Scanner: Active=%u IntervalMs=%u Scans=%llu History=%u/%u Mask=0x%llX\n",
                       state.Scanner.Active, state.Scanner.IntervalMs, state.Scanner.TotalScans,
                       state.Scanner.HistoryCount, state.Scanner.HistoryHead, state.Scanner.MetricsMask);
                printf("Fingerprints: Patterns=%u Matches=%u Head=%u Matched=%u ThreatConf=%u\n",
                       state.Fingerprints.PatternCount, state.Fingerprints.MatchCount,
                       state.Fingerprints.MatchesHead, state.Fingerprints.MatchedCount,
                       state.Fingerprints.LastThreatConfidence);
                printf("Stage: %s (prev %s) Auto=%u EnterTime=%llu\n",
                       stages[state.Stage.CurrentStage], stages[state.Stage.PreviousStage],
                       state.Stage.AutoTransitionEnabled, state.Stage.StageEnterTime);
                printf("Decoys: Active=%u Total=%llu\n", state.Decoys.ActiveCount, state.Decoys.TotalDeployed);
                printf("FastPath: Total=%llu Q=%u/%u Emerg=%llu Tact=%llu Ops=%llu Diag=%llu Drop=%llu AvgLat[0]=%llu MaxLat[0]=%llu\n",
                       state.FastPath.TotalCommands, state.FastPath.QueueDepth, state.FastPath.QueuePeak,
                       state.FastPath.EmergencyCommands, state.FastPath.TacticalCommands,
                       state.FastPath.OperationalCommands, state.FastPath.DiagnosticCommands,
                       state.FastPath.DroppedCommands, state.FastPath.AvgLatencyUs[0], state.FastPath.MaxLatencyUs[0]);
            }
            free(pState);
        }
    }
    else {
        printf("subcomando tatico invalido: %s\n", sub); rc = 1;
    }

    CloseHandle(h); return rc;
}


int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hvctl start|stop|status|shadowtest|loadprofile <bin>|unloadprofile|smbiosscan|smbiosspoof [keep]|macspoof <sub>|disk...|net...\\n"); return 1; }
    if (!strcmp(argv[1], "netping")) {
        HANDLE ns = CreateFileW(NS_WIN32_NAME, GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (ns == INVALID_HANDLE_VALUE) {
            printf("[ERRO] netping CreateFile gle=%lu\n", GetLastError());
            return 2;
        }
        ULONG magic = 0;
        DWORD bytes = 0;
        BOOL ok = DeviceIoControl(ns, NS_IOCTL_PING, nullptr, 0,
            &magic, sizeof(magic), &bytes, nullptr);
        DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(ns);
        if (!ok || bytes != sizeof(magic) || magic != NS_PING_MAGIC) {
            printf("[ERRO] netping gle=%lu bytes=%lu magic=%08lx\n", error, bytes, magic);
            return 2;
        }
        printf("[OK] netping magic=0x%08lX bytes=%lu\n", magic, bytes);
        return 0;
    }
    if (!strncmp(argv[1], "disk", 4))
        return DiskCmd(argc, argv);
    if (!strcmp(argv[1], "macspoof"))
        return MacSpoofCmd(argc - 1, argv + 1);
    if (!strncmp(argv[1], "net", 3) || !strcmp(argv[1], "hookinstall") || !strcmp(argv[1], "hookremove") || !strcmp(argv[1], "hookstatus") || !strcmp(argv[1], "macscan") || !strcmp(argv[1], "macpatch") || !strcmp(argv[1], "blkdump") || !strcmp(argv[1], "physcan") || !strcmp(argv[1], "phyread") || !strcmp(argv[1], "phywrite") || !strcmp(argv[1], "vread") || !strcmp(argv[1], "ctxhunt") || !strcmp(argv[1], "ctxpatch") || !strcmp(argv[1], "p4trace"))
        return NetCmd(argc, argv);

    HANDLE h = CreateFileW(L"\\\\.\\HvCoreCtl", GENERIC_READ | GENERIC_WRITE,
                           0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        printf("ERRO HvCoreCtl gle=%lu (servico HvCore carregado? sc start HvCore)\n",
               GetLastError());
        return 1;
    }
    DWORD ret = 0;
    int rc = 0;

    if (!strcmp(argv[1], "start")) {
        if (DeviceIoControl(h, IOCTL_HV_START, nullptr, 0, nullptr, 0, &ret, nullptr))
            printf("[OK] hypervisor ON\n");
        else { printf("[ERRO] start gle=%lu (ver DbgPrint/kd)\n", GetLastError()); rc = 2; }
    } else if (!strcmp(argv[1], "stop")) {
        if (DeviceIoControl(h, IOCTL_HV_STOP, nullptr, 0, nullptr, 0, &ret, nullptr))
            printf("[OK] hypervisor OFF\n");
        else { printf("[ERRO] stop gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(argv[1], "status")) {
        HV_STATUS st = {};
        if (!DeviceIoControl(h, IOCTL_HV_STATUS, nullptr, 0, &st, sizeof(st), &ret, nullptr)) {
            printf("[ERRO] status gle=%lu\n", GetLastError()); rc = 2;
        } else {
            const char* names[] = { "Off", "Starting", "On", "Stopping" };
            printf("State=%s Cpus=%u Guest=%u VmxOn=%u\n",
                   names[st.State & 3], st.CpuCount, st.GuestCount, st.VmxOnCount);
            printf("LastStartStatus=0x%08X Vendor=%s\n", st.LastStartStatus,
                   st.Vendor == 1 ? "Intel(VT-x)" : st.Vendor == 2 ? "AMD(SVM)" : "?");
            for (uint32_t i = 0; i < st.CpuCount && i < HV_MAX_CPUS; i++) {
                if (st.WorkerCode[i] || st.LaunchError[i])
                    printf("  cpu%u worker=%u vmerr=0x%X\n",
                           i, st.WorkerCode[i], st.LaunchError[i]);
            }
            printf("Exits:");
            for (int i = 0; i < 64; i++) {
                if (!st.ExitCounts[i]) continue;
                const char* n = ReasonName(i);
                if (n) printf(" %s=%llu", n, st.ExitCounts[i]);
                else   printf(" r%d=%llu", i, st.ExitCounts[i]);
            }
            printf("\nTscOffset[cpu0..%u]:", st.CpuCount ? st.CpuCount - 1 : 0);
            for (uint32_t i = 0; i < st.CpuCount && i < 8; i++)
                printf(" %lld", st.TscOffset[i]);
            printf("%s\n", st.CpuCount > 8 ? " ..." : "");
            printf("BackendPages=%llu/%llu VmEntry=%llu VmExit=%llu Eject=%llu\n",
                   st.BackendPageAlloc, st.BackendPageFree,
                   st.VmEntryCount, st.VmExitCount, st.EjectCount);
        }
    } else if (!strcmp(argv[1], "shadowtest")) {
        HV_SHADOW_TEST_RESULT r = {};
        if (!DeviceIoControl(h, IOCTL_HV_SHADOW_TEST, nullptr, 0, &r, sizeof(r), &ret, nullptr)) {
            printf("[ERRO] shadowtest gle=%lu (hypervisor ON?)\n", GetLastError()); rc = 2;
        } else {
            bool pass = r.ReadMatchedDecoy == 1 && r.ExecMagic == 0xC0DE &&
                        r.ShadowSwaps == r.ShadowRestores && r.ShadowSwaps >= 2 &&
                        r.MsrMaskedMatch == 1 && r.MsrRestoredMatch == 1 &&
                        r.CpuidMaskedMatch == 1 && r.CpuidRestoredMatch == 1 &&
                        r.CpuidExitSeen == 1 && r.CpuidRuleApplied == 1;
            printf("decoy=%u magic=0x%X swaps=%llu restores=%llu msrMasked=%u msrRestored=%u\n",
                   r.ReadMatchedDecoy, r.ExecMagic, r.ShadowSwaps, r.ShadowRestores,
                   r.MsrMaskedMatch, r.MsrRestoredMatch);
            printf("cpuidMasked=%u cpuidRestored=%u\n",
                   r.CpuidMaskedMatch, r.CpuidRestoredMatch);
            printf("diag: bitmapArmed=%u msrpmPaOk=%u msrExits=%u cpuidExits=%u cpuidHits=%u\n",
                   r.MsrBitmapArmed, r.MsrpmPaOk, r.MsrExitSeen,
                   r.CpuidExitSeen, r.CpuidRuleApplied);
            printf(pass ? "[PASS] shadow read-decoy + exec-original + msr-spoof + cpuid-mask\n"
                        : "[FAIL] shadow invariante quebrada\n");
            if (!pass) rc = 3;
            }
            } else if (!strcmp(argv[1], "p3check")) {
            // P3: confirma MSRPM self-protect (VM_CR/VM_HSAVE_PA) em todos os vCPUs
            #pragma pack(push, 1)
            struct {
                uint32_t CpuCount;
                uint32_t VmCrArmed;
                uint32_t HsaveArmed;
                uint8_t  VmCrByte0;
                uint8_t  HsaveByte0;
                uint8_t  Reserved[2];
            } p3 = {};
            #pragma pack(pop)
            #define IOCTL_HV_P3CHECK CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA07, METHOD_BUFFERED, FILE_READ_DATA)
            if (!DeviceIoControl(h, IOCTL_HV_P3CHECK, nullptr, 0, &p3, sizeof(p3), &ret, nullptr)) {
                printf("[ERRO] p3check gle=%lu (hypervisor ON?)\n", GetLastError()); rc = 2;
            } else {
                bool ok = p3.CpuCount > 0 && p3.VmCrArmed == p3.CpuCount && p3.HsaveArmed == p3.CpuCount;
                printf("cpus=%u vmCrArmed=%u hsaveArmed=%u byte0[vmCr]=0x%02X byte0[hsave]=0x%02X\n",
                       p3.CpuCount, p3.VmCrArmed, p3.HsaveArmed, p3.VmCrByte0, p3.HsaveByte0);
                printf(ok ? "[PASS] self-protect MSRPM armado em todos os vCPUs\n"
                          : "[FAIL] self-protect incompleto\n");
                if (!ok) rc = 3;
            }
            } else if (!strcmp(argv[1], "pcicfg")) {
            // Est.1: dump PCI config header (BARs) — pcicfg <bus> <dev> <func> (decimal ou 0x)
            struct { uint32_t Bus, Dev, Func, Length; uint8_t Data[256]; } cfg = {};
            #define IOCTL_HV_PCI_CFG CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA08, METHOD_BUFFERED, FILE_READ_DATA)
            if (argc < 5) { printf("uso: hvctl pcicfg <bus> <dev> <func>\n"); rc = 1; }
            else {
                cfg.Bus = strtoul(argv[2], nullptr, 0);
                cfg.Dev = strtoul(argv[3], nullptr, 0);
                cfg.Func = strtoul(argv[4], nullptr, 0);
                cfg.Length = 64;
                if (!DeviceIoControl(h, IOCTL_HV_PCI_CFG, &cfg, sizeof(cfg), &cfg, sizeof(cfg), &ret, nullptr)) {
                    printf("[ERRO] pcicfg gle=%lu (hypervisor ON?)\n", GetLastError()); rc = 2;
                } else {
                    printf("VID=%02X%02X DID=%02X%02X len=%lu\n",
                           cfg.Data[1], cfg.Data[0], cfg.Data[3], cfg.Data[2], cfg.Length);
                    for (uint32_t i = 0; i < 6 && cfg.Length >= 0x10u + (i + 1u) * 4u; i++) {
                        uint32_t v; memcpy(&v, &cfg.Data[0x10 + i*4], 4);
                        if (!v || v == 0xFFFFFFFF) continue;
                        if (v & 1) {
                            printf("BAR%d IO    base=0x%08X\n", i, v & ~3u);
                        } else if (((v >> 1) & 3) == 2 && i < 5) {
                            uint32_t hi; memcpy(&hi, &cfg.Data[0x10 + (i+1)*4], 4);
                            printf("BAR%d MEM64 base=0x%llX\n", i,
                                   ((unsigned long long)hi << 32) | (v & ~0xFu)); i++;
                        } else {
                            printf("BAR%d MEM32 base=0x%08X\n", i, v & ~0xFu);
                        }
                    }
                }
            }
            } else if (!strcmp(argv[1], "mmiotrap")) {
            // Est.1/P1/P5d: mmiotrap <gpa_hex> [pages] [maxhits] [mode] — trap NPT
            // mode: 0=passthru, 1=emulate, 2=write_intercept, 3=read_intercept, 4=smbios_read_intercept
            #pragma pack(push, 1)
            struct { uint64_t Gpa; uint32_t Pages; uint32_t Mode; uint64_t MaxHits; } tr = {};
            #pragma pack(pop)
            #define IOCTL_HV_MMIO_TRAP_SET CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA09, METHOD_BUFFERED, FILE_WRITE_DATA)
            if (argc < 3) { printf("uso: hvctl mmiotrap <gpa_hex> [pages] [maxhits] [mode(0/1/2/3/4)]\n"); rc = 1; }
            else {
                tr.Gpa = _strtoui64(argv[2], nullptr, 16);
                tr.Pages = (argc > 3) ? strtoul(argv[3], nullptr, 0) : 1;
                tr.MaxHits = (argc > 4) ? _strtoui64(argv[4], nullptr, 0) : 100000;
                tr.Mode = (argc > 5) ? strtoul(argv[5], nullptr, 0) : 0;
                printf("[DBG] mmiotrap: sizeof(tr)=%zu Gpa=0x%llX Pages=%u Mode=%u MaxHits=%llu\n",
                       sizeof(tr), tr.Gpa, tr.Pages, tr.Mode, tr.MaxHits);
                if (!DeviceIoControl(h, IOCTL_HV_MMIO_TRAP_SET, &tr, sizeof(tr), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mmiotrap gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    const char* modeStr = (tr.Mode == 4) ? "SMBIOS_READ_INTERCEPT" : (tr.Mode == 3) ? "READ_INTERCEPT" : (tr.Mode == 2) ? "WRITE_INTERCEPT" : (tr.Mode ? "EMULATE" : "passthru");
                    printf("[OK] trap MMIO gpa=0x%llX pages=%lu maxHits=%llu mode=%s\n",
                           tr.Gpa, tr.Pages, tr.MaxHits, modeStr);
                }
            }
            } else if (!strcmp(argv[1], "mmioemul")) {
            // P1: mmioemul <gpa_hex> <off_hex> <hexbytes> — define range emulado (ex.: IDR 02AC3E02B650)
            struct { uint64_t Gpa; uint32_t Off; uint32_t Len; uint8_t Value[8]; } em = {};
            #define IOCTL_HV_MMIO_EMUL_SET CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0C, METHOD_BUFFERED, FILE_WRITE_DATA)
            if (argc < 5) { printf("uso: hvctl mmioemul <gpa_hex> <off_hex> <hexbytes>\n"); rc = 1; }
            else {
                em.Gpa = _strtoui64(argv[2], nullptr, 16);
                em.Off = strtoul(argv[3], nullptr, 16);
                const char* hex = argv[4];
                size_t hl = strlen(hex);
                if (!hl || hl > 16 || hl % 2) { printf("[ERRO] hexbytes invalido\n"); rc = 1; }
                else {
                    em.Len = (uint32_t)(hl / 2);
                    for (uint32_t i = 0; i < em.Len; i++) {
                        char b[3] = { hex[i*2], hex[i*2+1], 0 };
                        em.Value[i] = (uint8_t)strtoul(b, nullptr, 16);
                    }
                    if (!DeviceIoControl(h, IOCTL_HV_MMIO_EMUL_SET, &em, sizeof(em), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] mmioemul gle=%lu\n", GetLastError()); rc = 2;
                    } else {
                        printf("[OK] range emulado gpa=0x%llX off=0x%X len=%lu\n", em.Gpa, em.Off, em.Len);
                    }
                }
            }
            } else if (!strcmp(argv[1], "mmioun")) {
            // Est.1: mmioun <gpa_hex|all> — desarma trap (all = recovery total)
            #define IOCTL_HV_MMIO_TRAP_CLEAR CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0A, METHOD_BUFFERED, FILE_WRITE_DATA)
            if (argc < 3) { printf("uso: hvctl mmioun <gpa_hex|all>\n"); rc = 1; }
            else {
                uint64_t gpa = !strcmp(argv[2], "all") ? 0 : _strtoui64(argv[2], nullptr, 16);
                if (!DeviceIoControl(h, IOCTL_HV_MMIO_TRAP_CLEAR, &gpa, sizeof(gpa), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mmioun gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("[OK] trap MMIO desarmado (%s)\n", gpa ? argv[2] : "TODAS");
                }
            }
            } else if (!strcmp(argv[1], "mmiostat")) {
                        // Est.1: telemetria dos traps MMIO (hits, latência média/max em ciclos)
                        struct MMIO_R { uint64_t GpaBase; uint32_t Pages; uint32_t Active;
                                        uint32_t Mode; uint32_t _pad;
                                        uint64_t Hits, EmulatedHits, TotalCycles, MaxCycles, LastRip, LastGpa; };
                        struct { uint32_t Count; uint32_t _pad; MMIO_R R[4]; } st = {};
                        #define IOCTL_HV_MMIO_STAT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0B, METHOD_BUFFERED, FILE_READ_DATA)
                        if (!DeviceIoControl(h, IOCTL_HV_MMIO_STAT, nullptr, 0, &st, sizeof(st), &ret, nullptr)) {
                            printf("[ERRO] mmiostat gle=%lu (hypervisor ON?)\n", GetLastError()); rc = 2;
                        } else if (!st.Count) {
                            printf("sem regiões MMIO\n");
                        } else {
                            for (uint32_t i = 0; i < st.Count; i++) {
                                MMIO_R& r = st.R[i];
                                printf("gpa=0x%llX pages=%lu %s %s hits=%llu emul=%llu avg=%llu max=%llu ciclos\n",
                                       r.GpaBase, r.Pages,
                                       r.Active == 1 ? "ACTIVE" : (r.Active == 2 ? "DRAIN" : "disarm"),
                                       r.Mode ? "EMULATE" : "passthru",
                                       r.Hits, r.EmulatedHits, r.Hits ? r.TotalCycles / r.Hits : 0, r.MaxCycles);
                                if (r.LastGpa)
                                    printf("    last: rip=0x%llX gpa=0x%llX\n", r.LastRip, r.LastGpa);
                            }
                        }
                    } else if (!strcmp(argv[1], "physwrite")) {
                        // HvCore: physwrite <pa_hex> <hexbytes> — escreve bytes em endereço físico via NPT
                        #define IOCTL_HV_PHYS_WRITE CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0D, METHOD_BUFFERED, FILE_WRITE_DATA)
                        if (argc < 4) { printf("uso: hvctl physwrite <pa_hex> <hexbytes(2-512)>\n"); rc = 1; }
                        else {
                            uint64_t pa = _strtoui64(argv[2], nullptr, 16);
                            const char* hex = argv[3];
                            size_t hl = strlen(hex);
                            if (hl < 2 || hl > 512 || hl % 2) { printf("[ERRO] hexbytes invalido (2-512 chars, par)\n"); rc = 1; }
                            else {
                                #pragma pack(push, 1)
                                struct { uint64_t Pa; uint32_t Len; uint8_t Data[256]; } q = {};
                                #pragma pack(pop)
                                q.Pa = pa;
                                q.Len = (uint32_t)(hl / 2);
                                if (q.Len > 256) { printf("[ERRO] max 256 bytes por chamada\n"); rc = 1; }
                                else {
                                    for (uint32_t i = 0; i < q.Len; i++) {
                                        char b[3] = { hex[i*2], hex[i*2+1], 0 };
                                        q.Data[i] = (uint8_t)strtoul(b, nullptr, 16);
                                    }
                                    if (!DeviceIoControl(h, IOCTL_HV_PHYS_WRITE, &q, sizeof(q), nullptr, 0, &ret, nullptr)) {
                                        printf("[ERRO] physwrite gle=%lu\n", GetLastError()); rc = 2;
                                    } else {
                                        printf("[OK] physwrite PA=0x%llX len=%u\n", pa, q.Len);
                                    }
                                }
                            }
                        }
                    } else if (!strcmp(argv[1], "loadprofile")) {
        if (argc < 3) { printf("uso: hvctl loadprofile <arquivo.bin>\n"); rc = 1; }
        else {
            HANDLE f = CreateFileA(argv[2], GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE) { printf("[ERRO] arquivo gle=%lu\n", GetLastError()); rc = 2; }
            else {
                DWORD sz = GetFileSize(f, nullptr);
                if (sz != sizeof(HV_SHADOW_PROFILE)) {
                    printf("[ERRO] tamanho %lu != profile %zu\n", sz, sizeof(HV_SHADOW_PROFILE));
                    rc = 2;
                } else {
                    auto* prof = (HV_SHADOW_PROFILE*)malloc(sz);
                    DWORD rd = 0;
                    ReadFile(f, prof, sz, &rd, nullptr);
                    if (DeviceIoControl(h, IOCTL_HV_SHADOW_LOAD_PROFILE, prof, sz, nullptr, 0, &ret, nullptr))
                        printf("[OK] profile aplicado\n");
                    else { printf("[ERRO] loadprofile gle=%lu\n", GetLastError()); rc = 2; }
                    free(prof);
                }
                CloseHandle(f);
            }
        }
    } else if (!strcmp(argv[1], "unloadprofile")) {
        if (DeviceIoControl(h, IOCTL_HV_SHADOW_UNLOAD_PROFILE, nullptr, 0, nullptr, 0, &ret, nullptr))
            printf("[OK] profile removido\n");
        else { printf("[ERRO] unloadprofile gle=%lu\n", GetLastError()); rc = 2; }
    } else if (!strcmp(argv[1], "smbiosscan")) {
        HV_SMBIOS_INFO info = {};
        if (!DeviceIoControl(h, IOCTL_HV_SMBIOS_DISCOVER, nullptr, 0, &info, sizeof(info), &ret, nullptr)) {
            printf("[ERRO] smbiosscan gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("SMBIOS v%u anchor=0x%llX table=0x%llX len=%u structs=%u items=%u\n",
                   info.Version, info.AnchorGpa, info.TableGpa,
                   info.TableLength, info.StructCount, info.ItemCount);
            for (uint32_t i = 0; i < info.ItemCount; i++) {
                const auto& it = info.Items[i];
                char val[80];
                SmbiosPrintValue(it, val, sizeof(val));
                printf("  t%u %-12s gpa=0x%llX len=%2u \"%s\"\n",
                       it.StructType, SmbiosFieldName(it.Field),
                       it.Gpa, it.Length, val);
            }
        }
    } else if (!strcmp(argv[1], "smbiosspoof")) {
        bool keep = (argc >= 3 && !strcmp(argv[2], "keep"));
        HV_SMBIOS_INFO info = {};
        if (!DeviceIoControl(h, IOCTL_HV_SMBIOS_DISCOVER, nullptr, 0, &info, sizeof(info), &ret, nullptr)) {
            printf("[ERRO] discover gle=%lu\n", GetLastError()); rc = 2;
        } else {
            // Manifesto: SERIAL + UUID mascarados (mesmos tamanhos, decoy
            // seeded no kernel p/ bytes não mascarados lerem o original).
            HV_SHADOW_PROFILE prof = {};
            prof.Magic = HV_SHADOW_PROFILE_MAGIC;
            prof.Version = HV_SHADOW_PROFILE_VERSION;
            uint8_t masked[HV_SMBIOS_MAX_ITEMS][HV_SMBIOS_ITEM_VALUE_MAX];
            uint32_t maskedIdx[HV_SMBIOS_MAX_ITEMS];
            uint32_t nMasked = 0;
            for (uint32_t i = 0; i < info.ItemCount; i++) {
                const auto& it = info.Items[i];
                if (it.Field != HV_SMBIOS_FIELD_SERIAL &&
                    it.Field != HV_SMBIOS_FIELD_UUID)
                    continue;
                if (nMasked >= HV_SMBIOS_MAX_ITEMS) break;
                uint8_t* m = masked[nMasked];
                if (it.Field == HV_SMBIOS_FIELD_UUID) {
                    for (uint32_t j = 0; j < it.Length; j++) m[j] = (uint8_t)(0xA0 + j);
                } else {
                    for (uint32_t j = 0; j < it.Length; j++)
                        m[j] = isalnum(it.Value[j]) ? (uint8_t)'0' : it.Value[j];
                }
                // split por página (item pode cruzar boundary)
                uint64_t g = it.Gpa;
                uint32_t left = it.Length, src = 0;
                while (left) {
                    if (prof.SpoofCount >= HV_SHADOW_MAX_SPOOF) {
                        printf("[ERRO] SpoofCount estourou %u\n", HV_SHADOW_MAX_SPOOF);
                        rc = 2; break;
                    }
                    uint32_t off = (uint32_t)(g & 0xFFF);
                    uint32_t part = 0x1000 - off;
                    if (part > left) part = left;
                    if (part > HV_SPOOF_MASKED_DATA_MAX) part = HV_SPOOF_MASKED_DATA_MAX;
                    auto& e = prof.Spoof[prof.SpoofCount++];
                    e.Gpa = g & ~0xFFFULL;
                    e.Size = 0x1000;
                    e.Category = HV_SPOOF_CAT_SMBIOS;
                    e.Enabled = 1;
                    e.DataOffset = off;
                    e.DataLength = part;
                    memcpy(e.MaskedData, m + src, part);
                    src += part; g += part; left -= part;
                }
                if (rc) break;
                maskedIdx[nMasked] = i;
                nMasked++;
            }
            if (!rc && !nMasked) { printf("[ERRO] nenhum Serial/UUID descoberto\n"); rc = 4; }

            // baseline RSMB (probe Windows) antes do load
            uint32_t rsmbSz = 0;
            uint8_t* rsmb = RsmbRead(&rsmbSz);
            uint32_t baseFound = 0;
            if (!rc && rsmb) {
                for (uint32_t k = 0; k < nMasked; k++)
                    if (BufContains(rsmb, rsmbSz, info.Items[maskedIdx[k]].Value,
                                    info.Items[maskedIdx[k]].Length))
                        baseFound++;
                printf("RSMB baseline: %u/%u valores originais presentes\n", baseFound, nMasked);
            } else if (!rc) {
                printf("[AVISO] GetSystemFirmwareTable(RSMB) indisponivel gle=%lu\n", GetLastError());
            }

            if (!rc &&
                !DeviceIoControl(h, IOCTL_HV_SHADOW_LOAD_PROFILE, &prof, sizeof(prof),
                                 nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] loadprofile gle=%lu\n", GetLastError()); rc = 2;
            }

            if (!rc) {
                printf("[OK] profile SMBIOS aplicado: %u itens, %u spoof entries\n",
                       nMasked, prof.SpoofCount);
                uint32_t sz2 = 0;
                uint8_t* after = RsmbRead(&sz2);
                uint32_t origLeft = 0, maskSeen = 0;
                if (after) {
                    for (uint32_t k = 0; k < nMasked; k++) {
                        const auto& it = info.Items[maskedIdx[k]];
                        if (BufContains(after, sz2, it.Value, it.Length)) origLeft++;
                        if (BufContains(after, sz2, masked[k], it.Length)) maskSeen++;
                    }
                    printf("RSMB pos-load: originais=%u mascarados=%u (de %u)\n",
                           origLeft, maskSeen, nMasked);
                    if (origLeft == baseFound && baseFound > 0)
                        printf("[INFO] RSMB INALTERADO — Windows servindo copia "
                               "cacheada do boot; validar via probe fisico/WMI\n");
                    free(after);
                }
            }

            if (!rc && !keep) {
                if (!DeviceIoControl(h, IOCTL_HV_SHADOW_UNLOAD_PROFILE, nullptr, 0,
                                     nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] unloadprofile gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    uint32_t sz3 = 0;
                    uint8_t* rest = RsmbRead(&sz3);
                    uint32_t restFound = 0;
                    if (rest) {
                        for (uint32_t k = 0; k < nMasked; k++)
                            if (BufContains(rest, sz3, info.Items[maskedIdx[k]].Value,
                                            info.Items[maskedIdx[k]].Length))
                                restFound++;
                        free(rest);
                    }
                    bool pass = (restFound == baseFound);
                    printf("restore: %u/%u originais de volta — %s\n",
                           restFound, baseFound, pass ? "[PASS]" : "[FAIL]");
                    if (!pass) rc = 3;
                }
            } else if (!rc && keep) {
                printf("[KEEP] profile ativo — probes externos (WMI/fisico) agora; "
                       "reverta com: hvctl unloadprofile\n");
            }
            if (rsmb) free(rsmb);
        }
    } else if (!strcmp(argv[1], "hwdiag")) {
        // P5d: Hardware Self-Diagnostic - Run validation and get report
        HW_DIAG_HEALTH_REPORT report = {};
        if (!DeviceIoControl(h, IOCTL_HV_HW_DIAG_RUN, nullptr, 0,
                             &report, sizeof(report), &ret, nullptr)) {
            printf("[ERRO] hwdiag gle=%lu (hypervisor ON?)\\n", GetLastError()); rc = 2;
        } else {
            printf("=== Hardware Self-Diagnostic Report ===\n");
            printf("Magic: 0x%08X Version: %u\n", report.Magic, report.Version);
            printf("Timestamp: %llu\n", report.Timestamp);
            printf("\n--- Environment Integrity ---\n");
            printf("Is VM: %s\n", report.IsVm ? "YES (FAIL)" : "NO (OK - Bare Metal)");
            if (report.IsVm) {
                const char* vmNames[] = {"None", "VirtualBox", "VMware", "Hyper-V", "QEMU", "Unknown"};
                printf("VM Type: %s\n", report.VmType <= 5 ? vmNames[report.VmType] : "Unknown");
                printf("Evidence: %s\n", report.VmEvidence);
            }
            printf("\n--- Latency Benchmark ---\n");
            printf("Avg VM-Exit Latency: %llu cycles (max: %llu)\n", report.AvgVmExitLatency, report.MaxVmExitLatency);
            printf("Avg VM-Entry Latency: %llu cycles (max: %llu)\n", report.AvgVmEntryLatency, report.MaxVmEntryLatency);
            printf("Threshold: %llu cycles\n", report.LatencyThreshold);
            printf("Latency: %s\n", report.LatencyPass ? "[PASS]" : "[FAIL]");
            printf("\n--- Masking Validation ---\n");
            printf("CPUID Masking: %s\n", report.CpuidMaskingOk ? "[PASS]" : "[FAIL]");
            printf("MSR Masking: %s\n", report.MsrMaskingOk ? "[PASS]" : "[FAIL]");
            printf("CR Masking: %s\n", report.CrMaskingOk ? "[PASS]" : "[FAIL]");
            printf("\n--- Module Health ---\n");
            for (uint32_t i = 0; i < report.ModuleCount; i++) {
                const char* statusNames[] = {"OK", "WARNING", "FAIL", "NOT_INITIALIZED"};
                printf("  [%u] %s: %s (value=%llu, threshold=%llu) - %s\n",
                       i, report.Modules[i].Name,
                       statusNames[report.Modules[i].Status & 3],
                       report.Modules[i].Value, report.Modules[i].Threshold,
                       report.Modules[i].Details);
            }
            printf("\n--- Overall ---\n");
            const char* overallNames[] = {"HEALTHY", "DEGRADED", "FAIL_CLOSED"};
            printf("Status: %s\n", overallNames[report.OverallStatus & 3]);
            printf("Stealth Ready: %s\n", report.StealthReady ? "YES" : "NO");
            printf("Summary: %s\n", report.Summary);
            
            if (report.OverallStatus == 2) rc = 3; // FAIL_CLOSED
        }
    } else if (!strcmp(argv[1], "hwdiag-report")) {
        // P5d: Get last diagnostic report without re-running
        HW_DIAG_HEALTH_REPORT report = {};
        if (!DeviceIoControl(h, IOCTL_HV_HW_DIAG_GET_REPORT, nullptr, 0,
                             &report, sizeof(report), &ret, nullptr)) {
            printf("[ERRO] hwdiag-report gle=%lu\\n", GetLastError()); rc = 2;
        } else {
            printf("=== Hardware Self-Diagnostic Report (Cached) ===\n");
            printf("Magic: 0x%08X Version: %u\n", report.Magic, report.Version);
            printf("Timestamp: %llu\n", report.Timestamp);
            printf("\n--- Environment Integrity ---\n");
            printf("Is VM: %s\n", report.IsVm ? "YES (FAIL)" : "NO (OK - Bare Metal)");
            if (report.IsVm) {
                const char* vmNames[] = {"None", "VirtualBox", "VMware", "Hyper-V", "QEMU", "Unknown"};
                printf("VM Type: %s\n", report.VmType <= 5 ? vmNames[report.VmType] : "Unknown");
                printf("Evidence: %s\n", report.VmEvidence);
            }
            printf("\n--- Latency Benchmark ---\n");
            printf("Avg VM-Exit Latency: %llu cycles (max: %llu)\n", report.AvgVmExitLatency, report.MaxVmExitLatency);
            printf("Avg VM-Entry Latency: %llu cycles (max: %llu)\n", report.AvgVmEntryLatency, report.MaxVmEntryLatency);
            printf("Threshold: %llu cycles\n", report.LatencyThreshold);
            printf("Latency: %s\n", report.LatencyPass ? "[PASS]" : "[FAIL]");
            printf("\n--- Masking Validation ---\n");
            printf("CPUID Masking: %s\n", report.CpuidMaskingOk ? "[PASS]" : "[FAIL]");
            printf("MSR Masking: %s\n", report.MsrMaskingOk ? "[PASS]" : "[FAIL]");
            printf("CR Masking: %s\n", report.CrMaskingOk ? "[PASS]" : "[FAIL]");
            printf("\n--- Module Health ---\n");
            for (uint32_t i = 0; i < report.ModuleCount; i++) {
                const char* statusNames[] = {"OK", "WARNING", "FAIL", "NOT_INITIALIZED"};
                printf("  [%u] %s: %s (value=%llu, threshold=%llu) - %s\n",
                       i, report.Modules[i].Name,
                       statusNames[report.Modules[i].Status & 3],
                       report.Modules[i].Value, report.Modules[i].Threshold,
                       report.Modules[i].Details);
            }
            printf("\n--- Overall ---\n");
            const char* overallNames[] = {"HEALTHY", "DEGRADED", "FAIL_CLOSED"};
            printf("Status: %s\n", overallNames[report.OverallStatus & 3]);
            printf("Stealth Ready: %s\n", report.StealthReady ? "YES" : "NO");
            printf("Summary: %s\n", report.Summary);
        }
    } else if (!strcmp(argv[1], "stresstest")) {
        // P5d: Run stress test suite and display results
        printf("[INFO] Running stress test suite...\n");
        HV_STRESS_TEST_STATE state = {};
        if (!DeviceIoControl(h, IOCTL_HV_STRESS_TEST_RUN, nullptr, 0,
                             &state, sizeof(state), &ret, nullptr)) {
            printf("[ERRO] stresstest gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("=== Stress Test Results ===\n");
            printf("Running: %s\n", state.Running ? "YES" : "NO");
            printf("Active Tests: %u\n", state.ActiveTests);
            printf("Threats Detected: %u\n", state.ThreatsDetected);
            printf("Last Test: %llu\n", state.LastTestTimestamp);
            printf("Avg VM-Exit Latency: %llu cycles\n", state.AvgVmExitLatency);
            printf("Max VM-Exit Latency: %llu cycles\n", state.MaxVmExitLatency);
            printf("Cache Hit Latency: %llu cycles\n", state.CacheHitLatency);
            printf("Cache Miss Latency: %llu cycles\n", state.CacheMissLatency);
            printf("TSC Drift: %llu cycles\n", state.TscDrift);
            printf("Status: %s\n", state.StatusMessage);
            
            if (state.ThreatsDetected > 0) {
                printf("[WARNING] Threats detected! Consider increasing jitter buffer.\n");
                rc = 1;
            }
        }
    } else if (!strcmp(argv[1], "stresstest-state")) {
        // P5d: Get stress test state without running
        HV_STRESS_TEST_STATE state = {};
        if (!DeviceIoControl(h, IOCTL_HV_STRESS_TEST_GET_STATE, nullptr, 0,
                             &state, sizeof(state), &ret, nullptr)) {
            printf("[ERRO] stresstest-state gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("=== Stress Test State (Cached) ===\n");
            printf("Running: %s\n", state.Running ? "YES" : "NO");
            printf("Active Tests: %u\n", state.ActiveTests);
            printf("Threats Detected: %u\n", state.ThreatsDetected);
            printf("Last Test: %llu\n", state.LastTestTimestamp);
            printf("Avg VM-Exit Latency: %llu cycles\n", state.AvgVmExitLatency);
            printf("Max VM-Exit Latency: %llu cycles\n", state.MaxVmExitLatency);
            printf("Cache Hit Latency: %llu cycles\n", state.CacheHitLatency);
            printf("Cache Miss Latency: %llu cycles\n", state.CacheMissLatency);
            printf("TSC Drift: %llu cycles\n", state.TscDrift);
            printf("Status: %s\n", state.StatusMessage);
        }
    } else if (!strcmp(argv[1], "validation")) {
        // Sprint 22: Run full validation suite (profiling + stress + stealth audit)
        UINT32 jitterThreshold = 50; // default 50us
        if (argc >= 3) {
            jitterThreshold = (UINT32)atoi(argv[2]);
        }
        printf("[INFO] Running Sprint 22 Validation Suite (jitter threshold=%u us)...\n", jitterThreshold);
        
        HV_VALIDATION_CONFIG config = {};
        config.JitterThresholdUs = jitterThreshold;
        config.EnableProfiling = TRUE;
        config.EnableStressTest = TRUE;
        config.EnableStealthAudit = TRUE;
        config.StressDurationMs = 120000;
        config.WorkerCount = 4;
        
        HV_VALIDATION_REPORT report = {};
        if (!DeviceIoControl(h, IOCTL_HV_VALIDATION_RUN, &config, sizeof(config),
                             &report, sizeof(report), &ret, nullptr)) {
            printf("[ERRO] validation gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("=== Sprint 22 Validation Report ===\n");
            printf("Overall: %s\n", report.OverallPass ? "PASS" : "FAIL");
            printf("Summary: %s\n", report.Summary);
            printf("\n--- Stress Test ---\n");
            printf("  Iterations: %llu\n", report.StressResults.TotalIterations);
            printf("  Errors: %llu\n", report.StressResults.TotalErrors);
            printf("  Max Jitter: %llu us\n", report.StressResults.MaxJitterUs);
            printf("  P99 Jitter: %llu us\n", report.StressResults.P99JitterUs);
            printf("  Jitter Pass: %s\n", report.StressResults.JitterPass ? "YES" : "NO");
            printf("  Stability Pass: %s\n", report.StressResults.StabilityPass ? "YES" : "NO");
            printf("\n--- Stealth Audit ---\n");
            printf("  Code Regions Scanned: %u\n", report.StealthResults.CodeRegionsScanned);
            printf("  Suspicious Regions: %u\n", report.StealthResults.SuspiciousRegions);
            printf("  PCIe Devices Scanned: %u\n", report.StealthResults.PcieDevicesScanned);
            printf("  Devices With Holes: %u\n", report.StealthResults.DevicesWithHoles);
            printf("  Entropy Pass: %s\n", report.StealthResults.EntropyPass ? "YES" : "NO");
            printf("  PCI Masking Pass: %s\n", report.StealthResults.PciMaskingPass ? "YES" : "NO");
            printf("\n--- Profiling ---\n");
            printf("  Regions Profiled: %u\n", report.ProfileReport.TotalRegions);
            printf("  Samples Collected: %llu\n", report.ProfileReport.TotalSamples);
            printf("  %s\n", report.ProfileReport.Summary);
            
            if (!report.OverallPass) rc = 1;
        }
    } else if (!strcmp(argv[1], "profile")) {
        // Sprint 22: Profile control
        if (argc < 3) {
            printf("uso: hvctl profile start|stop|report\n"); rc = 1;
        } else if (!strcmp(argv[2], "start")) {
            printf("[INFO] Starting profiler...\n");
            if (!DeviceIoControl(h, IOCTL_HV_PROFILE_START, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] profile start gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Profiler started\n");
        } else if (!strcmp(argv[2], "stop")) {
            printf("[INFO] Stopping profiler...\n");
            if (!DeviceIoControl(h, IOCTL_HV_PROFILE_STOP, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] profile stop gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Profiler stopped\n");
        } else if (!strcmp(argv[2], "report")) {
            printf("[INFO] Getting profile report...\n");
            PROFILE_REPORT report = {};
            if (!DeviceIoControl(h, IOCTL_HV_PROFILE_GET_REPORT, nullptr, 0,
                                 &report, sizeof(report), &ret, nullptr)) {
                printf("[ERRO] profile report gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Profile Report ===\n");
                printf("Regions: %u\n", report.TotalRegions);
                printf("Samples: %llu\n", report.TotalSamples);
                printf("%s\n", report.Summary);
                for (UINT32 i = 0; i < report.TotalRegions; i++) {
                    if (report.Regions[i].Count > 0) {
                        UINT64 avg = report.Regions[i].SumCycles / report.Regions[i].Count;
                        printf("  Region %u (%s): count=%llu avg=%llu max=%llu\n",
                               report.Regions[i].RegionId, report.Regions[i].Name,
                               report.Regions[i].Count, avg, report.Regions[i].MaxCycles);
                    }
                }
            }
        } else {
            printf("uso: hvctl profile start|stop|report\n"); rc = 1;
        }
    } else if (!strcmp(argv[1], "stealth-audit")) {
        // Sprint 22: Stealth audit
        printf("[INFO] Running stealth audit...\n");
        STEALTH_AUDIT_RESULTS results = {};
        if (!DeviceIoControl(h, IOCTL_HV_STEALTH_AUDIT_RUN, nullptr, 0,
                             &results, sizeof(results), &ret, nullptr)) {
            printf("[ERRO] stealth-audit gle=%lu\n", GetLastError()); rc = 2;
        } else {
            printf("=== Stealth Audit Results ===\n");
            printf("Code Regions: %u, Suspicious: %u\n", results.CodeRegionsScanned, results.SuspiciousRegions);
            printf("PCIe Devices: %u, With Holes: %u\n", results.PcieDevicesScanned, results.DevicesWithHoles);
            printf("Entropy Pass: %s\n", results.EntropyPass ? "YES" : "NO");
            printf("PCI Masking Pass: %s\n", results.PciMaskingPass ? "YES" : "NO");
            printf("%s\n", results.Summary);
            if (!results.EntropyPass || !results.PciMaskingPass) rc = 1;
        }
    } else if (!strcmp(argv[1], "policy")) {
        // Sprint 23: Policy Engine control
        if (argc < 3) {
            printf("uso: hvctl policy get|set <profile>|thresholds|auto|recalibrate|history|decisions|throttle\n"); rc = 1;
        } else if (!strcmp(argv[2], "get")) {
            printf("[INFO] Getting policy state...\n");
            POLICY_ENGINE_CONTEXT state = {};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_STATE, nullptr, 0,
                                 &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] policy get gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Policy Engine State ===\n");
                printf("Enabled: %s\n", state.Enabled ? "YES" : "NO");
                printf("AutoMode: %s\n", state.AutoMode ? "YES" : "NO");
                printf("Active Profile: %d (%s)\n", state.ActiveProfile, 
                       state.ActiveProfile == 0 ? "ULTRA_STEALTH" :
                       state.ActiveProfile == 1 ? "HIGH_EVASION" :
                       state.ActiveProfile == 2 ? "EMERGENCY_COMBAT" :
                       state.ActiveProfile == 3 ? "BALANCED" :
                       state.ActiveProfile == 4 ? "PERFORMANCE" : "CUSTOM");
                printf("Profile Switches: %llu\n", state.ProfileSwitchCount);
                printf("Thresholds Calibrated: %s\n", state.Thresholds.Calibrated ? "YES" : "NO");
                printf("  Jitter: warn=%u throttle=%u critical=%u us\n",
                       state.Thresholds.JitterWarningUs, state.Thresholds.JitterThrottleUs, state.Thresholds.JitterCriticalUs);
                printf("  Cache: warn=%u throttle=%u\n",
                       state.Thresholds.CacheMissWarning, state.Thresholds.CacheMissThrottle);
                printf("  Entropy: warn=%u critical=%u\n",
                       state.Thresholds.EntropyWarning, state.Thresholds.EntropyCritical);
                printf("Sensors: Jitter=%llu us, CacheMiss=%u/1000, TLB=%u/1000, Entropy=%u, CPU=%u%%\n",
                       state.Sensors.MaxJitterUs, state.Sensors.L1MissRatePct, state.Sensors.TlbMissRatePct,
                       state.Sensors.EntropyScore, state.Sensors.CpuUtilizationPct);
                printf("Threats: Level=%u, MemScan=%s, Timing=%s\n",
                       state.Sensors.ThreatLevel,
                       state.Sensors.ActiveMemoryScan ? "YES" : "NO",
                       state.Sensors.ActiveTimingAttack ? "YES" : "NO");
                printf("Stats: Decisions=%llu, Auto=%llu, Throttle=%llu, Emergency=%llu, Calib=%llu\n",
                       state.TotalDecisions, state.AutoDecisions, state.ThrottleAdjustments,
                       state.EmergencyMutations, state.CalibrationCycles);
            }
        } else if (!strcmp(argv[2], "set")) {
            if (argc < 4) {
                printf("uso: hvctl policy set <profile|auto|thresholds|throttle> [args...]\n"); rc = 1;
            } else if (!strcmp(argv[3], "profile")) {
                if (argc < 5) {
                    printf("uso: hvctl policy set profile <ultra|high|emergency|balanced|performance>\n"); rc = 1;
                } else {
                    POLICY_OPERATIONAL_PROFILE profile = 0;
                    if (!strcmp(argv[4], "ultra")) profile = 0;
                    else if (!strcmp(argv[4], "high")) profile = 1;
                    else if (!strcmp(argv[4], "emergency")) profile = 2;
                    else if (!strcmp(argv[4], "balanced")) profile = 3;
                    else if (!strcmp(argv[4], "performance")) profile = 4;
                    else { printf("[ERRO] Unknown profile\n"); rc = 1; }
                    if (!rc) {
                        printf("[INFO] Setting profile to %s...\n", argv[4]);
                        if (!DeviceIoControl(h, IOCTL_HV_POLICY_SET_PROFILE, &profile, sizeof(profile),
                                             nullptr, 0, &ret, nullptr)) {
                            printf("[ERRO] policy set profile gle=%lu\n", GetLastError()); rc = 2;
                        } else printf("[OK] Profile set\n");
                    }
                }
            } else if (!strcmp(argv[3], "auto")) {
                if (argc < 5) {
                    printf("uso: hvctl policy set auto <on|off>\n"); rc = 1;
                } else {
                    BOOLEAN autoMode = !strcmp(argv[4], "on");
                    printf("[INFO] Setting auto mode to %s...\n", autoMode ? "ON" : "OFF");
                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_SET_AUTO_MODE, &autoMode, sizeof(autoMode),
                                         nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] policy set auto gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Auto mode set\n");
                }
            } else if (!strcmp(argv[3], "thresholds")) {
                // Simplified - would need full struct input
                printf("[INFO] Setting custom thresholds not implemented in CLI yet\n"); rc = 1;
            } else if (!strcmp(argv[3], "throttle")) {
                printf("[INFO] Setting throttle rule not implemented in CLI yet\n"); rc = 1;
            } else {
                printf("uso: hvctl policy set <profile|auto|thresholds|throttle>\n"); rc = 1;
            }
        } else if (!strcmp(argv[2], "recalibrate")) {
            printf("[INFO] Recalibrating thresholds...\n");
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_RECALIBRATE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] policy recalibrate gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Thresholds recalibrated\n");
        } else if (!strcmp(argv[2], "history")) {
            printf("[INFO] Getting decision history...\n");
            POLICY_DECISION_RECORD history[128] = {};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_HISTORY, nullptr, 0,
                                 history, sizeof(history), &ret, nullptr)) {
                printf("[ERRO] policy history gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Policy Decision History ===\n");
                UINT32 count = 0;
                // Parse count from first record or assume full
                for (UINT32 i = 0; i < 128 && history[i].Timestamp != 0; i++) {
                    printf("  [%llu] Source=%d %s->%s Trigger=%s Val=%u Thresh=%u Auto=%s Status=0x%08X\n",
                           history[i].Timestamp, history[i].Source,
                           history[i].PreviousProfile, history[i].NewProfile,
                           history[i].TriggerMetric, history[i].TriggerValue, history[i].ThresholdValue,
                           history[i].WasAutomatic ? "YES" : "NO", history[i].ResultStatus);
                    count++;
                }
                printf("Total: %u records\n", count);
            }
        } else if (!strcmp(argv[2], "decisions")) {
            printf("[INFO] Getting last decision...\n");
            HIC_POLICY_DECISION decision = {};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_DECISIONS, nullptr, 0,
                                 &decision, sizeof(decision), &ret, nullptr)) {
                printf("[ERRO] policy decisions gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Last Policy Decision ===\n");
                printf("ActionMask: 0x%08X\n", decision.ActionMask);
                printf("TargetProfile: %d\n", decision.TargetProfile);
                printf("ThrottleFactorPct: %u%%\n", decision.ThrottleFactorPct);
                printf("EmergencyPriority: %u\n", decision.EmergencyMutationPriority);
                printf("Timestamp: %llu\n", decision.DecisionTimestamp);
                printf("Reason: %s\n", decision.Reason);
            }
        } else if (!strcmp(argv[2], "throttle")) {
            if (argc < 4) {
                printf("uso: hvctl policy throttle get <target>\n"); rc = 1;
            } else if (!strcmp(argv[3], "get")) {
                if (argc < 5) {
                    printf("uso: hvctl policy throttle get <synthesis|remap|dma|identity|tpm|sev|comms|hotpatch>\n"); rc = 1;
                } else {
                    POLICY_THROTTLE_TARGET target = 0;
                    if (!strcmp(argv[4], "synthesis")) target = 0;
                    else if (!strcmp(argv[4], "remap")) target = 1;
                    else if (!strcmp(argv[4], "dma")) target = 2;
                    else if (!strcmp(argv[4], "identity")) target = 3;
                    else if (!strcmp(argv[4], "tpm")) target = 4;
                    else if (!strcmp(argv[4], "sev")) target = 5;
                    else if (!strcmp(argv[4], "comms")) target = 6;
                    else if (!strcmp(argv[4], "hotpatch")) target = 7;
                    else { printf("[ERRO] Unknown throttle target\n"); rc = 1; }
                    if (!rc) {
                        UINT32 inData[2] = { target, 0 };
                        UINT32 outData[2] = { 0, 0 };
                        if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_THROTTLE, inData, sizeof(inData),
                                             outData, sizeof(outData), &ret, nullptr)) {
                            printf("[ERRO] policy throttle get gle=%lu\n", GetLastError()); rc = 2;
                        } else {
                            printf("=== Throttle State ===\n");
                            printf("Target: %s\n", argv[4]);
                            printf("RateMultiplier: %.1fx\n", outData[0] / 10.0);
                            printf("CurrentRate: %u\n", outData[1]);
                        }
                    }
                }
            } else {
                printf("uso: hvctl policy throttle get <target>\n"); rc = 1;
            }
        } else if (!strcmp(argv[2], "smoothed")) {
            printf("[INFO] Getting smoothed metrics...\n");
            UINT64 metrics[5] = {0};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_SMOOTHED_METRICS, nullptr, 0,
                                 metrics, sizeof(metrics), &ret, nullptr)) {
                printf("[ERRO] policy smoothed gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Smoothed Metrics ===\n");
                printf("Avg Jitter: %llu us\n", metrics[0]);
                printf("Avg Cache Miss Rate: %llu/1000\n", metrics[1]);
                printf("Avg TLB Miss Rate: %llu/1000\n", metrics[2]);
                printf("Avg Entropy: %llu\n", metrics[3]);
                printf("Avg CPU: %llu%%\n", metrics[4]);
            }
        } else if (!strcmp(argv[2], "hysteresis")) {
            if (argc < 4) {
                printf("uso: hvctl policy hysteresis get|set <profile> <min_dwell_ms> <upgrade_hyst_pct> <downgrade_hyst_pct> <upgrade_window_ms> <downgrade_window_ms>\n"); rc = 1;
            } else if (!strcmp(argv[3], "get")) {
                POLICY_HYSTERESIS_STATE hyst = {};
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_HYSTERESIS_STATE, nullptr, 0,
                                     &hyst, sizeof(hyst), &ret, nullptr)) {
                    printf("[ERRO] hysteresis get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Hysteresis State ===\n");
                    printf("Current: %d, Target: %d, Confirmed: %d\n", hyst.CurrentProfile, hyst.TargetProfile, hyst.ConfirmedProfile);
                    printf("Upgrade Pending: %s, Downgrade Pending: %s\n", hyst.UpgradePending ? "YES" : "NO", hyst.DowngradePending ? "YES" : "NO");
                    printf("Time Above Threshold: %llu ms\n", hyst.TimeAboveThreshold);
                    printf("Time Below Threshold: %llu ms\n", hyst.TimeBelowThreshold);
                    printf("Consecutive High: %u, Low: %u\n", hyst.ConsecutiveHighSamples, hyst.ConsecutiveLowSamples);
                }
            } else if (!strcmp(argv[3], "set")) {
                if (argc < 10) {
                    printf("uso: hvctl policy hysteresis set <profile> <min_dwell_ms> <upgrade_hyst_pct> <downgrade_hyst_pct> <upgrade_window_ms> <downgrade_window_ms>\n"); rc = 1;
                } else {
                    POLICY_HYSTERESIS_CONFIG config = {};
                    config.ProfileId = atoi(argv[4]);
                    config.MinDwellTimeMs = atoi(argv[5]);
                    config.UpgradeHysteresisPct = atoi(argv[6]);
                    config.DowngradeHysteresisPct = atoi(argv[7]);
                    config.UpgradeTimeWindowMs = atoi(argv[8]);
                    config.DowngradeTimeWindowMs = atoi(argv[9]);
                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_SET_HYSTERESIS_CONFIG, &config, sizeof(config),
                                         nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] hysteresis set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Hysteresis config updated\n");
                }
            } else {
                printf("uso: hvctl policy hysteresis get|set ...\n"); rc = 1;
            }
        } else if (!strcmp(argv[2], "stability")) {
            if (argc < 4) {
                printf("uso: hvctl policy stability get|enter-safe|exit-safe\n"); rc = 1;
            } else if (!strcmp(argv[3], "get")) {
                POLICY_STABILITY_STATE state = {};
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_STABILITY_STATE, nullptr, 0,
                                     &state, sizeof(state), &ret, nullptr)) {
                    printf("[ERRO] stability get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Stability State ===\n");
                    printf("State: %d (%s)\n", state,
                           state == 0 ? "STABLE" :
                           state == 1 ? "DEGRADED" :
                           state == 2 ? "CRITICAL" : "SAFE_MODE");
                }
            } else if (!strcmp(argv[3], "enter-safe")) {
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENTER_SAFE_MODE, nullptr, 0,
                                     nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] enter-safe gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] SAFE MODE activated\n");
            } else if (!strcmp(argv[3], "exit-safe")) {
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_EXIT_SAFE_MODE, nullptr, 0,
                                     nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] exit-safe gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] SAFE MODE exited\n");
            } else {
                printf("uso: hvctl policy stability get|enter-safe|exit-safe\n"); rc = 1;
            }
        } else if (!strcmp(argv[2], "command")) {
            if (argc < 4) {
                printf("uso: hvctl policy command verify|execute|sign|tunnel <on|off>|logging <on|off> [key] | get-log|clear-log\n"); rc = 1;
            } else if (!strcmp(argv[3], "verify")) {
                printf("[INFO] Command verify - provide signed command structure\n");
            } else if (!strcmp(argv[3], "execute")) {
                printf("[INFO] Command execute - provide signed command structure\n");
            } else if (!strcmp(argv[3], "sign")) {
                printf("[INFO] Command sign - provide type and payload\n");
            } else if (!strcmp(argv[3], "tunnel")) {
                if (argc < 5) {
                    printf("uso: hvctl policy command tunnel <on|off>\n"); rc = 1;
                } else {
                    BOOLEAN enable = !strcmp(argv[4], "on");
                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENABLE_TUNNEL, &enable, sizeof(enable),
                                         nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] tunnel %s gle=%lu\n", enable ? "on" : "off", GetLastError()); rc = 2;
                    } else printf("[OK] Command tunnel %s\n", enable ? "ENABLED" : "DISABLED");
                }
            } else if (!strcmp(argv[3], "logging")) {
                if (argc < 5) {
                    printf("uso: hvctl policy command logging <on|off> [key_hex]\n"); rc = 1;
                } else {
                    BOOLEAN enable = !strcmp(argv[4], "on");
                    UINT8 key[32] = {0};
                    if (argc >= 6) {
                        // Parse hex key
                        for (int i = 0; i < 32 && i*2+1 < (int)strlen(argv[5]); i++) {
                            char b[3] = {argv[5][i*2], argv[5][i*2+1], 0};
                            key[i] = (UINT8)strtoul(b, nullptr, 16);
                        }
                    }
                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENABLE_LOGGING, key, enable ? 32 : 0,
                                         nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] logging %s gle=%lu\n", enable ? "on" : "off", GetLastError()); rc = 2;
                    } else printf("[OK] Encrypted decision logging %s\n", enable ? "ENABLED" : "DISABLED");
                }
            } else if (!strcmp(argv[3], "get-log")) {
                if (argc < 5) {
                    printf("uso: hvctl policy command get-log <max_entries>\n"); rc = 1;
                } else {
                    UINT32 maxEntries = atoi(argv[4]);
                    POLICY_DECISION_LOG_ENTRY* entries = (POLICY_DECISION_LOG_ENTRY*)malloc(sizeof(POLICY_DECISION_LOG_ENTRY) * maxEntries);
                    if (!entries) { printf("[ERRO] OOM\n"); rc = 2; }
                    else {
                        if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_DECISION_LOG, &maxEntries, sizeof(maxEntries),
                                             entries, sizeof(POLICY_DECISION_LOG_ENTRY) * maxEntries, &ret, nullptr)) {
                            printf("[ERRO] get-log gle=%lu\n", GetLastError()); rc = 2;
                        } else {
                            printf("=== Decision Log (newest first) ===\n");
                            for (UINT32 i = 0; i < maxEntries; i++) {
                                if (entries[i].Timestamp == 0) break;
                                printf("  [%llu] Source=%d %d->%d Trigger=%s Val=%u Thresh=%u Auto=%s Status=0x%08X\n",
                                       entries[i].Timestamp, entries[i].Source,
                                       entries[i].PreviousProfile, entries[i].NewProfile,
                                       entries[i].TriggerMetric, entries[i].TriggerValue, entries[i].ThresholdValue,
                                       entries[i].WasAutomatic ? "YES" : "NO", entries[i].ResultStatus);
                            }
                        }
                        free(entries);
                    }
                }
            } else if (!strcmp(argv[3], "clear-log")) {
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_CLEAR_LOG, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] clear-log gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Decision log cleared\n");
            } else {
                printf("uso: hvctl policy command verify|execute|sign|tunnel <on|off>|logging <on|off> [key] | get-log|clear-log\n"); rc = 1;
            }
        } else {
            printf("uso: hvctl policy command verify|execute|sign|tunnel <on|off>|logging <on|off> [key] | get-log|clear-log\n"); rc = 1;
        }
    } else if (!strcmp(argv[2], "mission")) {
        // Sprint 25: Mission context commands
        if (argc < 4) {
            printf("uso: hvctl policy mission set <idle|preparing|active_spoofing|high_threat|evading|extracting|cleanup> [mission_id] [description]\n");
            printf("     hvctl policy mission get\n");
            printf("     hvctl policy mission orch\n");
            printf("     hvctl policy mission sync <on|off> [window_ms]\n");
            printf("     hvctl policy mission window\n");
            printf("     hvctl policy mission proactive <on|off> [cooldown_ms]\n");
            printf("     hvctl policy mission preemptive <stealth|evasion|decoy|extract>\n");
            printf("     hvctl policy mission decoy config <on|off> [interval_ms] [intensity] [timing|memory|network|cache]\n");
            printf("     hvctl policy mission decoy gen <timing|memory|network|cache>\n");
            printf("     hvctl policy mission attest initiate|respond|verify\n");
            printf("     hvctl policy mission mirror <on|off> [interval_ms]\n");
            printf("     hvctl policy mission push-state\n");
            rc = 1;
        } else if (!strcmp(argv[3], "set")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission set <idle|preparing|active_spoofing|high_threat|evading|extracting|cleanup> [mission_id] [description]\n"); rc = 1;
            } else {
                POLICY_MISSION_STATE state = POLICY_MISSION_IDLE;
                if (!strcmp(argv[4], "idle")) state = POLICY_MISSION_IDLE;
                else if (!strcmp(argv[4], "preparing")) state = POLICY_MISSION_PREPARING;
                else if (!strcmp(argv[4], "active_spoofing")) state = POLICY_MISSION_ACTIVE_SPOOFING;
                else if (!strcmp(argv[4], "high_threat")) state = POLICY_MISSION_HIGH_THREAT;
                else if (!strcmp(argv[4], "evading")) state = POLICY_MISSION_EVADING;
                else if (!strcmp(argv[4], "extracting")) state = POLICY_MISSION_EXTRACTING;
                else if (!strcmp(argv[4], "cleanup")) state = POLICY_MISSION_CLEANUP;
                else { printf("Invalid mission state\n"); rc = 1; }

                const char* missionId = argc >= 6 ? argv[5] : "";
                const char* desc = argc >= 7 ? argv[6] : "";

                if (!DeviceIoControl(h, IOCTL_HV_POLICY_SET_MISSION_STATE, &state, sizeof(state) + strlen(missionId) + 1 + strlen(desc) + 1, nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mission set gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Mission state set to %s\n", argv[4]);
            }
        } else if (!strcmp(argv[3], "get")) {
            POLICY_MISSION_CONFIG config = {};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_MISSION_STATE, nullptr, 0, &config, sizeof(config), &ret, nullptr)) {
                printf("[ERRO] mission get gle=%lu\n", GetLastError()); rc = 2;
            } else {
                const char* stateNames[] = {"IDLE", "PREPARING", "ACTIVE_SPOOFING", "HIGH_THREAT", "EVADING", "EXTRACTING", "CLEANUP"};
                printf("=== Mission State ===\n");
                printf("State: %s (%d)\n", stateNames[config.State], config.State);
                printf("Mission ID: %s\n", config.MissionId);
                printf("Description: %s\n", config.Description);
                printf("Accept Higher Jitter: %s\n", config.AcceptHigherJitter ? "YES" : "NO");
                printf("Prioritize Mutation: %s\n", config.PrioritizeMutation ? "YES" : "NO");
                printf("Prioritize Identity Rotation: %s\n", config.PrioritizeIdentityRotation ? "YES" : "NO");
                printf("Enable Decoy Patterns: %s\n", config.EnableDecoyPatterns ? "YES" : "NO");
                printf("Enable Proactive Mutation: %s\n", config.EnableProactiveMutation ? "YES" : "NO");
                printf("Synchronize With Comms: %s\n", config.SynchronizeWithComms ? "YES" : "NO");
                printf("Max Allowed Jitter: %u us\n", config.MaxAllowedJitterUs);
                printf("Max CPU: %u%%\n", config.MaxCpuPercent);
                printf("Mutation Sync Interval: %u ms\n", config.MutationSyncIntervalMs);
                printf("Decoy Interval: %u ms\n", config.DecoysGenerated);
            }
        } else if (!strcmp(argv[3], "orch")) {
            POLICY_MISSION_ORCHESTRATION orch = {};
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_MISSION_ORCH, nullptr, 0, &orch, sizeof(orch), &ret, nullptr)) {
                printf("[ERRO] mission orch gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Mission Orchestration ===\n");
                printf("Current State: %d\n", orch.CurrentMission.State);
                printf("Transition Pending: %s\n", orch.MissionTransitionPending ? "YES" : "NO");
                printf("Mutation Sync Enabled: %s\n", orch.MutationCommsSyncEnabled ? "YES" : "NO");
                printf("Mutation Window: %llu - %llu (%u ms)\n", orch.NextMutationWindowStart, orch.NextMutationWindowEnd, orch.MutationWindowDurationMs);
                printf("Proactive Defense: %s (Cooldown: %u ms)\n", orch.ProactiveDefenseEnabled ? "YES" : "NO", orch.PreemptiveCooldownMs);
                printf("Decoy Config: %s (Interval: %u ms, Intensity: %u)\n", orch.DecoyConfig.Enabled ? "YES" : "NO", orch.DecoyConfig.IntervalMs, orch.DecoyConfig.DecoyIntensity);
                printf("Decoys Generated: %u\n", orch.DecoysGenerated);
                printf("Attestation Valid: %s\n", orch.Attestation.AttestationValid ? "YES" : "NO");
                printf("State Mirroring: %s (Interval: %u ms)\n", orch.StateMirroringEnabled ? "YES" : "NO", orch.MirrorIntervalMs);
            }
        } else if (!strcmp(argv[3], "sync")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission sync <on|off> [window_ms]\n"); rc = 1;
            } else {
                BOOLEAN enable = !strcmp(argv[4], "on");
                UINT32 windowMs = argc >= 6 ? atoi(argv[5]) : 1000;
                struct { BOOLEAN enable; UINT32 windowMs; } payload = {enable, windowMs};
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENABLE_MUTATION_SYNC, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mission sync gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Mutation-Comms sync %s\n", enable ? "ENABLED" : "DISABLED");
            }
        } else if (!strcmp(argv[3], "window")) {
            UINT64 start, end; UINT32 duration;
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_GET_MUTATION_WINDOW, nullptr, 0, &start, sizeof(start), &ret, nullptr) ||
                !DeviceIoControl(h, IOCTL_HV_POLICY_GET_MUTATION_WINDOW, nullptr, 0, &end, sizeof(end), &ret, nullptr) ||
                !DeviceIoControl(h, IOCTL_HV_POLICY_GET_MUTATION_WINDOW, nullptr, 0, &duration, sizeof(duration), &ret, nullptr)) {
                printf("[ERRO] mission window gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Mutation Window ===\n");
                printf("Start: %llu\n", start);
                printf("End: %llu\n", end);
                printf("Duration: %u ms\n", duration);
            }
        } else if (!strcmp(argv[3], "proactive")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission proactive <on|off> [cooldown_ms]\n"); rc = 1;
            } else {
                BOOLEAN enable = !strcmp(argv[4], "on");
                UINT32 cooldown = argc >= 6 ? atoi(argv[5]) : 60000;
                struct { BOOLEAN enable; UINT32 cooldown; } payload = {enable, cooldown};
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENABLE_PROACTIVE_DEF, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mission proactive gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Proactive defense %s\n", enable ? "ENABLED" : "DISABLED");
            }
        } else if (!strcmp(argv[3], "preemptive")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission preemptive <stealth|evasion|decoy|extract>\n"); rc = 1;
            } else {
                POLICY_PREEMPTIVE_SEQUENCE seq = PREEMPTIVE_NONE;
                if (!strcmp(argv[4], "stealth")) seq = PREEMPTIVE_STEALTH_SEQ;
                else if (!strcmp(argv[4], "evasion")) seq = PREEMPTIVE_EVASION_SEQ;
                else if (!strcmp(argv[4], "decoy")) seq = PREEMPTIVE_DECOY_SEQ;
                else if (!strcmp(argv[4], "extract")) seq = PREEMPTIVE_EXTRACT_SEQ;
                else { printf("Invalid sequence\n"); rc = 1; }

                if (!DeviceIoControl(h, IOCTL_HV_POLICY_TRIGGER_PREEMPTIVE, &seq, sizeof(seq), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mission preemptive gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Preemptive sequence %s triggered\n", argv[4]);
            }
        } else if (!strcmp(argv[3], "decoy")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission decoy config <on|off> [interval_ms] [intensity] <timing|memory|network|cache>\n");
                printf("     hvctl policy mission decoy gen <timing|memory|network|cache>\n"); rc = 1;
            } else if (!strcmp(argv[4], "config")) {
                if (argc < 7) {
                    printf("uso: hvctl policy mission decoy config <on|off> [interval_ms] [intensity] <timing|memory|network|cache>\n"); rc = 1;
                } else {
                    BOOLEAN enable = !strcmp(argv[5], "on");
                    UINT32 interval = argc >= 7 ? atoi(argv[6]) : 1000;
                    UINT32 intensity = argc >= 8 ? atoi(argv[7]) : 50;
                    POLICY_DECOY_TYPE type = POLICY_DECOY_TIMING;
                    if (!strcmp(argv[7], "memory")) type = POLICY_DECOY_MEMORY;
                    else if (!strcmp(argv[7], "network")) type = POLICY_DECOY_NETWORK;
                    else if (!strcmp(argv[7], "cache")) type = POLICY_DECOY_CACHE;
                    else type = POLICY_DECOY_TIMING;

                    struct { BOOLEAN enable; UINT32 interval; UINT32 intensity; POLICY_DECOY_TYPE type; } payload = {enable, interval, intensity, type};
                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_CONFIGURE_DECOY, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] mission decoy config gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Decoy config updated\n");
                }
            } else if (!strcmp(argv[4], "gen")) {
                if (argc < 6) {
                    printf("uso: hvctl policy mission decoy gen <timing|memory|network|cache>\n"); rc = 1;
                } else {
                    POLICY_DECOY_TYPE type = POLICY_DECOY_TIMING;
                    if (!strcmp(argv[5], "memory")) type = POLICY_DECOY_MEMORY;
                    else if (!strcmp(argv[5], "network")) type = POLICY_DECOY_NETWORK;
                    else if (!strcmp(argv[5], "cache")) type = POLICY_DECOY_CACHE;
                    else type = POLICY_DECOY_TIMING;

                    if (!DeviceIoControl(h, IOCTL_HV_POLICY_GENERATE_DECOY, &type, sizeof(type), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] mission decoy gen gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Decoy generated\n");
                }
            }
        } else if (!strcmp(argv[3], "attest")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission attest initiate|respond|verify\n"); rc = 1;
            } else if (!strcmp(argv[4], "initiate")) {
                // Would need client pubkey/nonce - placeholder
                printf("[INFO] Attestation initiate - requires client pubkey/nonce\n");
            } else if (!strcmp(argv[4], "verify")) {
                BOOLEAN valid = FALSE;
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_VERIFY_ATTESTATION, nullptr, 0, &valid, sizeof(valid), &ret, nullptr)) {
                    printf("[ERRO] mission attest verify gle=%lu\n", GetLastError()); rc = 2;
                } else printf("Attestation: %s\n", valid ? "VALID" : "INVALID");
            }
        } else if (!strcmp(argv[3], "mirror")) {
            if (argc < 5) {
                printf("uso: hvctl policy mission mirror <on|off> [interval_ms]\n"); rc = 1;
            } else {
                BOOLEAN enable = !strcmp(argv[4], "on");
                UINT32 interval = argc >= 6 ? atoi(argv[5]) : 1000;
                struct { BOOLEAN enable; UINT32 interval; } payload = {enable, interval};
                if (!DeviceIoControl(h, IOCTL_HV_POLICY_ENABLE_STATE_MIRROR, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] mission mirror gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] State mirroring %s\n", enable ? "ENABLED" : "DISABLED");
            }
        } else if (!strcmp(argv[3], "push-state")) {
            if (!DeviceIoControl(h, IOCTL_HV_POLICY_PUSH_STATE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] mission push-state gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] State pushed to client\n");
        }
    } else if (!strcmp(argv[2], "instinct")) {
        // Sprint 26: Instinctive Response Layer
        if (argc < 4) {
            printf("uso: hvctl instinct assessment|history|reflex|amr|decoy|danger|state|stats|reflex-mode|heal|calibrate|check-mission\n"); rc = 1;
        } else if (!strcmp(argv[3], "assessment")) {
            INSTINCT_DANGER_ASSESSMENT assessment = {};
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_ASSESSMENT, nullptr, 0, &assessment, sizeof(assessment), &ret, nullptr)) {
                printf("[ERRO] instinct assessment gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Instinct Danger Assessment ===\n");
                printf("Danger Level: %s (%u)\n", 
                       assessment.DangerLevel == 0 ? "NONE" :
                       assessment.DangerLevel == 1 ? "LOW" :
                       assessment.DangerLevel == 2 ? "ELEVATED" :
                       assessment.DangerLevel == 3 ? "CRITICAL" : "EXISTENTIAL",
                       assessment.DangerScore);
                printf("Active Vectors: 0x%X\n", assessment.ActiveVectors);
                printf("Primary Vector: 0x%X\n", assessment.PrimaryVector);
                printf("Recommended Reflex: 0x%X\n", assessment.RecommendedReflex);
                printf("Confidence: %u%%\n", assessment.Confidence);
                printf("Immediate Reflex: %s\n", assessment.ImmediateReflexRequired ? "YES" : "NO");
                printf("Summary: %s\n", assessment.Summary);
            }
        } else if (!strcmp(argv[3], "history")) {
            printf("[INFO] Danger history - not yet implemented\n");
        } else if (!strcmp(argv[3], "reflex")) {
            if (argc < 5) {
                printf("uso: hvctl instinct reflex <sanitize|ultra_stealth|emergency_mutate|lockdown|rotate_id|rotate_keys|silence_comms|rollback|decoy_flood|hide_hv|safe_fallback>\n"); rc = 1;
            } else {
                INSTINCT_REFLEX_ACTION action = 0;
                if (!strcmp(argv[4], "sanitize")) action = 1 << 0;
                else if (!strcmp(argv[4], "ultra_stealth")) action = 1 << 1;
                else if (!strcmp(argv[4], "emergency_mutate")) action = 1 << 2;
                else if (!strcmp(argv[4], "lockdown")) action = 1 << 3;
                else if (!strcmp(argv[4], "rotate_id")) action = 1 << 4;
                else if (!strcmp(argv[4], "rotate_keys")) action = 1 << 5;
                else if (!strcmp(argv[4], "silence_comms")) action = 1 << 6;
                else if (!strcmp(argv[4], "rollback")) action = 1 << 7;
                else if (!strcmp(argv[4], "decoy_flood")) action = 1 << 8;
                else if (!strcmp(argv[4], "hide_hv")) action = 1 << 9;
                else if (!strcmp(argv[4], "safe_fallback")) action = 1 << 10;
                else { printf("Invalid reflex action\n"); rc = 1; }

                struct { INSTINCT_REFLEX_ACTION action; INSTINCT_THREAT_VECTOR vector; char reason[128]; } payload = {action, 0xFFFFFFFF, "Manual trigger"};
                strncpy(payload.reason, argc >= 6 ? argv[5] : "Manual CLI trigger", 127);
                
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_EXECUTE_REFLEX, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] instinct reflex gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Reflex executed\n");
            }
        } else if (!strcmp(argv[3], "amr")) {
            if (argc < 5) {
                printf("uso: hvctl instinct amr get|set <interval_ms> <aggressiveness>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_AMR_STATE state = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_AMR_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                    printf("[ERRO] instinct amr get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== AMR State ===\n");
                    printf("Current Interval: %u ms\n", state.CurrentIntervalMs);
                    printf("Rate Multiplier: %.2fx\n", state.CurrentRateMultiplier / 1000.0);
                    printf("Last Danger Level: %u\n", state.LastDangerLevel);
                    printf("Mutations/Min: %u\n", state.MutationsLastMinute);
                    printf("CPU Utilization: %u%%\n", state.CpuUtilizationPercent);
                }
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 7) {
                    printf("uso: hvctl instinct amr set <interval_ms> <aggressiveness> <cpu_budget_pct>\n"); rc = 1;
                } else {
                    INSTINCT_AMR_CONFIG config = {};
                    config.BaseMutationIntervalMs = atoi(argv[5]);
                    config.AggressivenessFactor = atoi(argv[6]);
                    config.CpuBudgetPercent = atoi(argv[7]);
                    config.MinMutationIntervalMs = 5000;
                    config.MaxMutationIntervalMs = 120000;
                    config.EnableAutoTune = TRUE;
                    
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_AMR_CONFIG, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] instinct amr set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] AMR config updated\n");
                }
            }
        } else if (!strcmp(argv[3], "decoy")) {
            if (argc < 5) {
                printf("uso: hvctl instinct decoy config <type> <intensity> <interval_ms>\n"); rc = 1;
            } else if (!strcmp(argv[4], "config")) {
                if (argc < 8) {
                    printf("uso: hvctl instinct decoy config <timing|memory|network|cache> <intensity> <interval_ms> <danger_mult1> <danger_mult2> <danger_mult3> <danger_mult4>\n"); rc = 1;
                } else {
                    POLICY_DECOY_TYPE type = POLICY_DECOY_TIMING;
                    if (!strcmp(argv[5], "memory")) type = POLICY_DECOY_MEMORY;
                    else if (!strcmp(argv[5], "network")) type = POLICY_DECOY_NETWORK;
                    else if (!strcmp(argv[5], "cache")) type = POLICY_DECOY_CACHE;
                    
                    struct { POLICY_DECOY_TYPE type; UINT32 intensity; UINT32 interval; UINT32 mult[5]; } payload = {type, (UINT32)atoi(argv[6]), (UINT32)atoi(argv[7]), {0}};
                    payload.mult[0] = 0;
                    payload.mult[1] = argc >= 8 ? atoi(argv[8]) : 50;
                    payload.mult[2] = argc >= 9 ? atoi(argv[9]) : 100;
                    payload.mult[3] = argc >= 10 ? atoi(argv[10]) : 200;
                    payload.mult[4] = argc >= 11 ? atoi(argv[11]) : 300;
                    
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_CONFIGURE_DECOY, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] instinct decoy config gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Decoy config updated\n");
                }
            } else if (!strcmp(argv[4], "gen")) {
                if (argc < 6) {
                    printf("uso: hvctl instinct decoy gen <timing|memory|network|cache> <danger_level>\n"); rc = 1;
                } else {
                    POLICY_DECOY_TYPE type = POLICY_DECOY_TIMING;
                    if (!strcmp(argv[5], "memory")) type = POLICY_DECOY_MEMORY;
                    else if (!strcmp(argv[5], "network")) type = POLICY_DECOY_NETWORK;
                    else if (!strcmp(argv[5], "cache")) type = POLICY_DECOY_CACHE;
                    
                    INSTINCT_DANGER_LEVEL level = atoi(argv[6]);
                    
                    struct { POLICY_DECOY_TYPE type; INSTINCT_DANGER_LEVEL level; } payload = {type, level};
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GENERATE_DECOY, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] instinct decoy gen gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Decoy generated\n");
                }
            }
        } else if (!strcmp(argv[3], "state")) {
            INSTINCT_ENGINE_CONTEXT state = {};
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] instinct state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Instinct Engine State ===\n");
                printf("Enabled: %s\n", state.Enabled ? "YES" : "NO");
                printf("Reflex Mode: %s\n", state.ReflexModeEnabled ? "YES" : "NO");
                printf("Safe Fallback: %s\n", state.SafeFallbackActive ? "YES" : "NO");
                printf("Current Danger: %u (%s)\n", state.CurrentAssessment.DangerScore,
                       state.CurrentAssessment.DangerLevel == 0 ? "NONE" :
                       state.CurrentAssessment.DangerLevel == 1 ? "LOW" :
                       state.CurrentAssessment.DangerLevel == 2 ? "ELEVATED" :
                       state.CurrentAssessment.DangerLevel == 3 ? "CRITICAL" : "EXISTENTIAL");
                printf("Active Vectors: 0x%X\n", state.CurrentAssessment.ActiveVectors);
                printf("Reflex Rules: %u\n", state.ReflexRuleCount);
                printf("Total Reflexes: %llu\n", state.TotalReflexesExecuted);
                printf("Critical Events: %llu\n", state.CriticalDangerEvents);
                printf("Existential Events: %llu\n", state.ExistentialDangerEvents);
                printf("AMR Interval: %u ms (%.2fx)\n", state.AmrState.CurrentIntervalMs, state.AmrState.CurrentRateMultiplier / 1000.0);
                printf("Self-Healing: %s (Count=%u)\n", state.SelfHealingTriggered ? "TRIGGERED" : "IDLE", state.HealingCount);
            }
        } else if (!strcmp(argv[3], "stats")) {
            INSTINCT_ENGINE_CONTEXT state = {};
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_STATS, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] instinct stats gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Instinct Statistics ===\n");
                printf("Total Assessments: %llu\n", state.TotalDangerAssessments);
                printf("Total Reflexes: %llu\n", state.TotalReflexesExecuted);
                printf("Critical Events: %llu\n", state.CriticalDangerEvents);
                printf("Existential Events: %llu\n", state.ExistentialDangerEvents);
            }
        } else if (!strcmp(argv[3], "reflex-mode")) {
            if (argc < 5) {
                printf("uso: hvctl instinct reflex-mode <on|off>\n"); rc = 1;
            } else {
                BOOLEAN enable = !strcmp(argv[4], "on");
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_ENABLE_REFLEX, &enable, sizeof(enable), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] instinct reflex-mode gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Reflex mode %s\n", enable ? "ENABLED" : "DISABLED");
            }
        } else if (!strcmp(argv[3], "heal")) {
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_TRIGGER_HEALING, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] instinct heal gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Self-healing triggered\n");
        } else if (!strcmp(argv[3], "calibrate")) {
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_AUTO_CALIBRATE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] instinct calibrate gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Auto-calibration completed\n");
        } else if (!strcmp(argv[3], "check-mission")) {
            if (argc < 5) {
                printf("uso: hvctl instinct check-mission <client_mission_state>\n"); rc = 1;
            } else {
                POLICY_MISSION_STATE clientMission = atoi(argv[4]);
                struct { POLICY_MISSION_STATE clientMission; } payload = {clientMission};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_CHECK_MISSION_MISMATCH, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] instinct check-mission gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Mission mismatch check completed\n");
            }
        } else if (!strcmp(argv[3], "damping")) {
            if (argc < 4) {
                printf("uso: hvctl instinct damping get|set <from_level> <to_level> <s_curve> <dampen_pct> <min_interval> <max_interval>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_DAMPING_STATE_DATA state = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_DAMPING_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                    printf("[ERRO] damping get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Damping State ===\n");
                    printf("Current Level: %d\n", state.CurrentDangerLevel);
                    printf("Transition Active: %s\n", state.TransitionActive ? "YES" : "NO");
                    printf("Progress: %.2f%%\n", state.TransitionProgress * 100.0);
                    printf("Effective Rate: %.2fx\n", state.EffectiveRateMultiplier / 1000.0);
                }
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 11) {
                    printf("uso: hvctl instinct damping set <from_level> <to_level> <s_curve> <dampen_pct> <min_interval> <max_interval>\n"); rc = 1;
                } else {
                    INSTINCT_DAMPING_CONFIG config = {};
                    config.FromLevel = atoi(argv[5]);
                    config.ToLevel = atoi(argv[6]);
                    config.UseSCurve = atoi(argv[7]);
                    config.DampenPercentage = atoi(argv[8]);
                    config.MinTransitionIntervalMs = atoi(argv[9]);
                    config.MaxTransitionIntervalMs = atoi(argv[10]);
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_DAMPING_CONFIG, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] damping set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Damping config updated\n");
                }
            }
        } else if (!strcmp(argv[3], "proportionality")) {
            if (argc < 4) {
                printf("uso: hvctl instinct proportionality get|set <level> <allow_emergency> <allow_lockdown> <allow_identity> <allow_comms> <allow_rollback> <allow_decoy>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_PROPORTIONALITY_MAP map = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_PROPORTIONALITY, nullptr, 0, &map, sizeof(map), &ret, nullptr)) {
                    printf("[ERRO] proportionality get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Proportionality Map (Level %d) ===\n", map.DangerLevel);
                    printf("Emergency Mutate: %s\n", map.AllowEmergencyMutate ? "YES" : "NO");
                    printf("Ultra Stealth: %s\n", map.AllowUltraStealth ? "YES" : "NO");
                    printf("Lockdown: %s\n", map.AllowLockdown ? "YES" : "NO");
                    printf("Identity Rotation: %s\n", map.AllowIdentityRotation ? "YES" : "NO");
                    printf("Comms Silence: %s\n", map.AllowCommsSilence ? "YES" : "NO");
                    printf("Emergency Rollback: %s\n", map.AllowEmergencyRollback ? "YES" : "NO");
                    printf("Decoy Flood: %s\n", map.AllowDecoyFlood ? "YES" : "NO");
                }
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 12) {
                    printf("uso: hvctl instinct proportionality set <level> <allow_emergency> <allow_lockdown> <allow_identity> <allow_comms> <allow_rollback> <allow_decoy>\n"); rc = 1;
                } else {
                    INSTINCT_PROPORTIONALITY_MAP map = {};
                    map.DangerLevel = atoi(argv[5]);
                    map.AllowEmergencyMutate = atoi(argv[6]);
                    map.AllowUltraStealth = atoi(argv[7]);
                    map.AllowLockdown = atoi(argv[8]);
                    map.AllowIdentityRotation = atoi(argv[9]);
                    map.AllowCommsSilence = atoi(argv[10]);
                    map.AllowEmergencyRollback = atoi(argv[11]);
                    map.AllowDecoyFlood = argc >= 13 ? atoi(argv[12]) : 1;
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_PROPORTIONALITY, &map, sizeof(map), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] proportionality set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Proportionality map updated\n");
                }
            }
        } else if (!strcmp(argv[3], "cooldown")) {
            if (argc < 4) {
                printf("uso: hvctl instinct cooldown get|set <action> <cooldown_ms> <max_per_min> <enable>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                // Use GetCooldownState which returns array
                printf("[INFO] Use specific IOCTL for cooldown state\n"); rc = 2;
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 9) {
                    printf("uso: hvctl instinct cooldown set <action> <cooldown_ms> <max_per_min> <enable>\n"); rc = 1;
                } else {
                    INSTINCT_COOLDOWN_CONFIG config = {};
                    config.Action = atoi(argv[5]);
                    config.CooldownMs = atoi(argv[6]);
                    config.MaxExecutionsPerMinute = atoi(argv[7]);
                    config.Enabled = atoi(argv[8]);
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_COOLDOWN_CONFIG, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] cooldown set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Cooldown config updated\n");
                }
            }
        } else if (!strcmp(argv[3], "aog")) {
            if (argc < 4) {
                printf("uso: hvctl instinct aog get|set <max_transitions> <window_ms> <enable> <threshold>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_AOG_STATE state = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_AOG_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                    printf("[ERRO] aog get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Anti-Oscillation Guard ===\n");
                    printf("Transitions Last Window: %u\n", state.TransitionsInWindow);
                    printf("Window Start: %llu\n", state.WindowStartTime);
                    printf("Last Transition: %llu\n", state.LastTransitionTime);
                    printf("Oscillation Detected: %s\n", state.OscillationDetected ? "YES" : "NO");
                    printf("Suppressed Transitions: %u\n", state.SuppressedTransitions);
                }
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 9) {
                    printf("uso: hvctl instinct aog set <max_transitions> <window_ms> <enable> <threshold>\n"); rc = 1;
                } else {
                    INSTINCT_AOG_CONFIG config = {};
                    config.MaxTransitionsPerWindow = atoi(argv[5]);
                    config.WindowDurationMs = atoi(argv[6]);
                    config.Enabled = atoi(argv[7]);
                    config.OscillationThreshold = atoi(argv[8]);
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_AOG_CONFIG, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] aog set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] AOG config updated\n");
                }
            }
        } else if (!strcmp(argv[3], "budget")) {
            if (argc < 4) {
                printf("uso: hvctl instinct budget get|set <category> <max_percent> <max_per_sec> <enable>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                printf("[INFO] Use specific IOCTL for budget state\n"); rc = 2;
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 9) {
                    printf("uso: hvctl instinct budget set <category> <max_percent> <max_per_sec> <enable>\n"); rc = 1;
                } else {
                    INSTINCT_BUDGET_CONFIG config = {};
                    config.Category = atoi(argv[5]);
                    config.MaxBudgetPercent = atoi(argv[6]);
                    config.MaxPerSecond = atoi(argv[7]);
                    config.Enabled = atoi(argv[8]);
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_BUDGET_CONFIG, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] budget set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Budget config updated\n");
                }
            }
        } else if (!strcmp(argv[3], "shadow")) {
            if (argc < 4) {
                printf("uso: hvctl instinct shadow test|result|mode <on|off>\n"); rc = 1;
            } else if (!strcmp(argv[4], "test")) {
                if (argc < 6) {
                    printf("uso: hvctl instinct shadow test <action> <duration_ms> <intensity>\n"); rc = 1;
                } else {
                    INSTINCT_SHADOW_TEST_REQUEST req = {};
                    req.Action = atoi(argv[5]);
                    req.TestDurationMs = atoi(argv[6]);
                    req.Intensity = atoi(argv[7]);
                    INSTINCT_SHADOW_TEST_RESULT result = {};
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SHADOW_TEST, &req, sizeof(req), &result, sizeof(result), &ret, nullptr)) {
                        printf("[ERRO] shadow test gle=%lu\n", GetLastError()); rc = 2;
                    } else {
                        printf("=== Shadow Test Result ===\n");
                        printf("Success: %s\n", result.Success ? "YES" : "NO");
                        printf("Estimated Jitter: %llu us\n", result.EstimatedJitterUs);
                        printf("Estimated CPU: %llu%%\n", result.EstimatedCpuPercent);
                        printf("Budget OK: %s\n", result.BudgetWithinLimit ? "YES" : "NO");
                        printf("Safe to Apply: %s\n", result.SafeToApply ? "YES" : "NO");
                    }
                }
            } else if (!strcmp(argv[4], "result")) {
                INSTINCT_SHADOW_TEST_RESULT result = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_SHADOW_RESULT, nullptr, 0, &result, sizeof(result), &ret, nullptr)) {
                    printf("[ERRO] shadow result gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Last Shadow Test Result ===\n");
                    printf("Success: %s\n", result.Success ? "YES" : "NO");
                    printf("Estimated Jitter: %llu us\n", result.EstimatedJitterUs);
                    printf("Estimated CPU: %llu%%\n", result.EstimatedCpuPercent);
                    printf("Budget OK: %s\n", result.BudgetWithinLimit ? "YES" : "NO");
                    printf("Safe to Apply: %s\n", result.SafeToApply ? "YES" : "NO");
                }
            } else if (!strcmp(argv[4], "mode")) {
                if (argc < 6) {
                    printf("uso: hvctl instinct shadow mode <on|off>\n"); rc = 1;
                } else {
                    BOOLEAN enable = !strcmp(argv[5], "on");
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_ENABLE_SHADOW_MODE, &enable, sizeof(enable), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] shadow mode gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Shadow mode %s\n", enable ? "ENABLED" : "DISABLED");
                }
            }
        } else if (!strcmp(argv[3], "telemetry-filter")) {
            if (argc < 4) {
                printf("uso: hvctl instinct telemetry-filter get|set <metric> <enabled> <min> <max> <window> <weight>\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_TELEMETRY_FILTER_CONFIG config = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_TELEMETRY_FILTER, nullptr, 0, &config, sizeof(config), &ret, nullptr)) {
                    printf("[ERRO] telemetry-filter get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Telemetry Filter ===\n");
                    printf("Enabled: %s\n", config.Enabled ? "YES" : "NO");
                    printf("Min Threshold: %llu\n", config.MinThreshold);
                    printf("Max Threshold: %llu\n", config.MaxThreshold);
                    printf("Window Size: %u\n", config.WindowSize);
                    printf("Weight: %u\n", config.Weight);
                }
            } else if (!strcmp(argv[4], "set")) {
                if (argc < 11) {
                    printf("uso: hvctl instinct telemetry-filter set <metric> <enabled> <min> <max> <window> <weight>\n"); rc = 1;
                } else {
                    INSTINCT_TELEMETRY_FILTER_CONFIG config = {};
                    config.MetricIndex = atoi(argv[5]);
                    config.Enabled = atoi(argv[6]);
                    config.MinThreshold = atoll(argv[7]);
                    config.MaxThreshold = atoll(argv[8]);
                    config.WindowSize = atoi(argv[9]);
                    config.Weight = atoi(argv[10]);
                    if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_SET_TELEMETRY_FILTER, &config, sizeof(config), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] telemetry-filter set gle=%lu\n", GetLastError()); rc = 2;
                    } else printf("[OK] Telemetry filter updated\n");
                }
            }
        } else if (!strcmp(argv[3], "regulation")) {
            if (argc < 4) {
                printf("uso: hvctl instinct regulation get|stats\n"); rc = 1;
            } else if (!strcmp(argv[4], "get")) {
                INSTINCT_REGULATION_STATE state = {};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_REGULATION_STATS, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                    printf("[ERRO] regulation get gle=%lu\n", GetLastError()); rc = 2;
                } else {
                    printf("=== Regulation State ===\n");
                    printf("Damping: %s\n", state.DampingActive ? "ACTIVE" : "IDLE");
                    printf("AOG: %s\n", state.AogActive ? "ACTIVE" : "IDLE");
                    printf("Budget OK: %s\n", state.BudgetOk ? "YES" : "NO");
                    printf("Cooldown Active: %s\n", state.CooldownActive ? "YES" : "NO");
                    printf("Shadow Mode: %s\n", state.ShadowModeEnabled ? "ENABLED" : "DISABLED");
                }
            } else if (!strcmp(argv[4], "stats")) {
                printf("[INFO] Use specific IOCTL for regulation stats\n"); rc = 2;
            }
        } else if (!strcmp(argv[3], "stats")) {
            INSTINCT_ENGINE_CONTEXT state = {};
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_GET_STATS, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] instinct stats gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("=== Instinct Statistics ===\n");
                printf("Total Assessments: %llu\n", state.TotalDangerAssessments);
                printf("Total Reflexes: %llu\n", state.TotalReflexesExecuted);
                printf("Critical Events: %llu\n", state.CriticalDangerEvents);
                printf("Existential Events: %llu\n", state.ExistentialDangerEvents);
            }
        } else if (!strcmp(argv[3], "reflex-mode")) {
            if (argc < 5) {
                printf("uso: hvctl instinct reflex-mode <on|off>\n"); rc = 1;
            } else {
                BOOLEAN enable = !strcmp(argv[4], "on");
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_ENABLE_REFLEX, &enable, sizeof(enable), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] instinct reflex-mode gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Reflex mode %s\n", enable ? "ENABLED" : "DISABLED");
            }
        } else if (!strcmp(argv[3], "heal")) {
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_TRIGGER_HEALING, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] instinct heal gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Self-healing triggered\n");
        } else if (!strcmp(argv[3], "calibrate")) {
            if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_AUTO_CALIBRATE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] instinct calibrate gle=%lu\n", GetLastError()); rc = 2;
            } else printf("[OK] Auto-calibration completed\n");
        } else if (!strcmp(argv[3], "check-mission")) {
            if (argc < 5) {
                printf("uso: hvctl instinct check-mission <client_mission_state>\n"); rc = 1;
            } else {
                POLICY_MISSION_STATE clientMission = atoi(argv[4]);
                struct { POLICY_MISSION_STATE clientMission; } payload = {clientMission};
                if (!DeviceIoControl(h, IOCTL_HV_INSTINCT_CHECK_MISSION_MISMATCH, &payload, sizeof(payload), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] instinct check-mission gle=%lu\n", GetLastError()); rc = 2;
                } else printf("[OK] Mission mismatch check completed\n");
            }
        }
    } else {
        printf("uso: hvctl start|stop|status|shadowtest|loadprofile <bin>|unloadprofile|smbiosscan|smbiosspoof [keep]|hwdiag|hwdiag-report\n");
        printf("     hvctl diskscan [drive]|diskspoof <serial>|diskoff|diskstatus\n");
        printf("     hvctl validation [jitter_us] | profile start|stop|report | stealth-audit\n");
        printf("     hvctl policy get|set <profile|auto|thresholds|throttle>|recalibrate|history|decisions|throttle\n"); rc = 1;
    }
    CloseHandle(h);
    return rc;
}
