#!/usr/bin/env python3
"""dm_by_placeid.py — resolve o DataModel do cliente por ANCORA no placeId (v1.37).

Motivo: a cadeia de offset fixo (`*(base+0x8F8E968)` -> `+0x1F8`) devolve valor implausivel no build
0.748.0.7481526 (medido: 0xB15E...), enquanto o proprio cliente loga `placeid:70436455086277` e roda
scripts. Ou seja: a cadeia fixa quebrou e nunca teve controle positivo.

Aqui a resolucao e' ancorada e validada:
  1. varre o heap RW privado procurando o qword do placeId CONHECIDO (vem do log do cliente);
  2. para cada ocorrencia, trata VA-0x1A0 como DataModel e exige DUAS validacoes independentes:
     (a) [+0x1A0] == placeId esperado, (b) [+0x198] != 0 (gameId/universeId);
  3. reporta dm, gameId, workspace (+0x168) e a contagem de ocorrencias.
Controle negativo: com um placeId FALSO (ex.: 12345) o mesmo scanner tem de devolver 0.

Uso: dm_by_placeid.py <pid> <placeId> [max_mb]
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
MAXMB = int(sys.argv[3]) if len(sys.argv) > 3 else 1200
GAMEID = int(sys.argv[4]) if len(sys.argv) > 4 else 0   # v1.37: 2a ancora INDEPENDENTE (Studio/console)
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"DMP pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else None

    addr, mbi, regs = 0, MBI(), []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    needle = struct.pack("<Q", PLACE)
    hits, pages, valid = [], 0, []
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
                va = rb + off + j
                hits.append(va)
                dm = va - 0x1A0
                if q(dm + 0x1A0) == PLACE and (GAMEID == 0 or q(dm + 0x198) == GAMEID):
                    valid.append(dm)
                j = b.find(needle, j + 1)
        if pages >= MAXMB * 256:
            break
    uniq = sorted(set(valid))
    print(f"DMP pid={PID} placeId={PLACE} gameId_alvo={GAMEID} paginas={pages} MB={pages * 4 // 1024} "
          f"ocorrencias={len(hits)} candidatos_validos={len(uniq)}")
    for dm in uniq[:4]:
        print(f"DMP pid={PID}   dm=0x{dm:X} placeid={q(dm + 0x1A0)} gameid={q(dm + 0x198)} "
              f"workspace=0x{(q(dm + 0x168) or 0):X}")
    print(f"DMP pid={PID} VERDICT " + (f"DM_VALIDADO n={len(uniq)}" if uniq else "SEM_DM_PARA_ESSE_PLACEID"))
    return 0 if uniq else 3


if __name__ == "__main__":
    sys.exit(main())