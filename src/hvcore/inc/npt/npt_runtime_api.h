// ============================================================================
// npt_runtime_api.h — narrow NPT page-table runtime boundary.
//
// Consumers can validate the NPT API without importing implementation state.
// ============================================================================
#pragma once

#include "../core/hvcore_types.h"

PEPT_STATE NptBuildIdentity(VOID);
VOID      NptDestroy(PEPT_STATE npt);
BOOLEAN   NptSplit2Mb(PEPT_STATE npt, UINT64 gpa);
UINT64*   NptGetPte(PEPT_STATE npt, UINT64 gpa);
UINT64    NptGetEptp(PEPT_STATE npt);
ULONG     NptHideVmmPages(_Inout_ PEPT_STATE npt);
