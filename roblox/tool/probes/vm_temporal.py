#!/usr/bin/env python3
"""vm_temporal.py — E2 (v1.35): invariante TEMPORAL. Um lua_State em execucao tem campos que mudam
entre duas leituras; estruturas mortas nao mudam. Classe nova (nao estrutural).

Uso: vm_temporal.py <pid> <reg_from> <reg_to> [intervalo_s]
Saida: por candidato, quantos campos de 8 B mudaram e em quais offsets.
"""
import ctypes as C
import struct
import sys
import time
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 28696
RF = int(sys.argv[2]) if len(sys.argv) > 2 else 600
RT = int(sys.argv[3]) if len(sys.argv) > 3 else 900
GAP = float(sys.argv[4]) if len(sys.argv) > 4 else 2.0
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"TEMP pid={PID} FAIL OpenProcess err={C.get_last_error()}")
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

    cands = []
    for ridx, (rb, rs) in enumerate(regs):
        if ridx < RF or ridx >= RT:
            continue
        for off in range(0, rs, PAGE):
            b = rd(rb + off, PAGE)
            if not b:
                continue
            for i in range(0, PAGE - 0x90, 8):
                L = rb + off + i
                P = struct.unpack_from("<Q", b, i + 0x80)[0]
                if P < 0x10000 or P % 8 or P > 0x7FFFFFFFFFFF or abs(P - L) <= 0x1000:
                    continue
                pm = rd(P, 8)
                if not pm or struct.unpack_from("<Q", pm, 0)[0] != L:
                    continue
                fs = rd(L + 0x68, 8)
                ts = struct.unpack_from("<Q", fs, 0)[0] if fs else 0
                if ts < 0x10000:
                    continue
                hdr, txt = rd(ts, 0x20), rd(ts + 0x10, 32)
                if not hdr or not txt:
                    continue
                if sum(1 for c in hdr[:16] if c < 32 or c > 126) < 6:
                    continue
                pr = 0
                for c in txt:
                    if 32 <= c < 127:
                        pr += 1
                    else:
                        break
                if pr >= 8:
                    cands.append((L, P, txt[:pr].decode("latin1")))

    print(f"TEMP pid={PID} regs={RF}..{RT} candidatos={len(cands)}")
    snap = {L: rd(L, 0x400) for L, _, _ in cands}
    time.sleep(GAP)
    res = []
    for L, P, s in cands:
        b2 = rd(L, 0x400)
        b1 = snap.get(L)
        if not b1 or not b2:
            continue
        ch = [o for o in range(0, 0x400, 8)
              if struct.unpack_from("<Q", b1, o)[0] != struct.unpack_from("<Q", b2, o)[0]]
        res.append((len(ch), L, P, s, ch))
    res.sort(reverse=True)
    for n, L, P, s, ch in res[:10]:
        print(f"TEMP pid={PID}   L=0x{L:X} l_G=0x{P:X} campos_alterados={n} offs={[hex(x) for x in ch[:6]]} texto={s!r}")
    print(f"TEMP pid={PID} VERDICT " + (f"ESTADO_VIVO={res[0][0]}" if res and res[0][0] else "NENHUM_CAMPO_MUDOU")
          + f" (gap={GAP}s)")
    return 0 if res and res[0][0] else 3


if __name__ == "__main__":
    sys.exit(main())