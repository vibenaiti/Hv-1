#!/usr/bin/env python3
"""d1_tstring_anchor.py — ORDEM v1.42 ROTA C: ancora por CONTEUDO de TString (__index/typeof/game/workspace)
-> slots que a referenciam -> holder -> tabela -> L por identidade.

CORRECAO DE INSTRUMENTO (declarada): o comprimento do TString NAO esta em +0x10 (ali comeca o TEXTO). Com a
cabeca medida ([0] = ponteiro na imagem do modulo, [8] = hash u32), os campos sao:
    ts+0x00 qword  -> ponteiro na imagem (gate anti-falso-positivo de blob)
    ts+0x08 u32    -> hash (nao-zero)
    ts+0x0C u32    -> len  (1..64)
    ts+0x10        -> texto inline
Ler len em +0x10 lia os 4 primeiros BYTES DO TEXTO ('game' = 0x656D6167) e rejeitava todo TString valido —
era isso que dava "0 chaves game" na ROTA A (v1.41). Este probe usa o layout certo.

Fases:
  F1  agulha pelos BYTES dos anchors (uma passada por CONJUNTO de padroes) -> textos -> TString validado.
  F2  agulha pelo VA de cada TString validado -> slots que a referenciam; publica offset de pagina.
  F3  (--climb) do slot para o holder/tabela e da tabela para L (agulha em conjunto), com laco fechado.
Controles: TString plantado na propria memoria (aceita) x VA 0x1 (recusada) x texto-0x10 (recusado).

Uso: d1_tstring_anchor.py <pid> [--climb] [--win 0x200]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PYEXE = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF
ANCHORS = [b"__index", b"typeof", b"workspace", b"game\x00\x00\x00\x00", b"Players", b"DataModel"]
OFF_GT = 0x78


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    do_climb = "--climb" in sys.argv
    win = 0x200
    if "--win" in sys.argv:
        win = int(sys.argv[sys.argv.index("--win") + 1], 16)

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"TSA FAIL OpenProcess err={C.get_last_error()}")
        return 2
    st = {"ok": 0, "fail": 0, "bytes": 0}

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) and g.value >= n:
            st["ok"] += 1
            st["bytes"] += n
            return bb.raw
        st["fail"] += 1
        return None

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    cli = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in cli.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = rd(base + 0x3C, 4)
    e = struct.unpack("<I", pe)[0] if pe else 0
    si = rd(base + e + 0x50, 4)
    isize = struct.unpack("<I", si)[0] if si else 0
    mlo, mhi = base, base + isize

    regs, tot, addr = [], 0, 0
    while True:
        m = MBI()
        if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
            break
        b = m.BaseAddress or 0
        if m.State == 0x1000 and m.Type == 0x20000 and m.Protect in (0x04, 0x08, 0x40, 0x80):
            regs.append((b, m.RegionSize))
            tot += m.RegionSize
        addr = b + m.RegionSize
        if addr > HI:
            break
    print(f"TSA pid={pid} regioes_RW={len(regs)} MB_varridos_previstos={tot/1048576:.1f} modulo=[0x{mlo:X},0x{mhi:X})")

    def needle_bytes(pats):
        """UMA passada por CONJUNTO de padroes de BYTES -> {padrao: [vas]}."""
        t0 = time.time()
        res = {p: [] for p in pats}
        for rb, rs in regs:
            off = 0
            while off < rs:
                want = min(0x100000, rs - off)
                b = rd(rb + off, want)
                if b is None:
                    sub = 0
                    while sub < want:
                        c = rd(rb + off + sub, min(PAGE, want - sub))
                        if c:
                            for p in pats:
                                j = c.find(p)
                                while j != -1:
                                    res[p].append(rb + off + sub + j)
                                    j = c.find(p, j + 1)
                        sub += PAGE
                else:
                    for p in pats:
                        j = b.find(p)
                        while j != -1:
                            res[p].append(rb + off + j)
                            j = b.find(p, j + 1)
                off += want
        return res, (time.time() - t0) * 1000.0

    def needle_q(values):
        return needle_bytes([struct.pack("<Q", v) for v in values if v])

    def selfrd(va, n):
        try:
            return C.string_at(va, n)
        except OSError:
            return None

    def tstr(ts, reader=rd):
        """valida por cabecalho e devolve (texto, hash, len) ou None. len em +0x0C (medido).
        `reader` permite validar o controle plantado na memoria DESTE probe (RPM so' fala com o alvo)."""
        hdr = reader(ts, 0x18)
        if not hdr:
            return None
        v0 = struct.unpack_from("<Q", hdr, 0)[0]
        if not (mlo <= v0 < mhi):
            return None
        hsh = struct.unpack_from("<I", hdr, 8)[0]
        ln = struct.unpack_from("<I", hdr, 0xC)[0]
        if hsh == 0 or not (1 <= ln <= 64):
            return None
        t = reader(ts + 0x10, ln)      # leitura do TEXTO pelo MESMO reader (o controle nao usa RPM)
        return (t.decode("latin1"), hsh, ln) if t else None

    # CONTROLE POSITIVO do validador: TString plantado na memoria DESTE probe
    buf = C.create_string_buffer(0x40 + 16)
    a = C.addressof(buf)
    a = a + ((16 - (a % 16)) % 16)
    struct.pack_into("<Q", buf, a - C.addressof(buf), mlo + 0x1000)     # [0] = "imagem"
    struct.pack_into("<I", buf, a - C.addressof(buf) + 8, 0xDEADBEEF)   # hash
    struct.pack_into("<I", buf, a - C.addressof(buf) + 0xC, 6)          # len
    C.memmove(a + 0x10, b"Signal", 6)
    got = tstr(a, selfrd)
    print(f"TSA CONTROLE validador: plantado={'TSTRING:' + got[0] if got else 'RECUSADO'} "
          f"(esperado TSTRING:Signal) | VA_1={tstr(1, selfrd)} (esperado None) | texto-0x10={tstr(a - 0x10, selfrd)} "
          f"(esperado None)")

    r1, ms1 = needle_bytes(ANCHORS)
    if "--dump" in sys.argv:
        # CENSO do que existe ANTES do texto: o cabecalho do TString nesta build nao e' o do skill?
        for p in ANCHORS[:3]:
            hit = r1[p]
            print(f"TSA DUMP anchor={p!r} hits={len(hit)}")
            for va in hit[:4]:
                blob = rd(va - 0x40, 0x60)
                if not blob:
                    continue
                mods = [k - 0x40 for k in range(0, 0x60, 8)
                        if mlo <= struct.unpack_from("<Q", blob, k)[0] < mhi]
                small = [k - 0x40 for k in range(0, 0x30, 4)
                         if 1 <= struct.unpack_from("<I", blob, k)[0] <= 64]
                print(f"  texto@0x{va:X} qwords_na_imagem_em_-0x40..+0x20={mods} u32_1..64={small}")
                for k in range(0, 0x60, 16):
                    print(f"    {va - 0x40 + k:016X}: {blob[k:k+16].hex()}")
    for p in ANCHORS:
        hits = r1[p]
        val = []
        for va in hits[:64]:
            g = tstr(va - 0x10)
            if g and g[0].startswith(p.decode("latin1").rstrip("\x00")):
                val.append((va - 0x10, g[0], g[2]))
        print(f"TSA F1 anchor={p!r} hits_bytes={len(hits)} TString_validados={len(val)} "
              f"{[(hex(x), t, l) for x, t, l in val[:4]]}")
        if val:
            tsvs = [x for x, _, _ in val[:8]]
            r2, ms2 = needle_q(tsvs)
            tot_slots = 0
            for x in tsvs:
                sl = r2[struct.pack("<Q", x)]
                tot_slots += len(sl)
                pages = [s & 0xFFF for s in sl[:16]]
                print(f"TSA F2 tstring=0x{x:X} slots={len(sl)} offset_pagina_primeiros={['%#x' % q for q in pages[:8]]} "
                      f"ms={ms2:.0f}")
            print(f"TSA F2 anchor={p!r} slots_totais={tot_slots}")
            if do_climb and tsvs:
                tsv = tsvs[0]
                slots = r2[struct.pack("<Q", tsv)]
                # candidatos a inicio do array de nos: slot - o, o em 0..0x400 passo 8
                candN = sorted({s - o for s in slots[:64] for o in range(0, 0x401, 8)})
                rN, msN = needle_q(candN[:2048])
                holders = []
                for v in candN[:2048]:
                    for hh in rN.get(struct.pack("<Q", v), [])[:16]:
                        holders.append((v, hh))
                print(f"TSA F3 tstring=0x{tsv:X} candN={len(candN)} holders_de_candN={len(holders)} ms={msN:.0f}")
                tabs = []
                for v, hh in holders[:512]:
                    for ono in (0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x48, 0x50):
                        t = hh - ono
                        if LO < t < HI:
                            tabs.append((t, ono, v))
                rT, msT = needle_q([t for t, _, _ in tabs[:512]])
                ele = []
                for t, ono, v in tabs[:512]:
                    for hh2 in rT.get(struct.pack("<Q", t), [])[:8]:
                        L = hh2 - OFF_GT
                        if LO < L < HI:
                            pr = q(L + 0x80)
                            ele.append((L, t, v, ono, pr))
                print(f"TSA F3 tabelas_candidatas={len(tabs)} eleitos={len(ele)} ms={msT:.0f}")
                for L, t, v, ono, pr in ele[:8]:
                    back = q(pr) if pr else 0
                    print(f"TSA ELEITO L=0x{L:X} gt=0x{t:X} node=0x{v:X} off_node=0x{ono:X} "
                          f"[L+0x78]==gt={q(L+OFF_GT) == t} [L+0x80]=0x{pr:X} [P+0]==L={back == L}")
    print(f"TSA leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']} MB={st['bytes']/1048576:.1f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
