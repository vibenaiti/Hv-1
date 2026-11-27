#!/usr/bin/env python3
"""vm_triage.py — E2 R3, 2a passada (v1.34 continuacao).

(a) Tabela de mensagens: procura em .data/.rdata o PONTEIRO (8 bytes LE) para as strings
    discriminantes do Luau. Se existir, ela da' o indice/caminho usado pelo formatter de erro
    (as strings nao tinham xref direto por lea rip-relativo).
(b) Triagem dos 36 sitios de xref: le 48 bytes ao redor e classifica (prologo / meio de funcao /
    presenca de call) para separar candidato de ruido.
Saida com pid em cada linha.
"""
import argparse
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

DISCRIM = [b"attempt to index", b"attempt to call", b"attempt to compare", b"attempt to perform arithmetic"]

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE


def rd(h, va, n):
    buf = C.create_string_buffer(n)
    got = C.c_size_t(0)
    ok = k32.ReadProcessMemory(h, C.c_void_p(va), buf, n, C.byref(got))
    return buf.raw if ok and got.value >= n else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--base", required=True)
    a = ap.parse_args()
    base = int(a.base, 16)
    pid = a.pid
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"TRIAGE pid={pid} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    # --- (a) localizar as strings discriminantes (em .rdata, janela de 32 MB a partir de 0x6438000)
    str_vas = {}
    page = 4096
    for off in range(0, 32 << 20, page):
        va = base + 0x6438000 + off
        b = rd(h, va, page)
        if not b:
            continue
        for s in DISCRIM:
            i = b.find(s)
            while i != -1:
                str_vas[va + i] = s
                i = b.find(s, i + 1)
    per = {}
    for va, s in str_vas.items():
        per.setdefault(s.decode(), []).append(va)
    print(f"TRIAGE pid={pid} strings_discriminantes={len(str_vas)} "
          f"distintas={ {k: len(v) for k, v in per.items()} }")

    # --- (a2) ponteiro de 8 bytes para essas strings em .data (3.5 MB) e inicio de .rdata
    ptr_hits = []
    for sec_rva, sec_mb in ((0x80D8000, 4), (0x6438000, 32)):
        for off in range(0, sec_mb << 20, page):
            va = base + sec_rva + off
            b = rd(h, va, page)
            if not b:
                continue
            for sva in str_vas:
                needle = struct.pack("<Q", sva)
                i = b.find(needle)
                while i != -1:
                    ptr_hits.append((va + i, sva, str_vas[sva]))
                    i = b.find(needle, i + 1)
    print(f"TRIAGE pid={pid} ponteiros_para_strings={len(ptr_hits)}")
    for site, sva, s in ptr_hits[:6]:
        print(f"TRIAGE pid={pid}   ptr_slot va=0x{site:X} rva=0x{site - base:X} -> 0x{sva:X} {s!r}")

    # --- (b) triagem dos sitios de xref conhecidos (lista da passada anterior, com VA)
    sites = [0x7FF7C733E486, 0x7FF7C7340B88, 0x7FF7C7349189, 0x7FF7C73573EC, 0x7FF7C735742C,
             0x7FF7C736F254, 0x7FF7C74C6EBE, 0x7FF7C74FBA26]
    prolog = mid = with_call = 0
    for s in sites:
        b = rd(h, s - 16, 48)
        if not b:
            continue
        head = b[16:24]
        is_prolog = head[:2] in (b"\x48\x89", b"\x48\x83", b"\x55\x48", b"\x40\x53", b"\x48\x8b")
        has_call = b"\xe8" in b
        prolog += 1 if is_prolog else 0
        mid += 0 if is_prolog else 1
        with_call += 1 if has_call else 0
        print(f"TRIAGE pid={pid} site=0x{s:X} prologo={int(is_prolog)} call_proximo={int(has_call)} "
              f"bytes={head.hex()}")
    print(f"TRIAGE pid={pid} RESUMO sitios_triados={len(sites)} prologo={prolog} meio={mid} com_call={with_call}")
    print(f"TRIAGE pid={pid} VERDICT ponteiros={len(ptr_hits)} (0 = strings nao estao em tabela de ponteiros "
          f"nessas secoes; proxima classe: heap scan estrutural)")
    return 0 if ptr_hits else 3


if __name__ == "__main__":
    sys.exit(main())