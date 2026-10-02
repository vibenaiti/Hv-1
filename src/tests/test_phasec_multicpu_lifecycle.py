#!/usr/bin/env python3
"""Structural gate for multi-CPU persistent lifecycle (LAUNCH v2)."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]

def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")

def function_body(source: str, signature: str) -> str:
    """Return one C function body using balanced braces."""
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

abi = text("hvcore/inc/abi/hvlab_ioctl.h")
driver = text("hvcore/driver_phaseC.c")
lifecycle = text("hvcore/lifecycle_phaseC.c")
svm = text("hvcore/svm_phaseC.c")
types_h = text("hvcore/inc/core/hvcore_types.h")
client = text("client/hvctl_phaseC.c")

# LAUNCH v2 ABI must exist
for token in (
    "HVLAB_PHASEC_MODE_PERSISTENT",
    "HVLAB_PHASEC_ARM_TOKEN_V2",
    "HVLAB_PHASEC_LAUNCH_REQUEST_V2",
    "HVLAB_PHASEC_LAUNCH_RESULT_V2",
    "HVLAB_PHASEC_MAX_CPUS",
    "TargetCpuBitmap",
    "PerCpuHvStartLatency",
    "PerCpuVmEntryCount",
    "PerCpuVmExitCount",
    "PerCpuVmExitMinCycles",
    "PerCpuVmExitMaxCycles",
    "PerCpuVmExitSumCycles",
):
    assert token in abi, f"missing multi-CPU ABI token: {token}"

# Driver must handle LAUNCH v2
assert "HVLAB_PHASEC_LAUNCH_REQUEST_V2" in driver
assert "HVLAB_PHASEC_LAUNCH_RESULT_V2" in driver
assert "HvStartMultiCpu" in driver
assert "TargetCpuBitmap" in driver

# Lifecycle must implement HvStartMultiCpu and HvStopMultiCpu
assert "NTSTATUS HvStartMultiCpu(" in lifecycle
assert "NTSTATUS HvStopMultiCpu(" in lifecycle
assert "KeSetSystemGroupAffinityThread" in lifecycle
assert "KeRevertToUserGroupAffinityThread" in lifecycle

# Per-CPU telemetry fields in HV_GLOBAL
for field in (
    "PerCpuHvStartLatency",
    "PerCpuVmEntryCount",
    "PerCpuVmExitCount",
    "PerCpuVmExitMinCycles",
    "PerCpuVmExitMaxCycles",
    "PerCpuVmExitSumCycles",
):
    assert field in types_h, f"HV_GLOBAL missing per-CPU telemetry: {field}"

# HvStartMultiCpu must initialize per-CPU telemetry arrays
start_multi = function_body(lifecycle, "NTSTATUS HvStartMultiCpu(")
assert "PerCpuHvStartLatency[i] = 0" in start_multi
assert "PerCpuVmEntryCount[i] = 0" in start_multi
assert "PerCpuVmExitCount[i] = 0" in start_multi
assert "PerCpuVmExitMinCycles[i] = (UINT64)-1" in start_multi

# HvMultiCpuWorker records entry/start telemetry. VMEXIT profiling is owned by
# the per-vCPU bounded buffer; the resume dispatcher has no global counters.
worker = function_body(lifecycle, "ULONG_PTR HvMultiCpuWorker(")
assert "HvTelemetryNow()" in worker
assert "PerCpuVmEntryCount[cpu]" in worker
assert "PerCpuHvStartLatency[cpu]" in worker
dispatch = function_body(svm, "ULONG HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu)\n{")
assert "SvmFastResume" in dispatch
assert "g_Hv" not in dispatch
assert "Interlocked" not in dispatch

# HvStopMultiCpu must record stop latency
stop_multi = function_body(lifecycle, "NTSTATUS HvStopMultiCpu(")
assert "HvTelemetryNow()" in stop_multi
assert "HvStopLatencyCycles" in stop_multi

# Telemetry snapshot must include per-CPU fields
snap = function_body(types_h, "VOID HvTelemetrySnapshot(")
for field in (
    "PerCpuHvStartLatency",
    "PerCpuVmEntryCount",
    "PerCpuVmExitCount",
    "PerCpuVmExitMinCycles",
    "PerCpuVmExitMaxCycles",
    "PerCpuVmExitSumCycles",
):
    assert field in snap, f"HvTelemetrySnapshot missing {field}"

# BSP exclusion enforced
assert "TargetCpuBitmap & 1" in lifecycle or "TargetCpuBitmap & 1U" in lifecycle, "BSP exclusion missing in HvStartMultiCpu"
assert "TargetCpu == 0" in lifecycle or "targetCpu == 0" in lifecycle, "BSP exclusion missing in HvProbeCpu"

# No KeIpiGenericCall in multi-CPU path (serialized affinity only)
assert "KeIpiGenericCall" not in start_multi, "HvStartMultiCpu must not use KeIpiGenericCall"
assert "KeIpiGenericCall" not in worker, "HvMultiCpuWorker must not use KeIpiGenericCall"

# State machine transitions present
for stage in (
    "HVLAB_PHASEC_STAGE_ALLOCATED",
    "HVLAB_PHASEC_STAGE_ROOT_ENTER_BEGIN",
    "HVLAB_PHASEC_STAGE_COMPLETE",
    "HVLAB_PHASEC_STAGE_FAILED",
):
    assert stage in lifecycle, f"missing stage transition: {stage}"

print("Phase C multi-CPU persistent lifecycle structural gate: PASS")