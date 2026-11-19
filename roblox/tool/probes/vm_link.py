#!/usr/bin/env python3
"""vm_link.py — E2 R3, 8a passada (v1.34): liga a ancora semantica aos candidatos de lua_State.

Passos (numa unica varredura de janela, para os enderecos serem coerentes):
  1) achar `\\0Signal\\0` exato e os slots que apontam para ele (balde de hash da string table);
  2) colher candidatos a lua_State com I1..I4 e k==0 (mainthread em global_State+0x00);
  3) para cada candidato, ler 0x200 bytes e procurar algum qword que caia na REGIAO da tabela
     (janela de +-4 MB ao redor dos slots de referencia).
Aceite: >=1 candidato ligado a ancora -> ancora semantica e estrutura no MESMO estado.
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
MAXPAGES = int(sys.argv[2]) if len(sys.argv) > 2 else 30000
# v1.35 R6: faixa de regioes para varrer 100% do heap em passadas (indices inteiros).
R_FROM = int(sys.argv[3]) if len(sys.argv) > 3 else 0
R_TO = int(sys.argv[4]) if len(sys.argv) > 4 else 10 ** 9
PAGE = 4096
NEEDLE = b"\x00Signal\x00"


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"LINK pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    addr, mbi = 0, MBI()
    regs = []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    buf = C.create_string_buffer(PAGE)
    got = C.c_size_t(0)
    win, pages = [], 0
    for ridx, (rb, rs) in enumerate(regs):
        if ridx < R_FROM or ridx >= R_TO:
            continue
        for off in range(0, rs, PAGE):
            if pages >= MAXPAGES:
                break
            a = rb + off
            if not k32.ReadProcessMemory(h, C.c_void_p(a), buf, PAGE, C.byref(got)) or got.value != PAGE:
                continue
            pages += 1
            win.append((a, buf.raw))
        if pages >= MAXPAGES:
            break
    print(f"LINK pid={PID} paginas={pages} janela_MB={pages * PAGE / (1 << 20):.0f}")

    # 1) ancora semantica
    ids = []
    for a, b in win:
        i = b.find(NEEDLE)
        while i != -1:
            ids.append(a + i + 1)
            i = b.find(NEEDLE, i + 1)
    refs = []
    for tva in ids:
        n = struct.pack("<Q", tva)
        for a, b in win:
            j = b.find(n)
            while j != -1:
                refs.append((a + j, tva))
                j = b.find(n, j + 1)
    print(f"LINK pid={PID} ids_\\0Signal\\0={len(ids)} refs={len(refs)}")
    if not refs:
        print(f"LINK pid={PID} VERDICT SEM_REF (ancora sem tabela)")
        return 3
    # v1.34: com +-4 MB o teste dava 70/413 "ligados" e o campo casado era o next do GC (ruido).
    # Criterio apertado: o campo tem de apontar para a PAGINA que contem o slot do balde de hash.
    lo = min(s for s, _ in refs) & ~0xFFF
    hi = (max(s for s, _ in refs) | 0xFFF) + 1
    slot_set = set(s for s, _ in refs)               # v1.35 R5.2: enderecos exatos dos slots do balde

    # 2+3) candidatos e teste de ligacao
    cands = []
    linked = []
    for a, b in win:
        for i in range(0, PAGE - 0x90, 8):
            L = a + i
            P = struct.unpack_from("<Q", b, i + 0x80)[0]
            if P < 0x10000 or P % 8 or P > 0x7FFFFFFFFFFF:
                continue
            pb = C.create_string_buffer(0x50)
            g2 = C.c_size_t(0)
            if not k32.ReadProcessMemory(h, C.c_void_p(P), pb, 0x50, C.byref(g2)):
                continue
            if struct.unpack_from("<Q", pb.raw, 0)[0] != L:
                continue                                    # k==0: mainthread em l_G+0x00
            cands.append((L, P))
            # ligacao: campo do candidato apontando para a regiao da tabela
            # a string table mora no global_State (l_G = P), nao no lua_State: varrer P
            cb = C.create_string_buffer(0x400)
            g3 = C.c_size_t(0)
            if not k32.ReadProcessMemory(h, C.c_void_p(P), cb, 0x400, C.byref(g3)):
                continue
            for off in range(0, 0x400, 8):
                v = struct.unpack_from("<Q", cb.raw, off)[0]
                if v in slot_set:                    # v1.35 R5.2: tem de ser o SLOT do balde, nao a pagina
                    linked.append((L, off, v))
                    break
    print(f"LINK pid={PID} candidatos_k0={len(cands)} regiao_tabela=[0x{lo:X},0x{hi:X})")
    for L, off, v in linked[:6]:
        print(f"LINK pid={PID}   LIGADO L=0x{L:X} l_G_campo_+0x{off:X}=0x{v:X}")
    print(f"LINK pid={PID} VERDICT {'LIGADO' if linked else 'SEM_LIGACAO'} ligados={len(linked)}")
    return 0 if linked else 3


if __name__ == "__main__":
    sys.exit(main())