#!/usr/bin/env python3
"""RED/GREEN contract for Sprint 4 safe profile readiness."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


abi = text("hvcore/inc/abi/hvlab_ioctl.h")
types_h = text("hvcore/inc/core/hvcore_types.h")
driver = text("hvcore/driver_phaseC.c")
svm = text("hvcore/svm_phaseC.c")
svm_alloc = text("hvcore/svm/svm.c")
client = text("client/hvctl_phaseC.c")
harness = (ROOT / "emulation-harness" / "sprint4_profile_model.py").read_text(encoding="utf-8")

for token in (
    "HVLAB_IOCTL_CONFIG_PROFILE",
    "HVLAB_CONFIG_PROFILE_VERSION",
    "HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH",
    "HVLAB_CONFIG_MODE_STRICT_NATIVE",
    "HVLAB_CONFIG_MODE_EMULATED_STRICT",
    "HVLAB_CONFIG_MAX_MSR_RULES",
    "HVLAB_PROFILE_MSR_READ_NATIVE",
    "HVLAB_PROFILE_MSR_WRITE_REJECT",
    "HVLAB_CONFIG_PROFILE",
    "HVLAB_CONFIG_RESULT",
):
    assert token in abi, f"missing config ABI token: {token}"

for token in (
    "ConfigProfiles",
    "ActiveConfigSlot",
    "ConfigGeneration",
    "HvActiveConfigProfile",
):
    assert token in types_h, f"missing atomic profile state: {token}"

for token in (
    "HvPhaseCApplyProfile",
    "HvStateOff",
    "STATUS_NOT_SUPPORTED",
    "InterlockedExchange",
    "RtlCopyMemory",
):
    assert token in driver, f"missing profile update guard: {token}"

for token in (
    "SvmBuildMsrpm",
    "RtlZeroMemory",
    "MODE_EMULATED_STRICT",
    "MODE_EMULATED_ACTIVE",
    "SvmHandleCpuidPassThrough",
    "SvmHandleMsrShadow",
):
    assert token in svm or token.replace("MODE_", "HVLAB_CONFIG_MODE_") in svm
assert "HVLAB_PROFILE_MSR_WRITE_REJECT" in driver

assert "SvmBuildMsrpm(p->Msrpm, HvActiveConfigProfile())" in svm_alloc

# Pre-PKI identity/time virtualization is explicit and profile-controlled; old
# unscoped shadow engines must remain absent.
for forbidden in ("SvmShadowApplyCpuidRules", "SPOOF_"):
    assert forbidden not in svm, f"forbidden mutation in Phase C: {forbidden}"
assert "HVLAB_CONFIG_MODE_EMULATED_ACTIVE" in svm
assert "DynamicTscOffset" in svm

# Native WRMSR must remain absent from the MSR handler; root restore writes are
# pre-existing lifecycle code and are not part of the guest hot path.
msr_handler = svm.split("static __forceinline BOOLEAN SvmHandleMsrShadow", 1)[1]
msr_handler = msr_handler.split("ULONG HvSvmDispatchExitFast", 1)[0]
assert "__writemsr" not in msr_handler

# The dispatch body remains bounded and allocation-free.
match = re.search(
    r"ULONG\s+HvSvmDispatchExitFast\s*\([^)]*\)\s*\{(?P<body>.*?)\n\}",
    svm,
    re.DOTALL,
)
assert match, "cannot locate HvSvmDispatchExitFast"
for forbidden in (
    "ExAllocatePool", "ZwWriteFile", "KeAcquireSpinLock", "for (",
    "HvActiveConfigProfile", "g_Hv", "Interlocked", "KdPrint",
):
    assert forbidden not in match.group("body"), f"dispatch contains {forbidden}"

for token in (
    "apply_profile",
    "MODE_EMULATED_STRICT",
    "STATUS_NOT_SUPPORTED",
    "rollback",
    "p99",
    "generation",
    "WRMSR",
):
    assert token in harness, f"harness missing profile invariant: {token}"

assert "HVLAB_IOCTL_CONFIG_PROFILE" in client
print("Sprint 4 profile contract: PASS")
