#!/usr/bin/env python3
"""dm_resolve.py — D1 (v1.38): resolvedor de DataModel NAO-CIRCULAR.

Duas validacoes, com valores passados de FORA (nunca derivados do proprio acerto):
  (a) [dm+0x198] == --gameid   (universeId conhecido, ex.: vindo do censo do Studio)
  (b) [dm+0x168] aponta objeto legivel cujo campo de nome (OFF_INST_NAME=0x68) le "Workspace"

Contraprova: com --gameid falso e/ou --placeid falso, o mesmo scanner devolve 0 candidatos.

Uso: dm_resolve.py <pid> <placeid> <gameid> [max_mb]
Saida: 1 linha DM_OK dm=0x.. workspace=0x.. nome=Workspace  (exit 0) | SEM_DM (exit 3)
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1])
PLACE = int(sys.argv[2])
GAME = int(sys.argv[3])
MAXMB = int(sys.argv[4]) if len(sys.argv) > 4 else 1200
PAGE = 4096
OFF_PLACEID, OFF_GAMEID, OFF_WORKSPACE, OFF_NAME = 0x1A0, 0x198, 0x168, 0x68


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"DM pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    def name_of(inst):
        """le o nome da instancia: [inst+0x68] -> bloco com tamanho u32 + bytes"""
        p = q(inst + OFF_NAME)
        if not (0x10000 < p < 0x7FFFFFFFFFFF):
            return None
        b = rd(p, 48)
        if not b:
            return None
        n = struct.unpack_from("<I", b, 0)[0]
        if 1 <= n <= 64 and all(32 <= c < 127 for c in b[4:4 + n] if c):
            return b[4:4 + n].decode("latin1")
        e = b.find(b"\x00")
        if 0 < e <= 64 and all(32 <= c < 127 for c in b[:e]):
            return b[:e].decode("latin1")
        return None

    addr, mbi, regs = 0, MBI(), []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    needle = struct.pack("<Q", PLACE)
    pages = 0
    occ = 0
    found = []
    for rb, rs in regs:
        if pages >= MAXMB * 256:
            break
        for off in range(0, rs, PAGE):
            b = rd(rb + off, PAGE)
            if not b:
                continue
            pages += 1
            j = b.find(needle)
            while j != -1:
                occ += 1
                dm = rb + off + j - OFF_PLACEID
                if q(dm + OFF_PLACEID) == PLACE and q(dm + OFF_GAMEID) == GAME:
                    ws = q(dm + OFF_WORKSPACE)
                    nm = name_of(ws) if ws else None
                    if nm == "Workspace":
                        found.append((dm, ws))
                j = b.find(needle, j + 1)
        if pages >= MAXMB * 256:
            break
    uniq = sorted(set(found))
    print(f"DM pid={PID} placeid={PLACE} gameid={GAME} paginas={pages} MB={pages * 4 // 1024} "
          f"ocorrencias={occ} candidatos={len(uniq)}")
    for dm, ws in uniq[:3]:
        print(f"DM pid={PID} DM_OK dm=0x{dm:X} workspace=0x{ws:X} nome=Workspace")
    print(f"DM pid={PID} VERDICT " + (f"DM_OK n={len(uniq)}" if uniq else "SEM_DM"))
    return 0 if uniq else 3


if __name__ == "__main__":
    sys.exit(main())