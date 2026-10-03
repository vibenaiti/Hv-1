#!/usr/bin/env python3
"""Regression gate for LAR -> AMD VMCB compressed segment attributes."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = r'''
#include "hvcore/inc/hv_svm_bits.h"
_Static_assert(SVM_LAR_TO_ATTR(0x00209B00ULL) == 0x029B, "64-bit CS.L must be VMCB bit 9");
_Static_assert(SVM_LAR_TO_ATTR(0x00409300ULL) == 0x0493, "SS D/B must be VMCB bit 10");
_Static_assert(SVM_LAR_TO_ATTR(0x00C09300ULL) == 0x0C93, "D/B+G must occupy VMCB bits 10+11");
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / "lar_attr.c"
    obj = Path(td) / "lar_attr.obj"
    c.write_text(source)
    cl = shutil.which("cl")
    if cl is None:
        candidates = sorted(
            Path(r"C:\Program Files (x86)\Microsoft Visual Studio").glob(
                r"2022\*\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe"
            ),
            reverse=True,
        )
        assert candidates, "MSVC cl.exe not found"
        cl = str(candidates[0])
    subprocess.run(
        [cl, "/nologo", "/W4", "/WX", "/std:c17", "/TC", "/c", "/I", str(root), str(c), f"/Fo{obj}"],
        check=True,
    )
print("SVM LAR attribute regression: PASS")
