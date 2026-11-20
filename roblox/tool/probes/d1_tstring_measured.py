#!/usr/bin/env python3
"""d1_tstring_measured.py — ORDEM v1.51 D1: TString com o LAYOUT MEDIDO PELO ORÁCULO.

Validador: ts válido <=> [ts] aponta para a IMAGEM do módulo
                        E u32[ts+0x14] (len) em 1..64
                        E texto legível em ts+0x18 casando com o anchor.
(Os sweeps anteriores usavam len +0x0C e texto +0x10 — nunca esta combinação.)

Controle positivo OBRIGATÓRIO (senão INSTRUMENTO_INVALIDO e PARA): fixture plantado na memória DESTE probe
(TSTRING:Signal em +0x18) tem de ser aceito; `0x1` e `texto-0x18` recusados.

Sweep por CONJUNTO de padrões, uma passada, chunk de 1 MiB dentro da região. Publica por âncora: hits de
texto, TStrings validados, offsets de página dos slots, e se o slot cai no MESMO offset de página entre duas
leituras. Para cada TString validado: agulha pelo VA do OBJETO -> slots em MEM_PRIVATE legível (Protect).

Uso: d1_tstring_measured.py <pid> [--cap 64]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF
ANCHORS = [b"game\x00\x00\x00\x00", b"workspace", b"typeof", b"__index", b"Players", b"DataModel"]
OFF_HASH, OFF_LEN, OFF_DATA = 0x10, 0x14, 0x18


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    cap = 64
    if "--cap" in sys.argv:
        cap = int(sys.argv[sys.argv.index("--cap") + 1])
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"TSM FAIL OpenProcess err={C.get_last_error()}")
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

    def mbi(va):
        m = MBI()
        return m if k32.VirtualQueryEx(h, C.c_void_p(va), C.byref(m), C.sizeof(m)) else None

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
    print(f"TSM pid={pid} modulo=[0x{mlo:X},0x{mhi:X}) layout: [ts]@0x0 na imagem | len u32 @0x{OFF_LEN:X} "
          f"| texto @0x{OFF_DATA:X} | hash @0x{OFF_HASH:X}")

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
    print(f"TSM regioes_RW_privadas={len(regs)} MB_totais={tot/1048576:.1f}")

    def selfrd(va, n):
        try:
            return C.string_at(va, n)
        except OSError:
            return None

    def validate(ts, anchor, reader=rd):
        """ts valido pelo layout medido: [ts] na imagem + len u32 em +0x14 em 1..64 + texto em +0x18."""
        if not (LO < ts < HI):
            return None
        p0 = reader(ts, 8)
        ln = reader(ts + OFF_LEN, 4)
        if not p0 or not ln:
            return None
        v0 = struct.unpack("<Q", p0)[0]
        if not (mlo <= v0 < mhi):
            return None
        L = struct.unpack("<I", ln)[0]
        if not (1 <= L <= 64):
            return None
        t = reader(ts + OFF_DATA, L)
        if not t:
            return None
        want = anchor.decode("latin1").rstrip("\x00")
        return t.decode("latin1", "replace") if t.decode("latin1", "replace") == want else None

    # --- CONTROLE POSITIVO (fixture na memoria DESTE probe)
    buf = C.create_string_buffer(0x80 + 16)
    a = C.addressof(buf)
    a += (16 - (a % 16)) % 16
    off = a - C.addressof(buf)
    struct.pack_into("<Q", buf, off, mlo + 0x2000)          # [ts] "na imagem"
    struct.pack_into("<I", buf, off + OFF_LEN, 6)           # len
    C.memmove(a + OFF_DATA, b"Signal", 6)                   # texto em +0x18
    pos = validate(a, b"Signal", selfrd)
    neg1 = validate(1, b"Signal", selfrd)
    neg2 = validate(a - OFF_DATA, b"Signal", selfrd)
    print(f"TSM CONTROLE plantado={('TSTRING:' + pos) if pos else 'RECUSADO'} (esperado TSTRING:Signal) | "
          f"VA_1={neg1} (esperado None) | texto-0x18={neg2} (esperado None)")
    if pos != "Signal" or neg1 or neg2:
        print("TSM VERDICT INSTRUMENTO_INVALIDO (controle positivo nao passou) -- PARANDO")
        return 5

    def needle_bytes(pats):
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
                        c2 = rd(rb + off + sub, min(PAGE, want - sub))
                        if c2:
                            for p in pats:
                                j = c2.find(p)
                                while j != -1:
                                    res[p].append(rb + off + sub + j)
                                    j = c2.find(p, j + 1)
                        sub += PAGE
                else:
                    for p in pats:
                        j = b.find(p)
                        while j != -1:
                            res[p].append(rb + off + j)
                            j = b.find(p, j + 1)
                off += want
        return res, (time.time() - t0) * 1000.0

    r1, ms1 = needle_bytes(ANCHORS)
    total_valid = 0
    val_by_anchor = {}
    for p in ANCHORS:
        txt = p.decode("latin1").rstrip("\x00")
        val = []
        for tva in r1[p][:cap]:
            ts = tva - OFF_DATA
            got = validate(ts, p)
            if got == txt:
                val.append(ts)
        val_by_anchor[p] = val
        total_valid += len(val)
        print(f"TSM F1 anchor={p!r} hits_texto={len(r1[p])} TStrings_validados={len(val)} "
              f"{[hex(x) for x in val[:4]]}")
    print(f"TSM F1 TOTAL TStrings_validados={total_valid} (ms={ms1:.0f})")

    if total_valid == 0:
        print("TSM VERDICT SEM_TSTRING_COM_LAYOUT_MEDIDO (controle positivo passou; 0 validados neste layout) "
              f"| leituras_ok={st['ok']} falhas={st['fail']} MB={st['bytes']/1048576:.1f}")
        return 3

    # F2: agulha pelo VA do OBJETO -> slots em MEM_PRIVATE legivel
    tsvs = [ts for v in val_by_anchor.values() for ts in v][:16]
    pats = [struct.pack("<Q", ts) for ts in tsvs]
    r2, ms2 = needle_bytes(pats) if pats else ({}, 0.0)
    slots_priv = 0
    for ts in tsvs:
        sl = r2.get(struct.pack("<Q", ts), [])
        priv = []
        for s in sl:
            m = mbi(s)
            if m and m.State == 0x1000 and m.Type == 0x20000 and m.Protect in (0x04, 0x08, 0x40, 0x80):
                priv.append((s, m.Protect))
        slots_priv += len(priv)
        print(f"TSM F2 tstring=0x{ts:X} slots={len(sl)} slots_MEM_PRIVATE_legiveis={len(priv)} "
              f"page_offsets={['%#x' % (s & 0xFFF) for s, _ in priv[:6]]} protect={[hex(pp) for _, pp in priv[:3]]}")
    print(f"TSM F2 slots_MEM_PRIVATE_total={slots_priv} ms={ms2:.0f}")
    print(f"TSM VERDICT TSTRING_VALIDADO n={total_valid} slots_priv={slots_priv} | "
          f"leituras_ok={st['ok']} falhas={st['fail']} bytes={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())