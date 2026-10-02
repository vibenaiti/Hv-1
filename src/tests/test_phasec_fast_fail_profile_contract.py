#!/usr/bin/env python3
"""RED/GREEN contract for Phase C fast/fail VMEXIT and bounded profiling."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1:index]
    raise AssertionError(f"unterminated function: {signature}")


svm_h = text("hvcore/inc/hv_svm.h")
svm = text("hvcore/svm_phaseC.c")
asm = text("hvcore/svm/svm_arch.asm")
runtime_h = text("hvcore/inc/svm/svm_runtime_api.h")
harness = (ROOT.parent / "emulation-harness" / "phasec_fastpath_latency.py").read_text(encoding="utf-8")

# Fixed, per-vCPU storage with publish-after-T3 semantics.
for token in (
    "SVM_PROFILE_SAMPLE_LIMIT",
    "SVM_PROFILE_SAMPLE",
    "SVM_PROFILE_BUFFER",
    "PublishedCount",
    "Capacity",
    "SVM_FAILURE_RECORD",
    "SVM_FAST_POLICY",
    "PSVM_PROFILE_BUFFER Profile",
    "SVM_HOST_DESCRIPTOR",
):
    assert token in svm_h, f"missing bounded profiling token: {token}"
for token in ("T0", "T1", "T2", "T3"):
    assert token in svm_h, f"missing timestamp {token}"

# Allocation and teardown occur only in the vCPU lifecycle.
alloc = function_body(svm, "NTSTATUS SvmVcpuAlloc(PVCPU vcpu)")
free = function_body(svm, "VOID SvmVcpuFree(PVCPU vcpu)")
assert "HV_TAG_PROFILE" in svm
assert "ExAllocatePool2" in alloc and "p->Profile" in alloc
assert "ExFreePoolWithTag(p->ProfileAllocation, HV_TAG_PROFILE)" in free

# The fast dispatcher is trusted and contains no instrumentation or repeated
# safety checks. It can only resume or request the terminal slow path.
fast = function_body(svm, "ULONG HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu)\n{")
for forbidden in (
    "HvTelemetry",
    "KdPrint",
    "Interlocked",
    "g_Hv",
    "MmIsAddressValid",
    "HvActiveConfigProfile",
    "ExAllocatePool",
    "LaunchError",
):
    assert forbidden not in fast, f"fast path contains {forbidden}"
for required in ("SvmFastResume", "SvmFastSlow", "switch"):
    assert required in fast, f"fast path missing {required}"

failure = function_body(svm, "ULONG HvSvmDispatchExitFailure(PGUEST_REGS regs, PVCPU vcpu)\n{")
for required in (
    "SVM_FAILURE_RECORD",
    "ExitInfo1",
    "ExitInfo2",
    "GuestRip",
    "InterlockedExchange",
    "SVM_ACTION_PROBE_RETURN",
    "SVM_ACTION_LAUNCH_FAIL",
):
    assert required in failure, f"failure path missing {required}"
assert "SvmFastResume" not in failure

for token in ("HvSvmDispatchExitFast", "HvSvmDispatchExitFailure"):
    assert token in runtime_h, f"runtime API missing {token}"

# Assembly owns the frame and timestamps. Saturated buffers bypass RDTSC and
# publication. All guest XMM registers are saved around C calls.
for token in (
    "SVM_EXIT_FRAME_SIZE",
    "SVM_PROFILE_SAMPLES_OFFSET",
    "SVM_PROFILE_SAMPLE_LIMIT",
    "HvSvmDispatchExitFast",
    "HvSvmDispatchExitFailure",
    "SvmProfileT0Done",
    "SvmProfilePublish",
    "lock inc",
):
    assert token in asm, f"assembly contract missing {token}"
for index in range(16):
    assert f"xmm{index}" in asm.lower(), f"XMM{index} is not preserved"
assert "SvmRecordReentryTiming" not in asm
assert asm.count("PROFILE_TSC [") >= 4, "T0-T3 timestamp sites missing"

# Host-side model validates bounds, publication ordering and expected overhead.
for token in (
    "published_count",
    "sample_limit",
    "monotonic",
    "p50",
    "p99",
    "saturation",
    "old_model",
    "new_model",
):
    assert token in harness.lower(), f"latency harness missing {token}"

print("Phase C fast/fail bounded profiling contract: PASS")
