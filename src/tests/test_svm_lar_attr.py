#!/usr/bin/env python3
"""Regression gate for LAR -> AMD VMCB compressed segment attributes."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = r'''
#include "hvcore/inc/hv_svm_bits.h"
_Static_assert(SVM_LAR_TO_ATTR(0x00209B00ULL) == 0x029B, "64-bit CS.L must be VMCB bit 9");
_Static_assert(SVM_LAR_TO_ATTR(0x00409300ULL) == 0x0493, "SS D/B must be VMCB bit 10");
_Static_assert(SVM_LAR_TO_ATTR(0x00C09300ULL) == 0x0C93, "D/B+G must occupy VMCB bits 10+11");
int main(void) { return 0; }
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / "lar_attr.c"
    exe = Path(td) / "lar_attr"
    c.write_text(source)
    subprocess.run(
        ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(root), str(c), "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
print("SVM LAR attribute regression: PASS")
