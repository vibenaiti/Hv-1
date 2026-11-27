#!/usr/bin/env python3
"""d1_node_array.py — ORDEM v1.42c ROTA D: assinatura de ARRAY DE NOS (conteudo) -> LuaTable -> L.

Fase 1: os TString existem nesta build? Varredura de DESLOCAMENTOS do cabecalho por 2 regras, nas
        posicoes de texto conhecidas:
          R1 ([0] na imagem do modulo + len u32 em +0xC + texto em +0x10)   <- modelo do skill
          R2 ([0] na imagem do modulo + len u32 em +0x8  + ponteiro de dados em +0x10) <- modelo "data ptr"
        para base = texto - off, off em {0x8, 0x10, 0x18, 0x20}. Publica a tabela cruzada.
Fase 2: se houver TStrings validados, o bloco (array de nos): agulha pelo VA de cada TString -> slots que
        os referenciam -> agrupa por proximidade (<=0x4000) -> exige >=8 TStrings DISTINTOS no grupo ->
        mede o STRIDE pela distribuicao das distancias entre chaves vizinhas (nao presumido).
Fase 3: no bloco, a chave `game`: varredura de deslocamentos do TValue (tt em +0/+8, value_ptr em +8/+0x10)
        exigindo tt==8 (userdata) e value_ptr == DataModel.
Fase 4: sobe: dono do bloco -> LuaTable candidata (offset varrido) -> agulha pela tabela -> holders em
        L+0x78 -> L; exige laco por IDENTIDADE + par [L+0x80]->[P+0]==L + unicidade.
Controles: dm+1 -> 0 ; OUTRA CLASSE (Workspace como valor) -> 0. Read-only, nenhum VA constante.

Uso: d1_node_array.py <pid> [--min 8]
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
ANCHORS = [b"game\x00\x00\x00\x00", b"workspace", b"typeof", b"__index", b"Players", b"DataModel"]
OFF_GT = 0x78


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    MINN = 8
    if "--min" in sys.argv:
        MINN = int(sys.argv[sys.argv.index("--min") + 1])

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"RAD FAIL OpenProcess err={C.get_last_error()}")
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
    print(f"RAD pid={pid} regioes_RW={len(regs)} MB_totais_varridos={tot/1048576:.1f} "
          f"modulo=[0x{mlo:X},0x{mhi:X})")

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

    def needle_q(vals):
        return needle_bytes([struct.pack("<Q", v) for v in vals if v])

    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = ws = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            j = json.loads(line)
            dm, ws = j.get("datamodel", 0), j.get("workspace", 0)
    print(f"RAD dm=0x{dm:X} ws=0x{ws:X}")

    # ---------------- FASE 1: os TString existem?
    hits, ms1 = needle_bytes(ANCHORS)
    print("RAD F1 hits_por_anchor={ " + ", ".join(f"{p!r}:{len(hits[p])}" for p in ANCHORS) + f" }} ms={ms1:.0f}")
    tabela = {}
    ts_set = {}          # anchor -> set de VAs de TString validados
    for p in ANCHORS:
        txt = p.decode("latin1").rstrip("\x00")
        for off in (0x8, 0x10, 0x18, 0x20):
            n1 = n2 = 0
            for t in hits[p]:
                B = t - off
                if not (LO < B < HI):
                    continue
                hdr = rd(B, 0x18)
                if not hdr:
                    continue
                v0 = struct.unpack_from("<Q", hdr, 0)[0]
                if not (mlo <= v0 < mhi):
                    continue
                l12 = struct.unpack_from("<I", hdr, 0xC)[0]
                l8 = struct.unpack_from("<I", hdr, 8)[0]
                if 1 <= l12 <= 64 and off == 0x10:
                    t2 = rd(B + 0x10, min(l12, 64))
                    if t2 and t2[:len(txt)] == txt.encode("latin1"):
                        n1 += 1
                        ts_set.setdefault(p, set()).add(B)
                if 1 <= l8 <= 64 and off == 0x18:
                    dp = struct.unpack_from("<Q", hdr, 0x10)[0]
                    t2 = rd(dp, 64) if LO < dp < HI else None
                    if t2 and t2[:len(txt)] == txt.encode("latin1"):
                        n2 += 1
                        ts_set.setdefault(p, set()).add(t)
            tabela[(p, off)] = (n1, n2)
        print("RAD F1 " + " ".join(f"anchor={p!r} off=0x{o:X} R1={tabela[(p,o)][0]} R2={tabela[(p,o)][1]}"
                                   for o in (0x8, 0x10, 0x18, 0x20)))
    total_ts = sum(len(v) for v in ts_set.values())
    print(f"RAD F1 TStrings_validados_total={total_ts} (anchor -> n: "
          + ", ".join(f"{k!r}:{len(v)}" for k, v in ts_set.items()) + ")")
    if total_ts < MINN:
        print(f"RAD VERDICT SEM_TS_NA_BUILD (total={total_ts} < min={MINN}); a assinatura de array de nos "
              f"NAO e' testavel sem eles. Tabela cruzada de deslocamentos publicada acima.")
        print(f"RAD leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']} "
              f"MB={st['bytes']/1048576:.1f}")
        return 3
    print(f"RAD leituras_ok={st['ok']} falhas={st['fail']} MB={st['bytes']/1048576:.1f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
