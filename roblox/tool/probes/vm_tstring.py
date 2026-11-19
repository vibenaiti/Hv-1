#!/usr/bin/env python3
"""vm_tstring.py — E2 R3, 7a passada (v1.34): ancora semantica por TString.

Sem DataModel nao ha' lista de scripts (medido: --mode scripts = 0 entradas). O insumo alternativo e'
uma string internada que existe em qualquer VM Roblox, com conteudo improvavel como ruido: "Signal".

Passos:
  1) varrer regioes RW privadas atras de b"Signal";
  2) validar cabecalho de TString: o campo de comprimento (len) imediatamente antes dos bytes deve ser 6
     (procura em len_off -8 e -12, tolerando hash antes do len);
  3) contar PONTEIROS (8 bytes LE) para cada TString candidata na mesma janela -> prova de que ela esta'
     referenciada por uma tabela (stringtable de algum global_State).
Saida com pid; exit 0 se achou TString valida e >=1 ponteiro.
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
NEEDLE = sys.argv[3].encode() if len(sys.argv) > 3 else b"Signal"
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"TSTR pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    addr, mbi = 0, MBI()
    regions = []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x10000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regions.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    buf = C.create_string_buffer(PAGE)
    got = C.c_size_t(0)
    pages = 0
    tstrings = []           # (va_dos_bytes, len_field_off)
    window = []             # (va, bytes) para a 2a passada
    for rbase, rsize in regions:
        for off in range(0, rsize, PAGE):
            if pages >= MAXPAGES:
                break
            a = rbase + off
            if not k32.ReadProcessMemory(h, C.c_void_p(a), buf, PAGE, C.byref(got)) or got.value != PAGE:
                continue
            pages += 1
            b = buf.raw
            window.append((a, b))
            i = b.find(NEEDLE)
            while i != -1:
                ok = False
                for back in (8, 12, 16):
                    if i - back >= 0:
                        ln = struct.unpack_from("<Q", b, i - back)[0]
                        if ln == len(NEEDLE):
                            ok = True
                            break
                if ok:
                    tstrings.append((a + i, back))
                i = b.find(NEEDLE, i + 1)
        if pages >= MAXPAGES:
            break

    print(f"TSTR pid={PID} needle={NEEDLE.decode()} paginas={pages} regioes={len(regions)} "
          f"tstrings_validas={len(tstrings)}")
    for tva, back in tstrings[:5]:
        print(f"TSTR pid={PID}   tstring bytes_va=0x{tva:X} len_off=-0x{back:X} len={len(NEEDLE)}")

    ptr = 0
    refs = []
    for tva, _ in tstrings:
        needle8 = struct.pack("<Q", tva)
        for a, b in window:
            j = b.find(needle8)
            while j != -1:
                ptr += 1
                if len(refs) < 5:
                    refs.append((a + j, tva))
                j = b.find(needle8, j + 1)
    print(f"TSTR pid={PID} ponteiros_para_tstring={ptr}")
    for sva, tva in refs:
        print(f"TSTR pid={PID}   ref slot_va=0x{sva:X} -> tstring=0x{tva:X}")
    print(f"TSTR pid={PID} VERDICT {'ANCORA_TSTRING_OK' if (tstrings and ptr) else 'SEM_ANCORA'} "
          f"tstrings={len(tstrings)} ponteiros={ptr}")
    return 0 if (tstrings and ptr) else 3


if __name__ == "__main__":
    sys.exit(main())