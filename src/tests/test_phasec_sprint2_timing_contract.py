#!/usr/bin/env python3
"""RED/GREEN structural contract for Sprint 2 raw timing observability."""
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
asm = text("hvcore/svm/svm_arch.asm")
svm_h = text("hvcore/inc/hv_svm.h")
driver = text("hvcore/driver_phaseC.c")
client = text("client/hvctl_phaseC.c")
harness = (ROOT / "emulation-harness" / "sprint2_timing_model.py").read_text(encoding="utf-8")

# Versioned, append-only raw timing contract with bounded histograms.
for token in (
    "HVLAB_PHASEC_TIMING_VERSION",
    "HVLAB_PHASEC_TIMING_BUCKETS",
    "HVLAB_PHASEC_TIMING_STAGES",
    "HVLAB_TIMING_STAGE_EXIT_TO_DISPATCH",
    "HVLAB_TIMING_STAGE_DISPATCH",
    "HVLAB_TIMING_STAGE_DISPATCH_TO_REENTRY",
    "HVLAB_TIMING_STAGE_VMENTRY_TO_VMEXIT",
    "PerCpuTimingSampleCount",
    "PerCpuTimingBucketCount",
):
    assert token in abi, f"missing timing ABI token: {token}"

# Core state owns fixed-size storage; no allocation or locks are permitted in
# the VM-exit/re-entry measurement path.
for token in (
    "PerCpuTimingSampleCount",
    "PerCpuTimingMinCycles",
    "PerCpuTimingMaxCycles",
    "PerCpuTimingSumCycles",
    "PerCpuTimingBucketCount",
    "HvTelemetryNowSerialized",
):
    assert token in types_h, f"missing core timing token: {token}"

# T0-T3 are captured in MASM and release-published to one bounded per-vCPU
# buffer.  No C timing helper runs on the resume path.
for token in (
    "PROFILE_TSC", "REG_T0", "REG_T1", "REG_T2", "REG_T3",
    "SvmProfilePublish", "SVM_PROFILE_SAMPLE_LIMIT", "lock inc",
):
    assert token in asm, f"missing bounded timing point: {token}"
assert "SvmRecordReentryTiming" not in asm
assert "SVM_PROFILE_BUFFER" in svm_h

# Pre-PKI adds explicit, profile-controlled TSC virtualization.  It must use
# per-vCPU state and the VMCB control field rather than an unscoped global.
for token in ("DynamicTscOffset", "vmcb->Control.TscOffset", "HvHalReadTscOffset"):
    assert token in svm, f"missing controlled TSC virtualization: {token}"
assert "g_SvmTscOffsetGlobal" not in svm

# Transparent sensitive-instruction plumbing: native values only.  No masking
# or identity-rule engine may be linked into the active Phase C path.
for token in (
    "SvmHandleCpuidPassThrough",
    "SvmHandleMsrShadow",
    "SVM_EXIT_CPUID",
    "SVM_EXIT_MSR",
    "SVM_INTERCEPT1_CPUID",
    "SVM_INTERCEPT1_MSR_PROT",
):
    assert token in svm or token in svm_h, f"missing pass-through token: {token}"
for forbidden in ("SvmShadowApplyCpuidRules", "SvmShadowHandleMsr", "SPOOF_"):
    assert forbidden not in svm, f"identity mutation linked in Phase C: {forbidden}"

for token in ("vmmcall_repetitive", "npt_violation", "synthetic_interrupt", "standard_deviation", "sum_squares"):
    assert token in harness, f"harness missing timing scenario/metric: {token}"

# Snapshot and user-mode rendering must expose the bounded profiles.
assert "HvTelemetrySnapshot" in driver
for token in ("PerCpuTimingSampleCount", "PerCpuTimingBucketCount"):
    assert token in driver or token in client or token in types_h

# Hot path guard: no dynamic allocation, filesystem I/O, spinlocks or loops
# were introduced for timing.
match = re.search(
    r"ULONG\s+HvSvmDispatchExitFast\s*\([^)]*\)\s*\{(?P<body>.*?)\n\}",
    svm,
    re.DOTALL,
)
assert match, "cannot locate HvSvmDispatchExitFast"
for forbidden in (
    "ExAllocatePool", "ZwWriteFile", "KeAcquireSpinLock", "for (",
    "HvTelemetry", "Interlocked", "g_Hv", "KdPrint",
):
    assert forbidden not in match.group("body"), f"hot path contains {forbidden}"

print("Sprint 2 timing contract: PASS")
