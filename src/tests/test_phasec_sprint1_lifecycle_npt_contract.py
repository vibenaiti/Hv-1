#!/usr/bin/env python3
"""RED/GREEN structural contract for Sprint 1 lifecycle and NPT fixes."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


lifecycle = text("hvcore/lifecycle_phaseC.c")
npt = text("hvcore/svm/npt.c")
core_h = text("hvcore/inc/core/hvcore_types.h")

# maxCpu == 64 must be handled without shifting by the type width.
assert "HvBitmapWithinActiveCpuCount" in lifecycle
assert "maxCpu >= 64" in lifecycle
assert "TargetCpuBitmap >= ((UINT64)1 << maxCpu)" not in lifecycle

# A worker error must be observed and preserved; unconditional success is forbidden.
assert "workerCode = HvMultiCpuWorker" in lifecycle
assert "if (workerCode != 0)" in lifecycle
assert "status = STATUS_SUCCESS;\n    \nExit:" not in lifecycle
assert "FinalStatus = (UINT32)*ctx->StatusPtr" in lifecycle

# NPT table PAs must be page-aligned before registration/publication.
assert "NPT_GPA_4KB" in npt
assert "pa.QuadPart & (NPT_GPA_4KB - 1)" in npt
assert "NptAlignmentFailureCount" in core_h or "NptAlignmentFailureCount" in npt

print("Sprint 1 lifecycle/NPT contract: PASS")
