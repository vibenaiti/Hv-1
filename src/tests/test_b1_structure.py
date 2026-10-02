#!/usr/bin/env python3
"""Structural B1 gate. Runtime behavior is verified on the AMD bench."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def text(rel: str) -> str:
    p = ROOT / rel
    assert p.is_file(), f"missing {rel}"
    return p.read_text(encoding="utf-8")

svm_h = text("hvcore/inc/hv_svm.h")
svm_c = text("hvcore/svm/svm.c")
svm_asm = text("hvcore/svm/svm_arch.asm")
build = text("build/build-stageB.bat")

for token in (
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, State) == 0x400)",
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.ExitCode) == 0x70)",
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.NextRip) == 0xC8)",
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rip) == 0x578)",
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rsp) == 0x5D8)",
    "C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rax) == 0x5F8)",
):
    assert token in svm_h, f"missing layout invariant: {token}"

for token in ("SvmAsmLaunchGuest", "SvmAsmEject", "SvmDispatchExit"):
    assert token in svm_c or token in svm_h, f"missing C contract: {token}"

for token in ("vmrun", "vmmcall", "clgi", "stgi", "SvmAsmLaunchGuest", "SvmAsmEject"):
    assert token.lower() in svm_asm.lower(), f"missing asm primitive: {token}"

assert "STATUS_NOT_IMPLEMENTED" not in svm_c, "B0 stub still active"
assert "svm_arch.asm" in build and "svm_arch.obj" in build, "SVM asm absent from build"
print("B1 structural gate: PASS")
