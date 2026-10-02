#!/usr/bin/env python3
"""RED/GREEN structural contract for Sprint 1 SVM restore hard-fail."""
from pathlib import Path
import re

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
core_h = text("hvcore/inc/core/hvcore_types.h")
abi_h = text("hvcore/inc/abi/hvlab_ioctl.h")
svm_c = text("hvcore/svm_phaseC.c")
svm_asm = text("hvcore/svm/svm_arch.asm")

# Host CR3 is per-vCPU and restore has a non-ambiguous status contract.
assert "HostCr3" in svm_h
assert "SVM_RESTORE_STATUS" in svm_h
assert "BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu)" in svm_c

restore = function_body(svm_c, "BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu)\n{")
assert "SvmAsmVmLoad" not in restore
assert "__writecr3(vmcb->State.Cr3)" not in restore
assert "HostCr3" in restore
assert "SVM_RESTORE_STATUS" in restore

# Restore failure must terminate through a controlled panic, not return via RET.
assert "SvmRestorePanic" in svm_asm
assert re.search(r"test\s+al,\s*al", svm_asm, re.IGNORECASE)
assert len(re.findall(r"call\s+SvmPrepareNativeReturn", svm_asm)) == 3
assert svm_asm.count("jz SvmRestoreFailure") == 3
assert "mov r8, rax" not in svm_asm
assert "KeBugCheckEx" in svm_c
assert "RtlCaptureStackBackTrace" not in svm_c
assert "HvCore/SVM PANIC" in svm_c

# Runtime counters must exist for attempt/success/failure and CR3 repair.
for token in (
    "RestoreAttemptCount",
    "RestoreSuccessCount",
    "RestoreFailureCount",
    "Cr3MismatchCount",
    "Cr3RepairCount",
):
    assert token in core_h or token in svm_h, f"missing telemetry: {token}"
    assert token in abi_h, f"missing ABI telemetry: {token}"

print("Sprint 1 restore contract: PASS")
