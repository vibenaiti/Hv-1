// ============================================================================
// ept_runtime_api.h — narrow EPT page-table runtime boundary.
//
// Consumers can validate the EPT API without importing the EPT_STATE layout.
// ============================================================================
#pragma once

#include "../core/hvcore_types.h"

PEPT_STATE EptBuildIdentity(VOID);
VOID      EptDestroy(PEPT_STATE ept);
BOOLEAN   EptSplit2Mb(PEPT_STATE ept, UINT64 gpa);
UINT64*   EptGetPte(PEPT_STATE ept, UINT64 gpa);
VOID      EptInvalidate(UINT64 eptp);
NTSTATUS  EptWritePte(PEPT_STATE ept, UINT64 gpa, UINT64 pte);
UINT64    EptReadPte(PEPT_STATE ept, UINT64 gpa);
VOID      EptInvSingleContext(UINT64 eptp);
UINT64    EptGetEptp(PEPT_STATE ept);
UINT64    EptGetMaxGpa(PEPT_STATE ept);
BOOLEAN   EptIsGpaMapped(PEPT_STATE ept, UINT64 gpa);
