#!/usr/bin/env python3
"""Contract for Phase C pass-through under the fast/fail dispatcher split."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


abi = text("hvcore/inc/abi/hvlab_ioctl.h")
svm = text("hvcore/svm_phaseC.c")
asm = text("hvcore/svm/svm_arch.asm")
harness = (ROOT / "emulation-harness" / "phasec_fastpath_latency.py").read_text(encoding="utf-8")

# Keep the append-only public telemetry ABI, but remove its heavy updates from
# the active resume path.
for token in (
    "HVLAB_PHASEC_EXIT_CAUSES",
    "HVLAB_EXIT_CAUSE_CPUID",
    "HVLAB_EXIT_CAUSE_MSR",
    "HVLAB_EXIT_CAUSE_NPF",
    "HVLAB_EXIT_CAUSE_VMMCALL",
    "HVLAB_EXIT_CAUSE_OTHER",
):
    assert token in abi, f"missing ABI token: {token}"
for token in (
    "HvSvmDispatchExitFast",
    "HvSvmDispatchExitFailure",
    "SvmHandleCpuidPassThrough",
    "SvmHandleCpuidEmulatedActive",
    "SvmHandleMsrShadow",
    "SvmFastResume",
    "SvmFastSlow",
):
    assert token in svm, f"missing fast/fail token: {token}"

match = re.search(
    r"ULONG\s+HvSvmDispatchExitFast\s*\([^)]*\)\s*\{(?P<body>.*?)\n\}",
    svm,
    re.DOTALL,
)
assert match, "cannot locate HvSvmDispatchExitFast"
fast = match.group("body")
for forbidden in (
    "HvTelemetry", "KdPrint", "Interlocked", "g_Hv", "ExAllocatePool",
    "ZwWriteFile", "KeAcquireSpinLock", "HvActiveConfigProfile", "for (",
):
    assert forbidden not in fast, f"fast path contains {forbidden}"

# MSR virtualization is limited to the explicit shadow handler; unknown MSRs
# remain terminal and no native WRMSR executes in the guest hot path.
msr = svm.split("static __forceinline BOOLEAN SvmHandleMsrShadow", 1)[1]
msr = msr.split("ULONG HvSvmDispatchExitFast", 1)[0]
assert "ExitInfo1" in msr
assert "return FALSE" in msr
assert "__writemsr" not in msr
for forbidden in ("SvmShadowApplyCpuidRules", "SPOOF_"):
    assert forbidden not in svm, f"forbidden identity mutation: {forbidden}"

for token in ("SVM_PROFILE_SAMPLE_LIMIT", "PROFILE_TSC", "lock inc"):
    assert token in asm, f"bounded profiling missing {token}"
for token in ("percentile", "p50", "p99", "delta", "monotonic"):
    assert token in harness, f"harness missing metric: {token}"

print("Sprint 3 fast/fail pass-through contract: PASS")
