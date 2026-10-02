// ============================================================================
// hv_etw_evasion.h — Sprint 12: ETW & Kernel Debugger Evasion
// ETW provider masking, debugger detection, timer masking
// ============================================================================
#pragma once
#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// ETW Evasion Configuration
// ============================================================================
#define HIC_ETW_MAX_PROVIDERS        64
#define HIC_ETW_MAX_ENABLE_CALLBACKS 16

typedef enum _HIC_ETW_ACTION {
    HIC_ETW_ACTION_BLOCK       = 0,  // Block provider enable
    HIC_ETW_ACTION_SUPPRESS    = 1,  // Suppress events (drop silently)
    HIC_ETW_ACTION_REDIRECT    = 2,  // Redirect to null logger
    HIC_ETW_ACTION_SPOOF       = 3
} HIC_ETW_ACTION;

typedef struct _HIC_ETW_PROVIDER_CONFIG {
    GUID ProviderGuid;
    HIC_ETW_ACTION Action;
    BOOLEAN MatchAnyKeyword;
    UINT64 MatchAllKeywords;
    UCHAR Level;
    BOOLEAN Enabled;
} HIC_ETW_PROVIDER_CONFIG, *PHIC_ETW_PROVIDER_CONFIG;

// ============================================================================
// Kernel Debugger Detection
// ============================================================================
typedef enum _HIC_DEBUGGER_TYPE {
    HIC_DEBUGGER_NONE           = 0,
    HIC_DEBUGGER_KDNET          = 1,  // Kernel Debugging over Network
    HIC_DEBUGGER_WINDBG_LOCAL   = 2,  // Local WinDbg (COM/USB)
    HIC_DEBUGGER_KD_COM         = 3,  // Serial KD
    HIC_DEBUGGER_KD_1394        = 4,  // FireWire KD
    HIC_DEBUGGER_HYPERVISOR     = 5,  // Hyper-V debugger
    HIC_DEBUGGER_UNKNOWN        = 0xFF
} HIC_DEBUGGER_TYPE;

typedef struct _HIC_DEBUGGER_STATE {
    HIC_DEBUGGER_TYPE Type;
    BOOLEAN Active;
    BOOLEAN BreakInPending;
    UINT64 KdVersionBlock;
    UINT64 KdpTimeSlipDpc;
    UINT64 KdDebuggerDataBlock;
    CHAR TransportName[64];
    UINT32 Port;
    BOOLEAN EncryptionEnabled;
} HIC_DEBUGGER_STATE, *PHIC_DEBUGGER_STATE;

typedef enum _HIC_DEBUGGER_MITIGATION {
    HIC_DEBUGGER_MITIGATE_NONE           = 0,
    HIC_DEBUGGER_MITIGATE_STEALTH_EXTREME = 1,  // Switch to maximum stealth
    HIC_DEBUGGER_MITIGATE_EMERGENCY_SHUTDOWN = 2, // Emergency shutdown
    HIC_DEBUGGER_MITIGATE_SPOOF_STATE    = 3,
    HIC_DEBUGGER_MITIGATE_CORRUPT_KD     = 4    // Corrupt KD structures
} HIC_DEBUGGER_MITIGATION;

// ============================================================================
// Timer/Interrupt Masking
// ============================================================================
typedef struct _HIC_TIMER_MASK_CONFIG {
    BOOLEAN MaskRdtsc;
    BOOLEAN MaskRdtscp;
    BOOLEAN MaskRdpmc;
    BOOLEAN MaskHpet;
    BOOLEAN MaskApicTimer;
    BOOLEAN AddJitter;
    UINT32 JitterRangeUs;        // ± microseconds
    BOOLEAN MaskInterruptLatency;
    UINT32 MaxAllowedLatencyUs;
} HIC_TIMER_MASK_CONFIG, *PHIC_TIMER_MASK_CONFIG;

// ============================================================================
// ETW Evasion API
// ============================================================================
NTSTATUS HicEtwEvasionInit(VOID);
VOID     HicEtwEvasionCleanup(VOID);

NTSTATUS HicEtwRegisterProviderMask(const HIC_ETW_PROVIDER_CONFIG* config);
NTSTATUS HicEtwUnregisterProviderMask(const GUID* providerGuid);
VOID     HicEtwSetGlobalSuppression(BOOLEAN suppress);
BOOLEAN  HicEtwIsGlobalSuppressionActive(VOID);

// Internal: called from ETW enable callback hook
NTSTATUS HicEtwHandleEnableCallback(
    LPCGUID SourceId,
    ULONG ControlCode,
    UCHAR Level,
    ULONGLONG MatchAnyKeyword,
    ULONGLONG MatchAllKeyword,
    PEVENT_FILTER_DESCRIPTOR FilterData,
    PVOID CallbackContext
);

// ============================================================================
// Kernel Debugger Detection API
// ============================================================================
NTSTATUS HicDebuggerDetectionInit(VOID);
VOID     HicDebuggerDetectionCleanup(VOID);

NTSTATUS HicDebuggerDetect(PHIC_DEBUGGER_STATE outState);
NTSTATUS HicDebuggerSetMitigation(HIC_DEBUGGER_MITIGATION mitigation);
HIC_DEBUGGER_MITIGATION HicDebuggerGetMitigation(VOID);
VOID     HicDebuggerSetCallback(VOID (*callback)(PHIC_DEBUGGER_STATE state, PVOID context), PVOID context);

// Periodic check (called from monitor thread)
VOID     HicDebuggerPeriodicCheck(VOID);

// ============================================================================
// Timer/Interrupt Masking API
// ============================================================================
NTSTATUS HicTimerMaskingInit(VOID);
VOID     HicTimerMaskingCleanup(VOID);

NTSTATUS HicTimerMaskingConfigure(const HIC_TIMER_MASK_CONFIG* config);
NTSTATUS HicTimerMaskingGetConfig(PHIC_TIMER_MASK_CONFIG outConfig);

// VM-exit handlers for timer instructions
ULONG HicHandleRdtscMasked(PGUEST_REGS regs, PVCPU vcpu);
ULONG HicHandleRdtscpMasked(PGUEST_REGS regs, PVCPU vcpu);
ULONG HicHandleRdpmcMasked(PGUEST_REGS regs, PVCPU vcpu);

// Interrupt latency masking
VOID HicMaskInterruptEntry(PVCPU vcpu);
VOID HicMaskInterruptExit(PVCPU vcpu);

#if defined(__cplusplus)
}
#endif