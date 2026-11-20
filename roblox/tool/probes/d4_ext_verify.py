#!/usr/bin/env python3
"""d4_ext_verify.py — verificacao EXTERNA (out-of-process, read-only) do write de D4.

Le, pela memoria do CLIENTE (OpenProcess+RPM), o CFrame/posicao do primitivo de um Part:
  part --[+0x178]--> prim ; prim+0xd4 = 3 floats (posicao), prim+0xb0 = 9 floats (rotacao)
Nao usa a Ponte: e' o instrumento de fora provando que o valor escrito esta' na memoria do cliente.

Uso: d4_ext_verify.py <pid> <partva_hex> [partva_hex ...] [--want x,y,z]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

OFF_PART_PRIM = 0x178
OFF_PRIM_ROT = 0xB0
OFF_PRIM_POS = 0xD4


def main():
    pid = int(sys.argv[1])
    args = sys.argv[2:]
    vas = []
    want = None
    i = 0
    while i < len(args):
        if args[i] == "--want":
            want = [float(x) for x in args[i + 1].split(",")]
            i += 2
            continue
        vas.append(int(args[i], 16))
        i += 1
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"EXT FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    print(f"EXT pid={pid} want={want}")
    for va in vas:
        p = rd(va + OFF_PART_PRIM, 8)
        if not p:
            print(f"EXT part=0x{va:X} FAIL leitura do primitivo")
            continue
        prim = struct.unpack("<Q", p)[0]
        pos = rd(prim + OFF_PRIM_POS, 12)
        rot = rd(prim + OFF_PRIM_ROT, 36)
        if not pos:
            print(f"EXT part=0x{va:X} prim=0x{prim:X} FAIL leitura da posicao")
            continue
        xyz = struct.unpack("<3f", pos)
        m = "n/a"
        if want:
            m = str(all(abs(xyz[i] - want[i]) < 0.01 for i in range(3)))
        print(f"EXT part=0x{va:X} prim=0x{prim:X} pos=({xyz[0]:.3f},{xyz[1]:.3f},{xyz[2]:.3f}) "
              f"rot_ok={rot is not None} match_want={m}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
