#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""pe_rebuild.py — reconstrói um PE analisável a partir de (exe em disco + dump de memória por RVA).

Uso (join in-process, fase 2): o .text em disco tem páginas cifradas em runtime pelo BYFRON; dumps
de memória (joinxref.py --dump, layout por RVA, gaps=0) têm as páginas legíveis/decifradas. Este
probe combina: header/seções/COFF do exe original + bytes das seções vindos do dump (por RVA),
gerando <exe>_memdump.exe que o IDA/Ghidra carrega como PE normal — com o código decifrado.

Uso: pe_rebuild.py --exe EXE --dump BIN --out OUT.exe [--keep-zero] 
  --keep-zero: mantém o byte do exe onde o dump tem 0 (default: o dump vence mesmo em 0)
"""
import argparse, struct, sys


def parse(pe):
    d = open(pe, 'rb').read()
    e = struct.unpack_from('<I', d, 0x3C)[0]
    nsec = struct.unpack_from('<H', d, e + 6)[0]
    opt_size = struct.unpack_from('<H', d, e + 20)[0]
    sec_off = e + 24 + opt_size
    secs = []
    for i in range(nsec):
        o = sec_off + i * 40
        name = d[o:o + 8].rstrip(b'\x00').decode('latin-1')
        vsize, vaddr, rawsz, raw = struct.unpack_from('<IIII', d, o + 8)
        secs.append({'name': name, 'vaddr': vaddr, 'vsize': vsize, 'raw': raw, 'rawsz': rawsz})
    return d, secs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', required=True)
    ap.add_argument('--dump', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--keep-zero', action='store_true')
    a = ap.parse_args()

    exe, secs = parse(a.exe)
    dump = open(a.dump, 'rb').read()
    out = bytearray(exe)
    n_patch = 0
    tot = 0
    for s in secs:
        for i in range(0, s['rawsz'], 0x1000):
            rva = s['vaddr'] + i
            if rva + 0x1000 > len(dump):
                break
            blk = dump[rva:rva + 0x1000]
            tot += 1
            if blk.count(0) == 0x1000:
                continue  # gap do dump (nunca lido) — mantém o original
            sz = min(0x1000, s['rawsz'] - i)
            fo = s['raw'] + i
            if a.keep_zero:
                merged = bytearray(out[fo:fo + sz])
                for j in range(sz):
                    if blk[j] != 0:
                        merged[j] = blk[j]
                out[fo:fo + sz] = merged
            else:
                out[fo:fo + sz] = blk[:sz]
            n_patch += 1
    open(a.out, 'wb').write(bytes(out))
    print('pe_rebuild: %s + %s -> %s' % (a.exe.split('/')[-1], a.dump.split('/')[-1], a.out))
    print('paginas_consideradas=%d paginas_substituidas_do_dump=%d (de %d secs)' % (tot, n_patch, len(secs)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
