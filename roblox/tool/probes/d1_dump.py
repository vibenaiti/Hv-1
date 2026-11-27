#!/usr/bin/env python3
"""d1_dump.py — despejo bruto de estruturas (para D1 v1.39): bc e inst dos scripts do censo.

Uso: d1_dump.py <pid> <nome> [--win 0x200]
Imprime, para o script: inst, bc, inst+0x100..0x180, e bc+0x0..win como qwords anotados
(ptr_no_modulo / ascii / int / zero / outro) + hex das primeiras 0x80.
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
WIN_LO, WIN_HI = 0x7FF000000000, 0x7FFFFFFFFFFF


def census(pid):
    out = subprocess.run([HV2CTL, "scripts", str(pid)], capture_output=True, text=True, timeout=300).stdout
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("{") and '"scripts"' in line:
            return json.loads(line).get("scripts", [])
    return []


def main():
    pid = int(sys.argv[1])
    name = sys.argv[2]
    win = 0x200
    if "--win" in sys.argv:
        win = int(sys.argv[sys.argv.index("--win") + 1], 16)

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"DUMP FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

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

    def annot(v):
        if v == 0:
            return "zero"
        if WIN_LO <= v <= WIN_HI:
            return "MODULO" + ("_img" if lo <= v < hi else "_fora")
        bs = struct.pack("<Q", v)
        if all(0x20 <= b < 0x7F for b in bs):
            return "ascii:" + bs.decode()
        if v < 0x100000000:
            return "int32:%d" % v
        return "outro"

    s = [x for x in census(pid) if x.get("name") == name]
    if not s:
        print("DUMP SEM_ALVO")
        return 3
    s = s[0]
    inst = int(s["inst"], 16)
    bc = int(s["bc"], 16)
    print(f"DUMP pid={pid} '{name}' class={s['class']} inst=0x{inst:X} bc=0x{bc:X} "
          f"hash_censo={s.get('hash')} hdr_censo={s.get('hdr')}")
    print(f"DUMP modulo=[0x{lo:X},0x{hi:X})")
    for label, va, n in (("INST+0x100", inst + 0x100, 0x80), ("BC", bc, win)):
        blob = rd(va, n)
        print(f"--- {label} @0x{va:X} len=0x{n:X} ok={blob is not None}")
        if not blob:
            continue
        for k in range(0, min(n, 0x80), 16):
            print(f"   +0x{k:03X}: {blob[k:k+16].hex()}")
        for k in range(0, n, 8):
            v = struct.unpack_from("<Q", blob, k)[0]
            a = annot(v)
            if a != "zero":
                print(f"   [0x{k:03X}] = 0x{v:016X}  {a}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
