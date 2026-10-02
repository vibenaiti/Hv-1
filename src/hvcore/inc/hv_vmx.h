// ============================================================================
// hv_vmx.h — backend VT-x: estado privado por vCPU + tabela de ops (B0).
// Constantes VT-x permanecem em hvdef.h nesta fase (split físico é cosmético
// e fica para quando o backend SVM estabilizar — B1/B2).
// ============================================================================
#pragma once
#include "core/hvcore_types.h"
#include "hvdef.h"
#include "hardware/hv_hal.h"
#include "nested_vmx.h"
#include "vmx/vmx_runtime_api.h"

typedef struct _EPT_SHADOW_VCPU_STATE EPT_SHADOW_VCPU_STATE,
    *PEPT_SHADOW_VCPU_STATE;

// Estado privado do backend VT-x (antes: campos diretos em VCPU)
typedef struct _VMX_VCPU {
    PVOID  VmxOnRegion;  UINT64 VmxOnPa;
    PVOID  VmcsRegion;   UINT64 VmcsPa;
    PVOID  MsrBitmap;    UINT64 MsrBitmapPa;
    PVOID  MsrStoreArea; UINT64 MsrStoreAreaPa;  // exit-store + entry-load (guest)
    PVOID  MsrHostArea;  UINT64 MsrHostAreaPa;   // exit-load (host snapshot)
    PEPT_STATE Ept;                              // 1 vCPU = 1 EPTP
    UINT64 Eptp;
    
    // I/O Bitmap for keyboard/input interception (Task 7 Gatekeeper)
    PVOID  IoBitmapA;    UINT64 IoBitmapAPa;     // Ports 0x0000-0x7FFF
    PVOID  IoBitmapB;    UINT64 IoBitmapBPa;     // Ports 0x8000-0xFFFF
    PVOID  VmreadBitmap; UINT64 VmreadBitmapPa;
    PVOID  VmwriteBitmap;UINT64 VmwriteBitmapPa;

    UINT32 PinControls;
    UINT32 PrimaryControls;
    UINT32 SecondaryControls;
    UINT32 EntryControls;
    UINT32 ExitControls;
    LONG   PendingNmi;
    UINT64 TscMultiplier;
    
    // P5d: Nested Virtualization State
    NESTED_VCPU_STATE Nested;

    // EPT Shadowing State (per-vCPU)
    PEPT_SHADOW_VCPU_STATE EptShadowState;
    BOOLEAN MtfArmed;       // MTF armed for exec intercept single-step
    UINT64 TscOffset;       // TSC offset for timing compensation
    UINT64 LastGuestTsc;    // Last guest TSC for monotonicity
} VMX_VCPU, *PVMX_VCPU;

#define VMX_PRIV(v) ((PVMX_VCPU)(v)->BackendPrivate)
