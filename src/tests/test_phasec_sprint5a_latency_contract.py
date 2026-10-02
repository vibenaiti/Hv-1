#!/usr/bin/env python3
"""Contract for bounded Phase C T0-T3 latency profiling."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


abi = text("hvcore/inc/abi/hvlab_ioctl.h")
types_h = text("hvcore/inc/core/hvcore_types.h")
svm = text("hvcore/svm_phaseC.c")
svm_h = text("hvcore/inc/hv_svm.h")
asm = text("hvcore/svm/svm_arch.asm")
harness = (ROOT.parent / "emulation-harness" / "phasec_fastpath_latency.py").read_text(encoding="utf-8")

# Legacy aggregate fields remain append-only for ABI compatibility; the active
# hot path now writes only the bounded raw profile buffer.
assert "HVLAB_PHASEC_TELEMETRY_VERSION  5" in abi
for token in (
    "PerCpuExitCauseDispatchBucketCount",
    "PerCpuExitCauseHandlerBucketCount",
    "PerCpuExitCauseDispatchSumSquares",
    "PerCpuExitCauseHandlerSumSquares",
):
    assert token in abi, f"missing ABI compatibility field: {token}"
    assert token in types_h, f"missing runtime compatibility field: {token}"

for token in (
    "SVM_PROFILE_SAMPLE_LIMIT", "SVM_PROFILE_BUFFER", "PublishedCount",
    "SVM_PROFILE_SAMPLE", "T0", "T1", "T2", "T3",
):
    assert token in svm_h, f"missing bounded profile field: {token}"
for token in ("PROFILE_TSC", "SvmProfilePublish", "lock inc", "SVM_PROFILE_SAMPLE_LIMIT"):
    assert token in asm, f"assembly profiling missing {token}"

match = re.search(
    r"ULONG\s+HvSvmDispatchExitFast\s*\([^)]*\)\s*\{(?P<body>.*?)\n\}",
    svm,
    re.DOTALL,
)
assert match, "cannot locate HvSvmDispatchExitFast"
for forbidden in (
    "ExAllocatePool", "ZwWriteFile", "KeAcquireSpinLock", "__writemsr",
    "TscOffset", "HvTelemetry", "Interlocked", "g_Hv", "KdPrint",
):
    assert forbidden not in match.group("body"), f"hot path contains {forbidden}"

for token in (
    "percentile", "p50", "p95", "p99", "dispatch", "monotonic",
    "bounded", "saturation", "delta",
):
    assert token in harness.lower(), f"harness missing latency invariant: {token}"

print("Sprint 5A bounded latency contract: PASS")
