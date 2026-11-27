#!/usr/bin/env python3
"""vm_from_string.py — E2 (v1.35): direcao INVERSA. Em vez de partir de um candidato a lua_State e torcer
para um campo cair numa string, parte de uma string que se sabe ser da VM (`__index`) e sobe:

  1. achar o texto NUL-delimitado;
  2. calcular o objeto TString (texto - 0x10, cabecalho medido) e VALIDAR o cabecalho;
  3. achar os slots que apontam para esse objeto;
  4. para cada slot, achar quem aponta para a pagina do slot (o array/container);
  5. testar se o container e um global_State: [C+0] = L e [L+0x80] = C.

Uso: vm_from_string.py <pid> [needle] [max_paginas]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 28696
NEEDLE = sys.argv[2].encode() if len(sys.argv) > 2 else b"__index"
MAXP = int(sys.argv[3]) if len(sys.argv) > 3 else 30000
PAGE = 4096
NUL = b"\x00" + NEEDLE + b"\x00"


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"FSTR pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    addr, mbi, regs = 0, MBI(), []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    win, pages = [], 0
    for rb, rs in regs:
        if pages >= MAXP:
            break
        for off in range(0, rs, PAGE):
            b = rd(rb + off, PAGE)
            if not b:
                continue
            pages += 1
            win.append((rb + off, b))
        if pages >= MAXP:
            break
    print(f"FSTR pid={PID} needle={NEEDLE.decode()} paginas={pages} MB={pages * 4 // 1024}")

    # 1+2) texto e objeto
    objs = []
    for a, b in win:
        i = b.find(NUL)
        while i != -1:
            V = a + i + 1
            obj = V - 0x10
            hdr = rd(obj, 0x20)
            if hdr and sum(1 for c in hdr[:8] if c < 32 or c > 126) >= 4 and \
               all(32 <= c < 127 for c in NEEDLE):
                objs.append(obj)
            i = b.find(NUL, i + 1)
    print(f"FSTR pid={PID} objetos_TString_validados={len(objs)} {[hex(o) for o in objs[:5]]}")
    if not objs:
        print(f"FSTR pid={PID} VERDICT SEM_OBJETO")
        return 3

    # 3) slots que apontam para os objetos
    slots = []
    for obj in objs:
        n = struct.pack("<Q", obj)
        for a, b in win:
            j = b.find(n)
            while j != -1:
                slots.append((a + j, obj))
                j = b.find(n, j + 1)
    print(f"FSTR pid={PID} slots_apontando_para_objeto={len(slots)}")
    for s, o in slots[:8]:
        print(f"FSTR pid={PID}   slot=0x{s:X} -> obj=0x{o:X} offset_na_pagina=0x{s & 0xFFF:X}")

    # 4+5) quem aponta para a pagina do slot e teste de global_State
    chains = []
    for s, o in slots:
        pg = s & ~0xFFF
        for a, b in win:
            for k in range(0, PAGE - 8, 8):
                v = struct.unpack_from("<Q", b, k)[0]
                if v != pg and v != s:
                    continue
                Cp = a + k
                # candidato a container: a base pode estar antes do campo; testa P = Cp, Cp-8, ...
                for back in (0, 8, 16, 24, 32, 40, 48, 56, 64):
                    P = Cp - back
                    if P <= 0:
                        continue
                    pm = rd(P, 8)
                    if not pm:
                        continue
                    L = struct.unpack_from("<Q", pm)[0]
                    if L < 0x10000 or L % 8 or L > 0x7FFFFFFFFFFF:
                        continue
                    lm = rd(L + 0x80, 8)
                    if lm and struct.unpack_from("<Q", lm)[0] == P:
                        chains.append((o, s, P, L))
                        break
    print(f"FSTR pid={PID} cadeias_completas={len(chains)}")
    for o, s, P, L in chains[:6]:
        print(f"FSTR pid={PID}   CADEIA tstring=0x{o:X} slot=0x{s:X} -> global_State=0x{P:X} lua_State=0x{L:X}")
    print(f"FSTR pid={PID} VERDICT " + (f"CADEIA_COMPLETA n={len(chains)}" if chains else "SEM_CADEIA_COMPLETA"))
    return 0 if chains else 3


if __name__ == "__main__":
    sys.exit(main())