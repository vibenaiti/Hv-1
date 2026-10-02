// ============================================================================
// hv_chaos_engine.h — Chaos Engine
// 4 attack vectors (timing/memory/profile/composite), Evasion Score >0.8
// ============================================================================
#ifndef HV_CHAOS_ENGINE_H
#define HV_CHAOS_ENGINE_H

#include "core/hvcore_types.h"
#include "hvdef.h"

// ============================================================================
// Chaos Engine Constants
// ============================================================================
#define HV_CHAOS_MAGIC        0x4348414F  // 'CHAO'
#define HV_CHAOS_VERSION      1

// Attack Vectors
#define HV_CHAOS_VECTOR_TIMING        0
#define HV_CHAOS_VECTOR_MEMORY        1
#define HV_CHAOS_VECTOR_PROFILE       2
#define HV_CHAOS_VECTOR_COMPOSITE     3
#define HV_CHAOS_VECTOR_MAX           4

// Chaos State
typedef enum _HV_CHAOS_STATE {
    HV_CHAOS_INACTIVE      = 0,
    HV_CHAOS_RUNNING       = 1,
    HV_CHAOS_ANALYZING     = 2,
    HV_CHAOS_REPORTING     = 3,
} HV_CHAOS_STATE;

// Attack Configuration
typedef struct _HV_CHAOS_ATTACK_CONFIG {
    UINT32 Vector;
    UINT32 Intensity;           // 0-100
    UINT32 DurationMs;
    UINT32 FrequencyMs;         // Attack frequency
    UINT32 TargetCpuMask;       // CPUs to target
    UINT32 Reserved;
} HV_CHAOS_ATTACK_CONFIG, *PHV_CHAOS_ATTACK_CONFIG;

// Chaos Statistics
typedef struct _HV_CHAOS_STATS {
    UINT32 Magic;
    UINT32 Version;
    HV_CHAOS_STATE State;
    UINT64 TotalAttacks;
    UINT64 TimingAttacks;
    UINT64 MemoryAttacks;
    UINT64 ProfileAttacks;
    UINT64 CompositeAttacks;
    UINT64 EvasionScore;        // 0-1000 (0.0-1.0 scaled)
    UINT64 ThrottleTransitions;
    UINT64 MemoryDetectionRate;
    UINT64 ProfileSwitches;
    UINT64 DecoyDeployments;
    UINT64 MutationEvents;
    UINT64 LatencySpikes;
    UINT64 DetectionEvents;
} HV_CHAOS_STATS, *PHV_CHAOS_STATS;

// ============================================================================
// Chaos Engine State
// ============================================================================
typedef struct _HV_CHAOS_ENGINE_STATE {
    UINT32 Magic;
    UINT32 Version;
    HV_CHAOS_STATE State;
    HV_CHAOS_ATTACK_CONFIG ActiveAttack;
    UINT64 AttackStartTime;
    UINT64 AttackEndTime;
    UINT32 ActiveVector;
    UINT32 AttackIntensity;
    UINT32 TargetCpuMask;
    UINT32 AttackDurationMs;
    KSPIN_LOCK Lock;
} HV_CHAOS_ENGINE_STATE, *PHV_CHAOS_ENGINE_STATE;

// ============================================================================
// Chaos Engine API
// ============================================================================
NTSTATUS HvChaosEngineGlobalInit(VOID);
VOID HvChaosEngineGlobalCleanup(VOID);
NTSTATUS HvChaosEngineStart(const HV_CHAOS_ATTACK_CONFIG* config);
VOID HvChaosEngineStop(VOID);
VOID HvChaosEngineGetStats(PHV_CHAOS_STATS out);
VOID HvChaosEngineGetState(PHV_CHAOS_ENGINE_STATE out);

// Attack Vectors
VOID HvChaosLaunchTimingAttack(PVCPU vcpu, UINT32 intensity, UINT32 durationMs);
VOID HvChaosLaunchMemoryAttack(PVCPU vcpu, UINT32 intensity, UINT32 durationMs);
VOID HvChaosLaunchProfileAttack(PVCPU vcpu, UINT32 intensity, UINT32 durationMs);
VOID HvChaosLaunchCompositeAttack(PVCPU vcpu, UINT32 intensity, UINT32 durationMs);

// Reporting
VOID HvChaosEngineReportTelemetry(VOID);
VOID HvChaosEngineGenerateReport(VOID);

#endif // HV_CHAOS_ENGINE_H