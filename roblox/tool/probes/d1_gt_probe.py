#!/usr/bin/env python3
"""d1_gt_probe.py — ORDEM v1.41 ROTA A (diagnostico): despejo do VIZINHANCA de cada slot que guarda o
DataModel, para MEDIR o layout do Node (onde esta' a chave) em vez de presumir.

Uso: d1_gt_probe.py <pid> [--n 5]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PYEXE = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    n = 5
    if "--n" in sys.argv:
        n = int(sys.argv[sys.argv.index("--n") + 1])
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)

    def rd(va, ln):
        bb = C.create_string_buffer(ln)
        g = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), bb, ln, C.byref(g)) and g.value >= ln:
            return bb.raw
        return None

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    cli = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in cli.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = rd(base + 0x3C, 4)
    e = struct.unpack("<I", pe)[0] if pe else 0
    si = rd(base + e + 0x50, 4)
    isize = struct.unpack("<I", si)[0] if si else 0
    mlo, mhi = base, base + isize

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

    def needle(value):
        pat = struct.pack("<Q", value)
        hits = []
        for rb, rs in regs:
            off = 0
            while off < rs:
                want = min(0x100000, rs - off)
                b = rd(rb + off, want)
                if b is None:
                    sub = 0
                    while sub < want:
                        c = rd(rb + off + sub, min(PAGE, want - sub))
                        if c:
                            j = c.find(pat)
                            while j != -1:
                                if j % 8 == 0:
                                    hits.append(rb + off + sub + j)
                                j = c.find(pat, j + 1)
                        sub += PAGE
                else:
                    j = b.find(pat)
                    while j != -1:
                        if j % 8 == 0:
                            hits.append(rb + off + j)
                        j = b.find(pat, j + 1)
                off += want
        return hits

    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            dm = json.loads(line).get("datamodel", 0)
    slots = needle(dm)
    print(f"GTP pid={pid} dm=0x{dm:X} slots={len(slots)} modulo=[0x{mlo:X},0x{mhi:X})")

    def tstr_text(ts):
        hdr = rd(ts, 0x18)
        if not hdr:
            return None
        v0 = struct.unpack_from("<Q", hdr, 0)[0]
        ln = struct.unpack_from("<I", hdr, 0x10)[0]
        if not (mlo <= v0 < mhi) or not (1 <= ln <= 40):
            return None
        t = rd(ts + 0x10, ln)
        return t.decode("latin1") if t else None

    for s in slots[:n]:
        blob = rd(s - 0x40, 0x60)
        print(f"--- slot 0x{s:X} (dm aqui) ; hex de -0x40 a +0x20")
        if blob:
            for k in range(0, 0x60, 16):
                print(f"    {s - 0x40 + k:016X}: {blob[k:k+16].hex()}")
        for k in range(0, 0x60, 8):
            va = s - 0x40 + k
            v = struct.unpack_from("<Q", blob, k)[0] if blob else 0
            if v == 0:
                continue
            tag = ""
            if mlo <= v < mhi:
                tag = "MODULO"
            elif LO < v < HI:
                tag = "heap"
                txt = tstr_text(v)
                if txt:
                    tag = f"TSTRING:'{txt}'"
            if tag:
                print(f"    [{k - 0x40:+03d}] 0x{va:X} = 0x{v:X} {tag}")
        # quem guarda o proprio slot (para achar o Node/next)
        print(f"    REFS_para_slot={len(needle(s))}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
