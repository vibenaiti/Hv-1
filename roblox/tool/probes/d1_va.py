#!/usr/bin/env python3
"""d1_va.py — despejo anotado de uma VA (ou varias) do alvo vivo. Read-only.

Uso: d1_va.py <pid> <va_hex> [va_hex ...] [--win 0x80]
Anota cada qword: MODULO_img/fora, exec, ascii, int, heap ptr; mostra hex das linhas.
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
WIN_LO, WIN_HI = 0x7FF000000000, 0x7FFFFFFFFFFF
PAGE_EXECUTE = 0x10


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    vas = [int(a, 16) for a in sys.argv[2:] if not a.startswith("--")]
    win = 0x80
    if "--win" in sys.argv:
        win = int(sys.argv[sys.argv.index("--win") + 1], 16)

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"VA FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def mbi(va):
        m = MBI()
        if k32.VirtualQueryEx(h, C.c_void_p(va), C.byref(m), C.sizeof(m)):
            return m
        return None

    st = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in st.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = rd(base + 0x3C, 4)
    e_lfanew = struct.unpack("<I", pe)[0] if pe else 0
    soim = rd(base + e_lfanew + 0x50, 4)
    size = struct.unpack("<I", soim)[0] if soim else 0
    lo, hi = base, base + size
    print(f"VA pid={pid} modulo=[0x{lo:X},0x{hi:X})")

    for va in vas:
        m = mbi(va)
        mb = (m.BaseAddress or 0) if m else 0
        msz = m.RegionSize if m else 0
        mp = m.Protect if m else 0
        mt = m.Type if m else 0
        print(f"--- VA 0x{va:X} rva=0x{va-lo:X} in_img={lo <= va < hi} "
              f"protect=0x{mp:X} type=0x{mt:X} regiao=[0x{mb:X},0x{mb+msz:X}) "
              f"exec={bool(mp & PAGE_EXECUTE)}")
        blob = rd(va - win // 2, win)
        if not blob:
            print("   ILEGIVEL")
            continue
        for k in range(0, win, 16):
            print(f"   {va - win // 2 + k:016X}: {blob[k:k+16].hex()}")
        for k in range(0, win, 8):
            v = struct.unpack_from("<Q", blob, k)[0]
            if v == 0:
                continue
            if WIN_LO <= v <= WIN_HI:
                sub = mbi(v)
                tag = (f"MODULO_img rva=0x{v-lo:X} exec={bool((sub.Protect if sub else 0) & PAGE_EXECUTE)}"
                       if lo <= v < hi else "MODULO_fora")
            elif 0x10000 < v < WIN_HI:
                tag = "heap"
            else:
                bs = struct.pack("<Q", v)
                tag = "ascii:" + bs.decode() if all(0x20 <= b < 0x7F for b in bs) else "int:%d" % v
            print(f"      [0x{k:03X}] = 0x{v:016X} {tag}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
