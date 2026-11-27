#!/usr/bin/env python3
"""vm_locate_mem.py — E2 R3 (v1.34): xref em MEMORIA do cliente.

O .text em disco esta cifrado (0 prologos em 105 MB); em memoria o codigo aparece decifrado
(11.942 prologos em 16 MB). Este probe:
  1) le o .text pagina a pagina (RPM parcial falha com ERROR_PARTIAL_COPY: err 299);
  2) localiza as strings de erro do Luau dentro da janela lida (VA real, nao RVA);
  3) procura xrefs RIP-relativas (REX 48/4C/49/4D + 8D/8B, mod=00 rm=101) para essas VAs.
Saida: paginas lidas, strings achadas, xrefs e os RVAs dos sitios (candidatos a funcao da VM).
Exit 0 se xrefs > 0; 3 se 0.
"""
import argparse
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

STRINGS = [b"attempt to index", b"attempt to call", b"attempt to compare", b"stack overflow",
           b"attempt to perform arithmetic", b"table index is nil", b"invalid option"]

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--base", required=True, help="base do modulo em hex")
    ap.add_argument("--span-mb", type=int, default=16)
    ap.add_argument("--str-rva", default="0x6438000", help="RVA da secao com as strings (.rdata)")
    ap.add_argument("--str-mb", type=int, default=32)
    a = ap.parse_args()
    base = int(a.base, 16)
    h = k32.OpenProcess(0x0410, False, a.pid)
    if not h:
        print(f"VM_MEM FAIL OpenProcess err={C.get_last_error()}")
        return 2
    page = 4096
    buf = C.create_string_buffer(page)
    got = C.c_size_t(0)
    ok_pages = bad_pages = 0
    str_vas = {}
    chunks = []                      # (va, bytes) das paginas legiveis contiguas
    for off in range(0, a.span_mb << 20, page):
        va = base + 0x1000 + off
        r = k32.ReadProcessMemory(h, C.c_void_p(va), buf, page, C.byref(got))
        if r and got.value == page:
            ok_pages += 1
            chunks.append((va, buf.raw))
        else:
            bad_pages += 1
    print(f"VM_MEM pid={a.pid} base=0x{base:X} janela_MB={a.span_mb} paginas_ok={ok_pages} "
          f"ilegiveis={bad_pages} taxa={100.0 * ok_pages / max(1, ok_pages + bad_pages):.1f}%")

    for va, b in chunks:
        for s in STRINGS:
            i = b.find(s)
            while i != -1:
                str_vas[va + i] = s
                i = b.find(s, i + 1)
    # as strings moram em .rdata (fora da janela de .text): ler essa regiao tambem
    srva = int(a.str_rva, 16)
    s_ok = s_bad = 0
    for off in range(0, a.str_mb << 20, page):
        va = base + srva + off
        r = k32.ReadProcessMemory(h, C.c_void_p(va), buf, page, C.byref(got))
        if r and got.value == page:
            s_ok += 1
            b = buf.raw
            for s in STRINGS:
                i = b.find(s)
                while i != -1:
                    str_vas[va + i] = s
                    i = b.find(s, i + 1)
        else:
            s_bad += 1
    print(f"VM_MEM strings_rva=0x{srva:X} paginas_ok={s_ok} ilegiveis={s_bad}")
    print(f"VM_MEM strings_no_alvo={len(str_vas)} alvos_unicos={len(set(str_vas.values()))}")
    for va, s in list(str_vas.items())[:6]:
        print(f"VM_MEM   string va=0x{va:X} {s!r}")

    xrefs = []
    rip_total = 0
    for va, b in chunks:
        n = len(b)
        for i in range(n - 7):
            rex = b[i]
            if rex not in (0x48, 0x4C, 0x49, 0x4D):
                continue
            if b[i + 1] not in (0x8D, 0x8B):
                continue
            if (b[i + 2] & 0xC7) != 0x05:
                continue
            rip_total += 1
            disp = struct.unpack_from("<i", b, i + 3)[0]
            tgt = (va + i + 7 + disp) & 0xFFFFFFFFFFFFFFFF
            if tgt in str_vas:
                xrefs.append((va + i, tgt, str_vas[tgt]))
    uniq = sorted({x[0] for x in xrefs})
    print(f"VM_MEM rip_rel_total={rip_total} xrefs_para_strings={len(uniq)}")
    for site, tgt, s in xrefs[:64]:
        print(f"VM_MEM   xref va=0x{site:X} rva=0x{site - base:X} -> 0x{tgt:X} {s!r}")
    print(f"VM_MEM VERDICT {'XREFS_ENCONTRADOS' if uniq else 'SEM_XREF_NA_JANELA'} candidatos={len(uniq)}")
    return 0 if uniq else 3


if __name__ == "__main__":
    sys.exit(main())