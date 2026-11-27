#!/usr/bin/env python3
"""vm_ptr_xref.py — E2 R3' (v1.36): XREF DE DADOS. Procura em memoria o VALOR de um endereco de funcao
(ponteiro em tabela/vtable), que e' como um caminho indireto e' alcancado.

  --scope module : varre as paginas legiveis de um modulo [base, base+size)
  --scope heap   : varre as paginas RW privadas (opcional, mais lento)

Controle positivo: no sintetico, o programa guarda &synth_errorlike num array global; logo o scanner
TEM de achar >=1 ocorrencia do valor. Sem isso, veredito = INSTRUMENTO_INVALIDO.
Uso: vm_ptr_xref.py <pid> <alvo_hex> [module|heap] [base_hex] [size_hex]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1])
ALVO = int(sys.argv[2], 16)
SCOPE = sys.argv[3] if len(sys.argv) > 3 else "module"
BASE = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x7FF7C6BC0000
SIZE = int(sys.argv[5], 16) if len(sys.argv) > 5 else 0x9368000
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"PXR pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    needle = struct.pack("<Q", ALVO)
    hits = []
    pages = 0
    if SCOPE == "module":
        for off in range(0, SIZE, PAGE):
            b = rd(BASE + off, PAGE)
            if not b:
                continue
            pages += 1
            j = b.find(needle)
            while j != -1:
                hits.append(BASE + off + j)
                j = b.find(needle, j + 1)
        print(f"PXR pid={PID} scope=module alvo=0x{ALVO:X} paginas_legiveis={pages} "
              f"de={SIZE // PAGE} ocorrencias={len(hits)}")
    else:
        addr, mbi, regs = 0, MBI(), []
        while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
            if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                    and mbi.Protect in (0x04, 0x40, 0x08)):
                regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
            addr = (mbi.BaseAddress or 0) + mbi.RegionSize
            if addr > 0x7FFFFFFFFFFF:
                break
        for rb, rs in regs:
            for off in range(0, rs, PAGE):
                b = rd(rb + off, PAGE)
                if not b:
                    continue
                pages += 1
                j = b.find(needle)
                while j != -1:
                    hits.append(rb + off + j)
                    j = b.find(needle, j + 1)
        print(f"PXR pid={PID} scope=heap alvo=0x{ALVO:X} paginas={pages} ocorrencias={len(hits)}")

    for a in hits[:10]:
        print(f"PXR pid={PID}   slot=0x{a:X} (offset_na_pagina=0x{a & 0xFFF:X})")
    print(f"PXR pid={PID} VERDICT " + (f"XREF_DADOS_ENCONTRADO n={len(hits)}" if hits else "SEM_XREF_DE_DADOS"))
    return 0 if hits else 3


if __name__ == "__main__":
    sys.exit(main())