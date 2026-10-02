// ============================================================================
// hic_threat_types.h — Kernel-safe threat level ABI
// Shared by kernel subsystems; must not include user-mode SDK headers.
// ============================================================================
#pragma once

#ifndef HIC_THREAT_LEVEL_DEFINED
#define HIC_THREAT_LEVEL_DEFINED

typedef enum _HIC_THREAT_LEVEL {
    HIC_THREAT_NONE      = 0,
    HIC_THREAT_LOW       = 1,
    HIC_THREAT_MEDIUM    = 2,
    HIC_THREAT_HIGH      = 3,
    HIC_THREAT_CRITICAL  = 4
} HIC_THREAT_LEVEL, *PHIC_THREAT_LEVEL;

#endif // HIC_THREAT_LEVEL_DEFINED
