#!/usr/bin/env python3
"""vm_calls.py — E2 R3, 3a passada (v1.34 continuacao).

Para cada sitio de xref a string 'stack overflow', decodifica o primeiro `e8 rel32` (call) nos 32 bytes
seguintes e coleta o ALVO. O callee de `lea rdx,[msg]; call` e' a rotina que levanta o erro do Luau
(recebe lua_State* em rcx) — candidata natural a ponto de ancoragem da VM.

Saida: sitios, calls decodificados, alvos unicos (ordenados), e o RVA de cada alvo.
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
BASE = 0x7FF7C6BC0000
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
page = 4096


def rd(h, va, n):
    buf = C.create_string_buffer(n)
    got = C.c_size_t(0)
    ok = k32.ReadProcessMemory(h, C.c_void_p(va), buf, n, C.byref(got))
    return buf.raw if ok and got.value >= n else None


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"VM_CALLS pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    # 1) achar a VA da string 'stack overflow' em .rdata
    target_str = None
    for off in range(0, 32 << 20, page):
        va = BASE + 0x6438000 + off
        b = rd(h, va, page)
        if not b:
            continue
        i = b.find(b"stack overflow")
        if i != -1:
            target_str = va + i
            break
    print(f"VM_CALLS pid={PID} string_va=0x{target_str:X}" if target_str else f"VM_CALLS pid={PID} string ausente")
    if not target_str:
        return 3
    # 2) varrer .text (16 MB) por lea/mov rip-relativo apontando para ela
    sites = []
    for off in range(0, 16 << 20, page):
        va = BASE + 0x1000 + off
        b = rd(h, va, page)
        if not b:
            continue
        for i in range(len(b) - 7):
            if b[i] not in (0x48, 0x4C, 0x49, 0x4D) or b[i + 1] not in (0x8D, 0x8B):
                continue
            if (b[i + 2] & 0xC7) != 0x05:
                continue
            disp = struct.unpack_from("<i", b, i + 3)[0]
            if ((va + i + 7 + disp) & 0xFFFFFFFFFFFFFFFF) == target_str:
                sites.append(va + i)
    sites = sorted(set(sites))
    print(f"VM_CALLS pid={PID} sitios={len(sites)}")
    # 3) decodificar o primeiro call depois de cada sitio
    callees = {}
    for s in sites:
        b = rd(h, s, 32)
        if not b:
            continue
        for i in range(0, len(b) - 5):
            if b[i] == 0xE8:
                rel = struct.unpack_from("<i", b, i + 1)[0]
                tgt = (s + i + 5 + rel) & 0xFFFFFFFFFFFFFFFF
                callees.setdefault(tgt, 0)
                callees[tgt] += 1
                break
    print(f"VM_CALLS pid={PID} callees_unicos={len(callees)}")
    for t, n in sorted(callees.items(), key=lambda kv: -kv[1])[:10]:
        print(f"VM_CALLS pid={PID}   callee va=0x{t:X} rva=0x{t - BASE:X} sitios_que_chamam={n}")
    print(f"VM_CALLS pid={PID} VERDICT candidatos_funcao={len(callees)} "
          f"({'ANCORAVEL' if 0 < len(callees) <= 5 else 'PRECISA_REFINAR'})")
    return 0 if callees else 3


if __name__ == "__main__":
    sys.exit(main())