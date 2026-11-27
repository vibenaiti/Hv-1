#!/usr/bin/env python3
"""vm_proto.py — E2/E3 (v1.35): procura objetos Proto do Luau pela assinatura estrutural.

Layout assumido (Luau):
    +0x00 CommonHeader (8 B)
    +0x08 TValue*  k          -> array de constantes (TValue, 16 B cada, tag <= 9)
    +0x10 uint32   sizek      -> 1..4096
    +0x18 uint32*  code       -> bytecode (legivel)
    +0x20 uint32   sizecode   -> 1..200000
    +0x28 TString* source     -> texto comecando por '@' ou '='

Cada campo e' validado por leitura; nada aqui depende de nome de script pre-existente.
Uso: vm_proto.py <pid> [max_paginas]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.restype = C.c_size_t
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 28696
MAXP = int(sys.argv[2]) if len(sys.argv) > 2 else 30000
PAGE = 4096


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"PROTO pid={PID} FAIL OpenProcess err={C.get_last_error()}")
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
    hits = []
    for rb, rs in regs:
        if pages >= MAXP:
            break
        for off in range(0, rs, PAGE):
            b = rd(rb + off, PAGE)
            if not b:
                continue
            pages += 1
            for i in range(0, PAGE - 0x40, 8):
                P = rb + off + i
                sizek = struct.unpack_from("<I", b, i + 0x10)[0]
                if not (1 <= sizek <= 4096):
                    continue
                sizecode = struct.unpack_from("<I", b, i + 0x20)[0]
                if not (1 <= sizecode <= 200000):
                    continue
                k = struct.unpack_from("<Q", b, i + 0x08)[0]
                code = struct.unpack_from("<Q", b, i + 0x18)[0]
                src = struct.unpack_from("<Q", b, i + 0x28)[0]
                if not (0x10000 < k < 0x7FFFFFFFFFFF and 0x10000 < code < 0x7FFFFFFFFFFF
                        and 0x10000 < src < 0x7FFFFFFFFFFF):
                    continue
                kb = rd(k, 32)
                cb = rd(code, 16)
                sb = rd(src + 0x10, 40)
                if not (kb and cb and sb):
                    continue
                tags = [kb[j] for j in range(0, 32, 16)]
                if any(t > 9 for t in tags):
                    continue
                end = sb.find(b"\x00")
                txt = sb[:end if end > 0 else 40]
                if not txt or txt[0:1] not in (b"@", b"=", b"["):
                    continue
                # v1.35: source TEM de ser texto imprimivel (>=4 chars). Sem isso o scan devolveu
                # 13 falsos positivos com '@' seguido de binario.
                body = txt[1:]
                if len(body) < 4 or any(c < 32 or c > 126 for c in body):
                    continue
                hits.append((P, k, sizek, code, sizecode, txt.decode("latin1", "replace")))
            if pages >= MAXP:
                break
    print(f"PROTO pid={PID} paginas={pages} MB={pages * 4 // 1024} protos={len(hits)}")
    for P, k, sizek, code, sizecode, s in hits[:10]:
        print(f"PROTO pid={PID}   P=0x{P:X} k=0x{k:X} sizek={sizek} code=0x{code:X} sizecode={sizecode} source={s!r}")
    print(f"PROTO pid={PID} VERDICT {'PROTO_ENCONTRADO n=%d' % len(hits) if hits else 'SEM_PROTO_NA_JANELA'}")
    return 0 if hits else 3


if __name__ == "__main__":
    sys.exit(main())