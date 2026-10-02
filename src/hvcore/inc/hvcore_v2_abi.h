// ============================================================================
// hvcore_v2_abi.h — HVCore v2.0 Unified ABI Header
// Includes all ABI definitions for kernel/user communication
// ============================================================================
#pragma once

// This header provides a unified include for all ABI definitions
// Include this in both kernel and user-mode code

// Core types
#include "core/hvcore_types.h"

// Tactical types
#include "tactical/hvcore_tactical_types.h"

// ABI definitions
#include "abi/hvcore_abi.h"

// Kernel-side ABI (NTDDK types)
#ifdef _KERNEL_MODE
#include "abi/hvcore_abi_kernel.h"
#else
// User-mode
#include "abi/hvcore_abi_client.h"
#endif

// IOCTL codes
#include "hvdef.h"

