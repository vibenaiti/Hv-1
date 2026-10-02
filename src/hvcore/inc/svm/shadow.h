// ============================================================================
// svm/shadow.h — SVM Shadow/MMIO Public API
// ============================================================================
#pragma once

#include "hvcore_types.h"

// MMIO Mode constants
#define SVM_MMIO_MODE_PASSTHRU                  0
#define SVM_MMIO_MODE_EMULATE                   1
#define SVM_MMIO_MODE_WRITE_INTERCEPT           2
#define SVM_MMIO_MODE_READ_INTERCEPT            3
#define SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT     4
#define SVM_MMIO_MAX_PAGES                      64

// Public API
NTSTATUS HvMmioTrapSet(UINT64 gpa, UINT32 pages, UINT64 maxHits, UINT32 mode);
NTSTATUS HvMmioEmulSet(UINT64 gpa, UINT32 off, UINT32 len, const UINT8* value);
NTSTATUS HvMmioTrapClear(UINT64 gpa);