// ============================================================================
// hv_types.h — contracto COMPARTILHADO kernel (WDK) + cliente (SDK): apenas
// UINT8/16/32/64 e arrays fixos. NUNCA incluir ntddk.h/windows.h aqui.
//
// HV_SHADOW_PROFILE = banco de dados de mapeamento do motor de shadowing.
// Preenchido em runtime via IOCTL_HV_SHADOW_LOAD_PROFILE — sem recompilar
// o driver. Semântica do motor (svm/shadow.c):
//   - VMEXIT (NPF/DB) em GPA listado com StealthLevel=ACTIVE => Shadow Swap
//     (fornece o dado mascarado / executa o original);
//   - VMEXIT em GPA NÃO listado (ou sem profile) => erro de sistema;
//   - fetch em página ShadowType=DATA => erro de sistema (manifesto manda).
// Enforcement por categoria: NPF/DB/MSR/CPUID = ativos (svm/shadow.c).
// ============================================================================
#pragma once

// Forward declarations - full definitions in their respective headers
typedef struct _GUEST_REGS GUEST_REGS, *PGUEST_REGS;
typedef struct _HV_SPOOF_ENTRY HV_SPOOF_ENTRY;
typedef struct _HV_HIDE_REGION HV_HIDE_REGION;
typedef struct _HV_INTERCEPT_ENTRY HV_INTERCEPT_ENTRY;
typedef struct _HV_CPUID_RULE HV_CPUID_RULE;
typedef struct _HV_SHADOW_PROFILE HV_SHADOW_PROFILE;
typedef struct _HV_SMBIOS_ITEM HV_SMBIOS_ITEM;
typedef struct _HV_SMBIOS_INFO HV_SMBIOS_INFO;

// Constants (shared between kernel and client)
#define HV_SHADOW_PROFILE_MAGIC     0x56445348  // 'HSDV'
#define HV_SHADOW_PROFILE_VERSION   1

#define HV_SHADOW_MAX_SPOOF         16
#define HV_SHADOW_MAX_HIDE          16
#define HV_SHADOW_MAX_INTERCEPTS    64
#define HV_SPOOF_MASKED_DATA_MAX    64


#define HV_SPOOF_CAT_DISK_SERIAL    0
#define HV_SPOOF_CAT_MAC            1
#define HV_SPOOF_CAT_SYSTEM_GUID    2
#define HV_SPOOF_CAT_SMBIOS         3
#define HV_SPOOF_CAT_CPU_MSR        4

// MEMORY_HIDING_MAP tags
#define HV_HIDE_TAG_DRIVER_BASE     0
#define HV_HIDE_TAG_NPT_TABLES      1
#define HV_HIDE_TAG_SPOOF_CONFIG    2
#define HV_HIDE_TAG_GENERIC         3

// DYNAMIC_INTERCEPT_LIST
#define HV_SHADOW_TYPE_DATA         0
#define HV_SHADOW_TYPE_EXEC         1
#define HV_SHADOW_TYPE_CODE         2

#define HV_INTERCEPT_NPF            0
#define HV_INTERCEPT_DB             1
#define HV_INTERCEPT_MSR            2
#define HV_INTERCEPT_CPUID          3

#define HV_STEALTH_PASSIVE          0
#define HV_STEALTH_ACTIVE           1

// CPUID rules
#define HV_CPUID_ANY_SUBLEAF        0xFFFFFFFFU
#define HV_SHADOW_MAX_CPUID_RULES   16

// SMBIOS discovery
#define HV_SMBIOS_MAX_ITEMS         32
#define HV_SMBIOS_ITEM_VALUE_MAX    64

#define HV_SMBIOS_FIELD_VENDOR      1
#define HV_SMBIOS_FIELD_VERSION     2
#define HV_SMBIOS_FIELD_MANUF       3
#define HV_SMBIOS_FIELD_PRODUCT     4
#define HV_SMBIOS_FIELD_SERIAL      5
#define HV_SMBIOS_FIELD_UUID        6
#define HV_SMBIOS_FIELD_SKU         7
#define HV_SMBIOS_FIELD_FAMILY      8
#define HV_SMBIOS_FIELD_ASSETTAG    9

// ============================================================================
// End of hv_types.h — forward declarations only
// Full type definitions live in their dedicated headers:

//   HV_SHADOW_PROFILE → hv_types_defs.h (kernel) / hvctl.cpp (client mirror)
//   HV_SMBIOS_ITEM, HV_SMBIOS_INFO → hv_smbios.h (kernel) / hvctl.cpp (client mirror)
// ============================================================================