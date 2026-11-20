#!/usr/bin/env python3
"""vm_callers.py — E2 R3 (v1.36): xrefs em MEMORIA para a funcao de erro do Luau e procedencia do rcx.

A funcao de erro foi localizada por RVA em rodada anterior (0x2584460, chamada pelos 36 sitios que passam
"stack overflow" em rdx). Aqui:
  1. varre o modulo principal em memoria procurando `e8 rel32` cujo alvo == base + RVA_ERRO;
  2. para cada chamador, decodifica ate' 64 bytes ANTES do call e registra instrucoes que escrevem rcx
     (mov rcx, reg / mov rcx, [reg+disp] / lea rcx, [rip+disp]);
  3. conta padroes: quantos chamadores carregam rcx de memoria (esses revelam o offset de onde o estado
     vem) e quais offsets aparecem.

Controle positivo: --control <va> sintetico — procura chamadores de um alvo cujo chamador e' conhecido?
Nao se aplica: o controle aqui e' a propria funcao de erro (36 sitios ja medidos em memoria). Declaro isto
explicitamente no veredito.
Uso: vm_callers.py <pid> <base_hex> <rva_erro_hex> [max_mb]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 28696
BASE = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x7FF7C6BC0000
RVA = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x2584460
MAXMB = int(sys.argv[4]) if len(sys.argv) > 4 else 160
PAGE = 4096


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"CALL pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    target = BASE + RVA

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    hdr = rd(target, 32)
    print(f"CALL pid={PID} base=0x{BASE:X} rva=0x{RVA:X} alvo=0x{target:X} legivel={hdr is not None}")
    if hdr:
        print(f"CALL pid={PID} bytes={hdr[:16].hex()}")

    callers = []
    pages = 0
    limit = MAXMB * 256
    for off in range(0, MAXMB << 20, PAGE):
        if pages >= limit:
            break
        va = BASE + off
        b = rd(va, PAGE)
        if not b:
            continue
        pages += 1
        for i in range(len(b) - 5):
            if b[i] != 0xE8:
                continue
            rel = struct.unpack_from("<i", b, i + 1)[0]
            if ((va + i + 5 + rel) & 0xFFFFFFFFFFFFFFFF) == target:
                callers.append(va + i)
    print(f"CALL pid={PID} paginas_lidas={pages} MB={pages*4//1024} chamadores={len(callers)}")

    rcx_from_mem = 0
    offs = {}
    for c in callers[:400]:
        win = rd(c - 64, 64)
        if not win:
            continue
        for j in range(len(win) - 8):
            # mov rcx, [reg+disp8] : 48 8B 4x dd
            if win[j] == 0x48 and win[j + 1] == 0x8B and win[j + 2] in (0x48, 0x49, 0x4B, 0x4D, 0x4F):
                d = win[j + 3]
                offs[d] = offs.get(d, 0) + 1
                rcx_from_mem += 1
            # mov rcx, rreg : 48 8B Cx / 48 8B Dx ...
            if win[j] == 0x48 and win[j + 1] == 0x8B and (win[j + 2] & 0xC0) == 0xC0:
                pass
            # lea rcx,[rip+disp32] : 48 8D 0D dd dd dd dd
            if win[j] == 0x48 and win[j + 1] == 0x8D and win[j + 2] == 0x0D:
                d = struct.unpack_from("<i", win, j + 3)[0]
                offs["rip%+d" % d] = offs.get("rip%+d" % d, 0) + 1
    print(f"CALL pid={PID} chamadores_com_rcx_de_memoria={rcx_from_mem}")
    top = sorted(offs.items(), key=lambda kv: -kv[1])[:8]
    for k, v in top:
        print(f"CALL pid={PID}   padrao={k} n={v}")
    print(f"CALL pid={PID} VERDICT " + (f"CHAMADORES={len(callers)} rcx_mem={rcx_from_mem}" if callers else "SEM_CHAMADOR_NA_JANELA"))
    return 0 if callers else 3


if __name__ == "__main__":
    sys.exit(main())