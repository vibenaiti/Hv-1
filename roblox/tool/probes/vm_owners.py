#!/usr/bin/env python3
"""vm_owners.py — E2 R2 (v1.36): parte da tabela de nomes internados (ancorada por `__index`) e testa
os DONOS: para cada ponteiro que entra na regiao da tabela, trata o endereco onde ele mora como possivel
campo de um `global_State` e testa bases B = holder - k (k = 0..0x100) contra a invariante:

    [B+0x00] = L (lua_State)   e   [L+0x80] == B

Controle positivo: --control <va_do_global_State> no sintetico (deve achar a cadeia).
Uso: vm_owners.py <pid> [max_paginas] [--control <va>]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 28696
MAXP = int(sys.argv[2]) if len(sys.argv) > 2 else 20000
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"OWN pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def test_base(B):
        q = rd(B, 8)
        if not q:
            return None
        L = struct.unpack("<Q", q)[0]
        if not (0x10000 < L < 0x7FFFFFFFFFFF and L % 8 == 0):
            return None
        lm = rd(L + 0x80, 8)
        if not lm:
            return None
        if struct.unpack("<Q", lm)[0] != B:
            return None
        return L

    if "--control" in sys.argv:
        va = int(sys.argv[sys.argv.index("--control") + 1], 16)
        L = test_base(va)
        print(f"OWN pid={PID} CONTROL base=0x{va:X} -> {'lua_State=0x%X' % L if L else 'sem cadeia'}")
        print("OWN VERDICT " + ("CONTROLE_PASSOU" if L else "CONTROLE_FALHOU"))
        return 0 if L else 3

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
    print(f"OWN pid={PID} paginas={pages} MB={pages * 4 // 1024}")

    # 1) ancora: objeto TString de __index
    objs = []
    for a, b in win:
        i = b.find(b"\x00__index\x00")
        while i != -1:
            V = a + i + 1
            hdr = rd(V - 0x10, 0x20)
            if hdr and sum(1 for c in hdr[:8] if c < 32 or c > 126) >= 4:
                objs.append(V - 0x10)
            i = b.find(b"\x00__index\x00", i + 1)
    print(f"OWN pid={PID} objetos={len(objs)} {[hex(o) for o in objs[:3]]}")
    if not objs:
        print(f"OWN pid={PID} VERDICT SEM_ANCORA")
        return 3

    # 2) slots da tabela e 3) donos (ponteiros para a pagina dos slots)
    slots = []
    for obj in objs:
        n = struct.pack("<Q", obj)
        for a, b in win:
            j = b.find(n)
            while j != -1:
                slots.append(a + j)
                j = b.find(n, j + 1)
    print(f"OWN pid={PID} slots={len(slots)} {[hex(s) for s in slots[:5]]}")
    pgs = sorted(set(s & ~0xFFF for s in slots))
    holders = []
    for pg in pgs:
        for a, b in win:
            for k in range(0, PAGE - 8, 8):
                if struct.unpack_from("<Q", b, k)[0] == pg:
                    holders.append(a + k)
    print(f"OWN pid={PID} paginas_da_tabela={[hex(p) for p in pgs[:4]]} holders={len(holders)}")

    # 4) teste de base em cada holder
    chains = []
    for H in holders:
        for back in range(0, 0x108, 8):
            B = H - back
            if B <= 0:
                continue
            L = test_base(B)
            if L:
                chains.append((B, L, H, back))
                break
    print(f"OWN pid={PID} cadeias={len(chains)}")
    for B, L, H, back in chains[:8]:
        print(f"OWN pid={PID}   CADEIA global_State=0x{B:X} lua_State=0x{L:X} (holder=0x{H:X} back=0x{back:X})")
    print(f"OWN pid={PID} VERDICT " + (f"CADEIA_COMPLETA n={len(chains)}" if chains else "SEM_CADEIA_COMPLETA"))
    return 0 if chains else 3


if __name__ == "__main__":
    sys.exit(main())