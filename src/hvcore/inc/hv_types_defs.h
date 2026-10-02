// ============================================================================
// hv_types_defs.h — Kernel-mode full type definitions for HV_TYPES
// Only included from kernel compilation (not client)
// ============================================================================
#pragma once

#include "hv_types.h"

// ============================================================================
// Full type definitions (kernel side only)
// ============================================================================


typedef struct _HV_SPOOF_ENTRY {
    UINT64 Gpa;                     // base da região real (page-aligned p/ NPF)
    UINT64 Size;                    // bytes da região (0 p/ CPU_MSR)
    UINT64 Msr;                     // índice do MSR (só CPU_MSR)
    UINT64 DataOffset;              // offset relativo à base onde MaskedData cai
    UINT32 Category;
    UINT32 Enabled;
    UINT32 DataLength;              // bytes válidos em MaskedData (<= MAX)
    UINT32 Reserved;
    UINT8  MaskedData[HV_SPOOF_MASKED_DATA_MAX]; // dado mascarado p/ decoy
} HV_SPOOF_ENTRY;                   // 112 bytes

// MEMORY_HIDING_MAP regions
typedef struct _HV_HIDE_REGION {
    UINT64 Gpa;                     // base (page-aligned)
    UINT64 Size;                    // bytes (arredonda p/ página; cap 64KB/região)
    UINT32 Tag;                     // HV_HIDE_TAG_*
    UINT32 Enabled;
} HV_HIDE_REGION;                   // 24 bytes

// DYNAMIC_INTERCEPT_LIST
typedef struct _HV_INTERCEPT_ENTRY {
    UINT64 TargetAddress;           // GPA (page-aligned p/ NPF)
    UINT32 ShadowType;              // HV_SHADOW_TYPE_*
    UINT32 InterceptType;           // HV_INTERCEPT_*
    UINT32 StealthLevel;            // HV_STEALTH_*
    UINT32 Enabled;
} HV_INTERCEPT_ENTRY;               // 24 bytes

// CPUID rules (B3)
typedef struct _HV_CPUID_RULE {
    UINT32 Leaf;
    UINT32 Subleaf;                 // ou HV_CPUID_ANY_SUBLEAF
    UINT32 EaxClear, EaxSet;
    UINT32 EbxClear, EbxSet;
    UINT32 EcxClear, EcxSet;
    UINT32 EdxClear, EdxSet;
    UINT32 Enabled;
    UINT32 Reserved;
} HV_CPUID_RULE;                    // 48 bytes

// Profile raiz
typedef struct _HV_SHADOW_PROFILE {
    UINT32 Magic;                   // HV_SHADOW_PROFILE_MAGIC
    UINT32 Version;                 // HV_SHADOW_PROFILE_VERSION
    UINT32 SpoofCount;
    UINT32 HideCount;               // <= HV_SHADOW_MAX_HIDE
    UINT32 InterceptCount;          // <= HV_SHADOW_MAX_INTERCEPTS
    UINT32 CpuidRuleCount;          // <= HV_SHADOW_MAX_CPUID_RULES
    UINT32 Flags;                   // reservado (0)
    UINT32 Reserved0;
    HV_SPOOF_ENTRY     Spoof[HV_SHADOW_MAX_SPOOF];
    HV_HIDE_REGION     Hide[HV_SHADOW_MAX_HIDE];
    HV_INTERCEPT_ENTRY Intercepts[HV_SHADOW_MAX_INTERCEPTS];
    HV_CPUID_RULE      CpuidRules[HV_SHADOW_MAX_CPUID_RULES];
} HV_SHADOW_PROFILE;

// SMBIOS items
typedef struct _HV_SMBIOS_ITEM {
    UINT32 StructType;              // DMI type da estrutura dona (0,1,2,3)
    UINT32 Field;                   // HV_SMBIOS_FIELD_*
    UINT64 Gpa;                     // endereço FÍSICO do 1º byte do valor
    UINT32 Length;                  // bytes do valor (string sem NUL; UUID=16)
    UINT32 Instance;                // índice da estrutura dentro do tipo
    UINT8  Value[HV_SMBIOS_ITEM_VALUE_MAX];
} HV_SMBIOS_ITEM, *PHV_SMBIOS_ITEM; // 88 bytes

typedef struct _HV_SMBIOS_INFO {
    UINT32 Version;                 // 2 ou 3 (qual anchor validou)
    UINT32 ItemCount;               // <= HV_SMBIOS_MAX_ITEMS
    UINT64 AnchorGpa;               // GPA do _SM_/_SM3_
    UINT64 TableGpa;                // GPA da tabela DMI (do EPS)
    UINT32 TableLength;             // bytes da tabela DMI
    UINT32 StructCount;             // v2: do EPS; v3: contadas no walk
    HV_SMBIOS_ITEM Items[HV_SMBIOS_MAX_ITEMS];
} HV_SMBIOS_INFO, *PHV_SMBIOS_INFO;

// ============================================================================
// End of hv_types_defs.h
// ============================================================================