#!/usr/bin/env python3
"""vm_heap_scan.py — E2 R3, 6a passada (v1.34): candidato a lua_State por 2 invariantes.

Invariantes (independentes entre si):
  I1  o qword em [L+0x80] e' um ponteiro legivel (candidato a global_State*  l_G)
  I2  existe k em {0,8,...,0x40} tal que [[L+0x80]+k] == L   (mainthread aponta de volta)

Offset 0x80 vem do uso medido em vm_dump_fn2 (funcao de erro, rsi=rcx, mov rax,[rsi+0x80]).

Varre regioes MEM_COMMIT/MEM_PRIVATE/RW de tamanho >= 64 KB, pagina a pagina, com teto de paginas
para nao estourar o tempo. Imprime pid em cada linha e os contadores no fim.
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t

PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
MAXPAGES = int(sys.argv[2]) if len(sys.argv) > 2 else 40000
PAGE = 4096
OFF_LG = 0x80
K_SET = list(range(0, 0x48, 8))


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"HEAP pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    addr = 0
    regions = []
    mbi = MBI()
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x10000
                and mbi.Protect in (0x04, 0x40, 0x08)):          # RW, RW+guard-write, WC
            regions.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break
    print(f"HEAP pid={PID} regioes_RW_privadas={len(regions)} "
          f"MB={sum(s for _, s in regions) / (1 << 20):.1f}")

    pagebuf = C.create_string_buffer(PAGE)
    got = C.c_size_t(0)
    pages = 0
    i1_hits = 0
    cands = []
    kh = {}
    for rbase, rsize in regions:
        for off in range(0, rsize, PAGE):
            if pages >= MAXPAGES:
                break
            a = rbase + off
            ok = k32.ReadProcessMemory(h, C.c_void_p(a), pagebuf, PAGE, C.byref(got))
            if not ok or got.value != PAGE:
                continue
            pages += 1
            b = pagebuf.raw
            for i in range(0, PAGE - OFF_LG - 8, 8):
                L = a + i
                P = struct.unpack_from("<Q", b, i + OFF_LG)[0]
                if P < 0x10000 or P % 8 or P > 0x7FFFFFFFFFFF:
                    continue
                pb = C.create_string_buffer(0x50)
                g2 = C.c_size_t(0)
                if not k32.ReadProcessMemory(h, C.c_void_p(P), pb, 0x50, C.byref(g2)):
                    continue
                i1_hits += 1
                # I3: o outro campo medido por uso (+0x68) tambem aponta para memoria legivel
                q68 = struct.unpack_from("<Q", b, i + 0x68)[0]
                if q68 < 0x10000 or q68 % 8 or q68 > 0x7FFFFFFFFFFF:
                    continue
                tb = C.create_string_buffer(0x10); g3 = C.c_size_t(0)
                if not k32.ReadProcessMemory(h, C.c_void_p(q68), tb, 0x10, C.byref(g3)):
                    continue
                # I4: campo +0x18 (topo) alinhado a 16 e legivel
                q18 = struct.unpack_from("<Q", b, i + 0x18)[0]
                if q18 < 0x10000 or q18 % 16:
                    continue
                tb2 = C.create_string_buffer(0x10); g4 = C.c_size_t(0)
                if not k32.ReadProcessMemory(h, C.c_void_p(q18), tb2, 0x10, C.byref(g4)):
                    continue
                back = None
                for k in K_SET:
                    v = struct.unpack_from("<Q", pb.raw, k)[0]
                    if v == L:
                        back = k
                        break
                if back is not None:
                    kh[back] = kh.get(back, 0) + 1
                    cands.append((L, P))
                    if len(cands) <= 5:
                        print(f"HEAP pid={PID} CANDIDATO L=0x{L:X} l_G=0x{P:X} (I1+I2)")
        if pages >= MAXPAGES:
            break
    print(f"HEAP pid={PID} paginas_varridas={pages} teto={MAXPAGES} I1_passou={i1_hits} "
          f"candidatos_I1I2={len(cands)}")
    print(f"HEAP pid={PID} HISTOGRAMA_OFFSET_MAINTHREAD=" + ", ".join(f"0x{k:X}:{v}" for k, v in sorted(kh.items(), key=lambda kv: -kv[1])))
    print(f"HEAP pid={PID} VERDICT {'CANDIDATO_ENCONTRADO' if cands else 'SEM_CANDIDATO'} n={len(cands)}")
    return 0 if cands else 3


if __name__ == "__main__":
    sys.exit(main())