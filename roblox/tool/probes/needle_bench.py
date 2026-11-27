#!/usr/bin/env python3
"""needle_bench.py — D2 (v1.48): a MINHA agulha, com as MESMAS metricas do `hv_needle`, para comparar
instrumento x instrumento no mesmo instante (hits / MB_varridos / ms / MB/s).

Uso: needle_bench.py <pid> <va_hex>
"""
import ctypes as C
import struct
import sys
import time
from ctypes import wintypes as W

PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    val = int(sys.argv[2], 16)
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    regs, addr = [], 0
    while True:
        m = MBI()
        if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
            break
        b = m.BaseAddress or 0
        if m.State == 0x1000 and m.Type == 0x20000 and m.Protect in (0x04, 0x08, 0x40, 0x80):
            regs.append((b, m.RegionSize))
        addr = b + m.RegionSize
        if addr > HI:
            break
    total = sum(rs for _, rs in regs)

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) and g.value >= n:
            return bb.raw
        return None

    pat = struct.pack("<Q", val)
    t0 = time.time()
    hits, ok, fail, scanned = [], 0, 0, 0
    for rb, rs in regs:
        off = 0
        while off < rs:
            want = min(0x100000, rs - off)
            buf = rd(rb + off, want)
            if buf is None:
                sub = 0
                while sub < want:
                    c2 = rd(rb + off + sub, min(PAGE, want - sub))
                    if c2:
                        ok += 1
                        scanned += len(c2)
                        j = c2.find(pat)
                        while j != -1:
                            hits.append(rb + off + sub + j)
                            j = c2.find(pat, j + 1)
                    else:
                        fail += 1
                    sub += PAGE
            else:
                ok += 1
                scanned += len(buf)
                j = buf.find(pat)
                while j != -1:
                    hits.append(rb + off + j)
                    j = buf.find(pat, j + 1)
            off += want
    ms = (time.time() - t0) * 1000.0
    # re-leitura de cada hit (mesma garantia do hv_needle)
    reread = sum(1 for va in hits if rd(va, 8) == pat)
    print(f"BENCH python needre hits={len(hits)} reread_ok={reread} mb_scanned={scanned/1048576:.1f} "
          f"mb_total={total/1048576:.1f} ratio={scanned/total if total else 0:.3f} "
          f"reads_ok={ok} reads_fail={fail} ms={ms:.0f} mb_per_s={scanned/1048576/(ms/1000) if ms else 0:.1f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())