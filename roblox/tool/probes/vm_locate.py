#!/usr/bin/env python3
"""vm_locate.py — E2 (localizacao da VM Luau) por classes independentes. v1.34.

Classe R1: strings de erro do Luau no binario em disco + xrefs RIP-relativas (48 8D /r, mod=00, rm=101).
Classe R4: fontes auxiliares (PDB ao lado, strings de versao).

Saida por rota: candidatos N, RVA dos alvos, RVA dos xrefs, secao percorrida.
Nada aqui toca o processo: e' offline e deterministico.
"""
import argparse
import os
import re
import struct
import sys

# strings de erro que o Luau emite (candidatas a xref -> funcoes da VM)
STRINGS = [
    b"attempt to index",
    b"attempt to call",
    b"attempt to compare",
    b"stack overflow",
    b"attempt to perform arithmetic",
    b"Luau",
    b"table index is nil",
    b"invalid option",
]


def pe_sections(data):
    """Retorna (image_base, [(nome, va, vsize, raw_off, raw_size)])."""
    if data[:2] != b"MZ":
        raise ValueError("nao e' PE")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise ValueError("sem assinatura PE")
    coff = e_lfanew + 4
    nsec = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    image_base = struct.unpack_from("<Q", data, opt + 24)[0] if magic == 0x20B else struct.unpack_from("<I", data, opt + 28)[0]
    sec = opt + opt_size
    out = []
    for i in range(nsec):
        off = sec + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode("latin1")
        vsize, va, raw_size, raw_off = struct.unpack_from("<IIII", data, off + 8)
        out.append((name, va, vsize, raw_off, raw_size))
    return image_base, out


def rva_to_off(sections, rva):
    for _n, va, vsize, raw_off, raw_size in sections:
        if va <= rva < va + max(vsize, raw_size):
            return raw_off + (rva - va)
    return None


def class_r1(path):
    data = open(path, "rb").read()
    base, sections = pe_sections(data)
    print(f"R1 pid=offline file={os.path.basename(path)} bytes={len(data)} image_base=0x{base:X} secoes={len(sections)}")

    hits = {}
    for s in STRINGS:
        i = data.find(s)
        n = 0
        offs = []
        while i != -1 and n < 8:
            n += 1
            offs.append(i)
            i = data.find(s, i + 1)
        if n:
            hits[s] = offs
            print(f"R1 STRING {s.decode('latin1')!r} ocorrencias={n} offs={[hex(o) for o in offs[:3]]}")

    # off -> rva para os alvos
    targets = {}
    for s, offs in hits.items():
        for o in offs:
            for _n, va, vsize, raw_off, raw_size in sections:
                if raw_off <= o < raw_off + raw_size:
                    targets[va + (o - raw_off)] = s
                    break
    print(f"R1 ALVOS_RVA={len(targets)}")

    # xrefs: 48 8D <modrm mod=00 rm=101> disp32
    text = None
    for name, va, vsize, raw_off, raw_size in sections:
        if name == ".text":
            text = (va, data[raw_off:raw_off + raw_size], raw_off)
            break
    if not text:
        print("R1 SEM_SECAO_TEXT")
        return 0, len(targets)
    tva, tbytes, traw = text
    modrms = {0x05, 0x0D, 0x15, 0x1D, 0x25, 0x2D, 0x35, 0x3D}
    # v1.34: o scan inicial so' aceitava REX 0x48 (lea r64) e reportou 0 xrefs para 25 strings reais —
    # instrumento CEGO, nao ausencia de xref. Agora aceita as 4 formas de REX.W (48/4C/49/4D) com
    # opcode 8D (lea) e 8B (mov), que sao as que o compilador realmente emite para ponteiros de string.
    xrefs = []
    total_rip_lea = 0
    for m in re.finditer(rb"[\x48\x4c\x49\x4d][\x8d\x8b]", tbytes):
        i = m.start()
        if i + 7 > len(tbytes):
            break
        modrm = tbytes[i + 2]
        if (modrm & 0xC7) != 0x05:            # mod=00, rm=101 (RIP-relative) com qualquer reg
            continue
        total_rip_lea += 1
        disp = struct.unpack_from("<i", tbytes, i + 3)[0]
        tgt = (tva + i + 7 + disp) & 0xFFFFFFFFFFFFFFFF
        if tgt in targets:
            xrefs.append((tva + i, tgt))
    uniq = sorted({x[0] for x in xrefs})
    print(f"R1 RIP_REL_TOTAL={total_rip_lea} (universo de lea/mov rip-relativo em .text)")
    print(f"R1 XREFS={len(uniq)} (sitios distintos) em {len(targets)} alvos; .text bytes={len(tbytes)}")
    for a, t in xrefs[:6]:
        print(f"R1   xref rva=0x{a:X} -> string_rva=0x{t:X} ({targets[t].decode('latin1')!r})")
    return len(uniq), len(targets)


def class_r4(path):
    d = os.path.dirname(path)
    pdb = [f for f in os.listdir(d) if f.lower().endswith(".pdb")]
    print(f"R4 pid=offline dir={d} arquivos_pdb={len(pdb)} {pdb[:2]}")
    data = open(path, "rb").read(64 << 20)          # so' o comeco basta para strings de versao
    vers = re.findall(rb"Luau[ \t]+[0-9]+\.[0-9]+[0-9.]*", data)
    print(f"R4 strings_versao_luau={len(vers)} amostra={[v.decode('latin1') for v in vers[:3]]}")
    return len(pdb), len(vers)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    a = ap.parse_args()
    if not os.path.exists(a.exe):
        print(f"VM_LOCATE FAIL exe ausente: {a.exe}")
        return 2
    xr, alvos = class_r1(a.exe)
    pdb, vers = class_r4(a.exe)
    print(f"VM_LOCATE RESUMO classe=R1 xrefs={xr} alvos_string={alvos} | classe=R4 pdb={pdb} versao_luau={vers}")
    # criterio de aceite do dono: 1 candidato com 2 invariantes. R1 sozinha nao valida invariante
    # (precisa processo vivo). Reporta candidatos, nao declara vitoria.
    print("VM_LOCATE VERDICT candidatos_R1=%d validacao_2_invariantes=PENDENTE(requer processo vivo)" % xr)
    return 0 if xr else 3


if __name__ == "__main__":
    sys.exit(main())