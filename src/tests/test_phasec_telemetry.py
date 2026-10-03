#!/usr/bin/env python3
"""Structural gate for bounded Phase C lifecycle/VM-exit telemetry."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


abi = text("hvcore/inc/abi/hvlab_ioctl.h")
driver = text("hvcore/driver_phaseC.c")
lifecycle = text("hvcore/lifecycle_phaseC.c")
svm = text("hvcore/svm_phaseC.c")
client = text("client/hvctl_phaseC.c")
types_h = text("hvcore/inc/core/hvcore_types.h")

# Backward-compatible: extend HVLAB_STATUS with optional telemetry fields.
# Old clients only read the prefix; new clients read full struct.
for token in (
    "HVLAB_PHASEC_TELEMETRY_VERSION",
    "VmEntryCount",
    "VmExitCount",
    "EjectCount",
    "HvStartLatencyCycles",
    "HvStopLatencyCycles",
    "VmExitLatencyMinCycles",
    "VmExitLatencyMaxCycles",
    "VmExitLatencySumCycles",
    "WorkerCode",
    "LaunchError",
    "TscFrequencyHz",
):
    assert token in abi, f"missing backward-compatible telemetry ABI: {token}"
# Must NOT add new public IOCTL
assert "HVLAB_IOCTL_TELEMETRY" not in abi, "do not add a new public IOCTL"

# IOCTL_STATUS handler must copy telemetry fields
assert "case HVLAB_IOCTL_STATUS" in driver
assert "HvTelemetrySnapshot" in driver
assert "VmEntryCount" in abi
assert "VmExitCount" in abi
assert "EjectCount" in abi

# Telemetry state in HV_GLOBAL (non-paged, bounded, no alloc)
for field in (
    "HvStartLatencyCycles",
    "HvStopLatencyCycles",
    "VmExitLatencyMinCycles",
    "VmExitLatencyMaxCycles",
    "VmExitLatencySumCycles",
    "DriverEntryBeginTsc",
    "HvStartBeginTsc",
    "HvStartEndTsc",
    "HvStopBeginTsc",
    "HvStopEndTsc",
):
    assert field in types_h, f"HV_GLOBAL missing telemetry field: {field}"

# Persisted state is intentionally read and written by the PASSIVE_LEVEL state
# control path.  Filesystem calls remain forbidden in lifecycle and SVM paths.
for f in ("ZwCreateFile", "ZwWriteFile", "FltCreateFile", "IoCreateFile", "fopen", "fprintf"):
    assert f not in lifecycle, f"forbidden filesystem I/O in lifecycle: {f}"
    assert f not in svm, f"forbidden filesystem I/O in svm: {f}"
assert "static NTSTATUS HvStateReadFile" in driver
assert "static NTSTATUS HvStateWriteFile" in driver
assert "ZwCreateFile" in driver and "ZwWriteFile" in driver

# VM-exit fast dispatcher has no telemetry, global counters, locks, allocation,
# validation logging, or serialized timestamp helpers.
match = re.search(
    r"ULONG\s+HvSvmDispatchExitFast\s*\([^)]*\)\s*\{(?P<body>.*?)\n\}",
    svm,
    re.DOTALL,
)
assert match, "cannot locate HvSvmDispatchExitFast"
hot_path = match.group("body")
for forbidden in (
    "ExAllocatePool", "ZwWriteFile", "KeAcquireSpinLock", "KdPrint",
    "Interlocked", "HvTelemetry", "g_Hv", "MmIsAddressValid",
):
    assert forbidden not in hot_path, f"VM-exit hot path contains {forbidden}"
assert "for (" not in hot_path, "VM-exit telemetry must not add an unbounded loop"

# Client must render telemetry fields
for token in (
    "VmEntryCount",
    "VmExitCount",
    "EjectCount",
    "HvStartLatencyCycles",
    "HvStopLatencyCycles",
    "VmExitLatencyMinCycles",
    "VmExitLatencyMaxCycles",
    "TscFrequencyHz",
):
    assert token in client, f"client cannot capture telemetry: {token}"

print("Phase C telemetry structural gate: PASS")
