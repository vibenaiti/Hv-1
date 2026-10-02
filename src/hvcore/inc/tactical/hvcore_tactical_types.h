// ============================================================================
// hvcore_tactical_types.h — HVCore v2.0 Tactical Type Definitions
// SINGLE SOURCE OF TRUTH for all tactical types (kernel + user-mode)
// This file FORWARD DECLARES types defined in hvcore_abi_kernel.h
// ============================================================================
#ifndef HVCORE_TACTICAL_TYPES_H
#define HVCORE_TACTICAL_TYPES_H

#include "core/hvcore_types.h"
#include "../hvdef.h"
#include "../hv_types_defs.h"

// Include the ABI which contains all the actual type definitions
#include "../abi/hvcore_abi_kernel.h"

#pragma pack(push, 1)

// ============================================================================
// Tactical Constants (re-exported from ABI for convenience)
// ============================================================================
#define HV_TACTICAL_MAGIC       0x54434154  // 'TACT'
#define HV_TACTICAL_VERSION     1

#define HV_TACTICAL_MAX_THREATS     64
#define HV_TACTICAL_MAX_DECOYS      32
#define HV_TACTICAL_MAX_ACTIONS     16

// Threat severity levels
#define HV_THREAT_SEVERITY_INFO     0
#define HV_THREAT_SEVERITY_LOW      1
#define HV_THREAT_SEVERITY_MEDIUM   2
#define HV_THREAT_SEVERITY_HIGH     3
#define HV_THREAT_SEVERITY_CRITICAL 4

// Response actions (bitmask) - match ABI
#define HV_TACTICAL_ACTION_NONE         0
#define HV_TACTICAL_ACTION_MUTATE_NOW   HV_FP_ACTION_MUTATE_NOW
#define HV_TACTICAL_ACTION_DEPLOY_DECOYS HV_FP_ACTION_DEPLOY_DECOYS
#define HV_TACTICAL_ACTION_ROTATE_IDENTITY HV_FP_ACTION_ROTATE_IDENTITY
#define HV_TACTICAL_ACTION_ENTER_LOCKDOWN HV_FP_ACTION_ENTER_LOCKDOWN
#define HV_TACTICAL_ACTION_EMERGENCY_EJECT HV_FP_ACTION_EMERGENCY_EJECT
#define HV_TACTICAL_ACTION_CUSTOM       0xFF

#pragma pack(pop)

#endif // HVCORE_TACTICAL_TYPES_H