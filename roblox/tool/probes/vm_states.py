#!/usr/bin/env python3
"""vm_states.py — E2 (v1.35): enumera TODOS os candidatos a lua_State do heap RW privado usando duas
invariantes independentes:

  I-E estrutural: [L+0x80]=P legivel e [P+0x00]=L (mainthread volta)
  I-S semantica : [L+0x68] aponta para objeto com cabecalho binario ([0] ponteiro, [8] hash nao-ASCII)
                  e texto imprimivel a partir de +0x10 (>=8 chars)

Diferenca de vm_heap_scan: la o criterio era so' ponteiro legivel; aqui exige o TString.
Grava resultado por faixa de regioes (parciais) para nao perder progresso.
Uso: vm_states.py <pid> <reg_from> <reg_to>
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
R_FROM = int(sys.argv[2]) if len(sys.argv) > 2 else 0
R_TO = int(sys.argv[3]) if len(sys.argv) > 3 else 10 ** 9
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"STATES pid={PID} FAIL OpenProcess err={C.get_last_error()}")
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

    pages = 0
    cands = []
    for ridx, (rb, rs) in enumerate(regs):
        if ridx < R_FROM or ridx >= R_TO:
            continue
        for off in range(0, rs, PAGE):
            b = rd(rb + off, PAGE)
            if not b:
                continue
            pages += 1
            for i in range(0, PAGE - 0x90, 8):
                L = rb + off + i
                P = struct.unpack_from("<Q", b, i + 0x80)[0]
                if P < 0x10000 or P % 8 or P > 0x7FFFFFFFFFFF:
                    continue
                if abs(P - L) <= 0x1000:        # v1.35: global_State e' alocacao separada, nao vizinho
                    continue
                pm = rd(P, 8)
                if not pm or struct.unpack_from("<Q", pm, 0)[0] != L:
                    continue
                fs = rd(L + 0x68, 8)
                if not fs:
                    continue
                ts = struct.unpack_from("<Q", fs, 0)[0]
                if ts < 0x10000 or ts % 8 or ts > 0x7FFFFFFFFFFF:
                    continue
                hdr = rd(ts, 0x20)
                txt = rd(ts + 0x10, 32)
                if not hdr or not txt:
                    continue
                nonascii = sum(1 for c in hdr[:16] if c < 32 or c > 126)
                printable = 0
                for c in txt:
                    if 32 <= c < 127:
                        printable += 1
                    else:
                        break
                if nonascii >= 6 and printable >= 8:      # cabecalho binario + texto legivel
                    # v1.35: layout por uso — procurar campo que aponte para pilha plausivel
                    # (StkId/TValue: tag de tipo em 0..9 com passo 16 bytes)
                    lay = []
                    for lo2 in range(0, 0x400, 8):
                        v = struct.unpack_from("<Q", b, i + lo2)[0] if (i + lo2 + 8) <= len(b) else 0
                        if v < 0x10000 or v % 8 or v > 0x7FFFFFFFFFFF:
                            continue
                        sb = rd(v, 0x80)
                        if not sb:
                            continue
                        tags = [sb[k] for k in range(0, 0x80, 16)]
                        ok_tags = sum(1 for t in tags if t <= 9)
                        if ok_tags >= 5:
                            lay.append((lo2, v, ok_tags))
                    cands.append((L, P, ts, txt[:printable].decode("latin1"), lay))
    print(f"STATES pid={PID} regs={R_FROM}..{R_TO} paginas={pages} candidatos={len(cands)}")
    for L, P, ts, s, lay in cands[:12]:
        print(f"STATES pid={PID}   L=0x{L:X} l_G=0x{P:X} tstring=0x{ts:X} texto={s!r} campos_pilha={len(lay)}")
        for off2, v2, n2 in lay[:3]:
            print(f"STATES pid={PID}     campo_+0x{off2:X} -> 0x{v2:X} (tags_ok={n2}/8)")
    print(f"STATES pid={PID} VERDICT candidatos_semanticos={len(cands)} cobertura_MB={pages * 4 // 1024}")
    return 0 if cands else 3


if __name__ == "__main__":
    sys.exit(main())