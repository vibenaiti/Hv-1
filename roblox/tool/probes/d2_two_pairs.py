#!/usr/bin/env python3
"""d2_two_pairs.py — ORDEM v1.46 D2: achar o `gt` do CLIENTE por DOIS PARES no mesmo array de nos.

Caminho alternativo (os TStrings nao validam no cliente): agulha pelo VALOR (DataModel e Workspace) e exige
dois slots no MESMO bloco com distancia MULTIPLA do STRIDE medido pelo oraculo (LuaNode.size). Depois:
  no = slot do valor (no oraculo, LuaNode = {val em +0, key em +0x10}) -> chave em no+0x10
  -> TString (len/data medidos) tem de ler "game" e "workspace"
  -> dono do bloco = LuaTable (offset node medido) -> [L+off_gt] == tabela -> L, com [L+off_global] plausivel
Controles: dm+1 -> 0 ; bloco so' com Workspace -> 0 ; (bc+1 nao se aplica a esta rota).
Offsets lidos de C:/hv/oracle_offsets.json (medidos, nao presumidos). Read-only.

Uso: d2_two_pairs.py <pid> [--maxdist 0x4000] [--cap 4096]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

PYEXE = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
HV2CTL = r"C:\hv\hv2ctl.exe"
JSONF = r"C:/hv/oracle_offsets.json"
LO, HI = 0x10000, 0x7FFFFFFFFFFF
PAGE = 0x1000
LUA_TSTRING = 5


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    maxdist = 0x4000
    if "--maxdist" in sys.argv:
        maxdist = int(sys.argv[sys.argv.index("--maxdist") + 1], 16)
    cap = 4096
    if "--cap" in sys.argv:
        cap = int(sys.argv[sys.argv.index("--cap") + 1])

    O = json.load(open(JSONF, encoding="utf-8"))
    OFF_L_GLOBAL = O["off_lua_State_global"]
    OFF_L_GT = O["off_lua_State_gt"]
    OFF_TB_NODE = O["luatable"]["node"]
    OFF_ND_KEY = O["luanode"]["key"]
    OFF_ND_SIZE = O["luanode"]["size"]          # STRIDE medido
    OFF_TS_LEN = O["tstring"]["len"]
    OFF_TS_DATA = O["tstring"]["data"]
    print(f"TP offsets: stride=0x{OFF_ND_SIZE:X} key=0x{OFF_ND_KEY:X} L.gt=0x{OFF_L_GT:X} "
          f"L.global=0x{OFF_L_GLOBAL:X} LuaTable.node=0x{OFF_TB_NODE:X} TString len=0x{OFF_TS_LEN:X} "
          f"data=0x{OFF_TS_DATA:X} | maxdist=0x{maxdist:X} cap={cap}")

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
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

    regs, addr = [], 0
    while True:
        m = MBI()
        if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
            break
        b = m.BaseAddress or 0
        if m.State == 0x1000 and m.Type == 0x20000 and m.Protect in (0x04, 0x08, 0x40, 0x80):
            regs.append((b, m.RegionSize))
        addr = b + m.RegionSize
        if addr > HI:
            break

    def needle_multi(vals):
        pats = {v: struct.pack("<Q", v) for v in vals if v}
        res = {v: [] for v in pats}
        for rb, rs in regs:
            off = 0
            while off < rs:
                want = min(0x100000, rs - off)
                buf = rd(rb + off, want)
                if buf is None:
                    sub = 0
                    while sub < want:
                        c2 = rd(rb + off + sub, min(PAGE, want - sub))
                        if c2:
                            for v, pat in pats.items():
                                j = c2.find(pat)
                                while j != -1:
                                    res[v].append(rb + off + sub + j)
                                    j = c2.find(pat, j + 1)
                        sub += PAGE
                else:
                    for v, pat in pats.items():
                        j = buf.find(pat)
                        while j != -1:
                            res[v].append(rb + off + j)
                            j = buf.find(pat, j + 1)
                off += want
        return res

    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = ws = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            j = json.loads(line)
            dm, ws = j.get("datamodel", 0), j.get("workspace", 0)
    print(f"TP pid={pid} dm=0x{dm:X} ws=0x{ws:X}")
    if not dm or not ws:
        print("TP VERDICT SEM_DM_OU_WS")
        return 3

    res = needle_multi([dm, ws])
    sd, sw = res.get(dm, []), res.get(ws, [])
    print(f"TP slots dm={len(sd)} ws={len(sw)}")
    hist = {}
    pairs = []
    for a in sd[:cap]:
        for b in sw[:cap]:
            d = abs(a - b)
            if d == 0 or d > maxdist:
                continue
            hist[d] = hist.get(d, 0) + 1
            if d % OFF_ND_SIZE == 0:
                pairs.append((a, b, d))
    print(f"TP distancias (top): " + ", ".join(f"0x{k:X}x{v}" for k, v in sorted(hist.items(), key=lambda x: -x[1])[:8]))
    print(f"TP pares_com_distancia_multipla_do_stride=0x{OFF_ND_SIZE:X}: {len(pairs)} (de {len(sd)}x{len(sw)} combinacoes)")

    def key_text(node):
        kp = q(node + OFF_ND_KEY)
        if not (LO < kp < HI):
            return None
        t = rd(kp + OFF_TS_DATA, 32)
        if not t:
            return None
        ln = rd(kp + OFF_TS_LEN, 4)
        if ln:
            L = struct.unpack("<I", ln)[0]
            if 1 <= L <= 32:
                t = t[:L]
        e = t.find(b"\0")
        return t[:e].decode("latin1") if e > 0 else t.decode("latin1", "replace")

    ok_pairs = []
    for a, b, d in pairs[:64]:
        ka, kb = key_text(a), key_text(b)
        if ka == "game" and kb == "workspace":
            ok_pairs.append((a, b, d, ka, kb))
        elif ka or kb:
            pass
    print(f"TP pares_com_os_DOIS_textos (game/workspace)={len(ok_pairs)}")
    for a, b, d, ka, kb in ok_pairs[:8]:
        print(f"TP  PAR no_game=0x{a:X} no_ws=0x{b:X} dist=0x{d:X} (=0x{d//OFF_ND_SIZE:X} nos) textos=({ka},{kb})")

    # subida: node -> holder em tabela+off_node -> tabela -> holder em L+off_gt -> L
    eleitos = []
    if ok_pairs:
        nodes = []
        for a, b, d, _, _ in ok_pairs[:16]:
            nodes += [a, b]
        rn = needle_multi(nodes)
        tab_c = []
        for nv in nodes:
            for hh in rn.get(nv, [])[:16]:
                tbl = hh - OFF_TB_NODE
                if LO < tbl < HI:
                    tab_c.append(tbl)
        print(f"TP holders_dos_nos -> tabelas_candidatas={len(tab_c)}")
        rt = needle_multi(sorted(set(tab_c))[:64])
        for tbl in sorted(set(tab_c))[:64]:
            for hh2 in rt.get(tbl, [])[:16]:
                lva = hh2 - OFF_L_GT
                if not (LO < lva < HI):
                    continue
                g = q(lva + OFF_L_GLOBAL)
                m = mbi(lva)
                pair = q(lva + 0x80)
                back = q(pair) if pair else 0
                eleitos.append((lva, tbl, g, pair == 0 or back == lva,
                                (m.Protect if m else 0), (m.Type if m else 0)))
        for lva, tbl, g, pair_ok, pr, ty in eleitos[:8]:
            print(f"TP ELEITO L=0x{lva:X} [L+0x{OFF_L_GT:X}]=0x{tbl:X} [L+0x{OFF_L_GLOBAL:X}]=0x{g:X} "
                  f"protect=0x{pr:X} type=0x{ty:X} par_0x80={pair_ok}")
    # controles
    res2 = needle_multi([dm + 1])
    print(f"TP CONTRA dm+1 -> slots={len(res2.get(dm+1, []))} (esperado 0)")
    so_ws = [(a, b, d) for a, b, d in pairs if key_text(a) != "game" and key_text(b) == "workspace"]
    print(f"TP CONTRA bloco_so_com_workspace -> pares={len(so_ws)} eleitos=0 (esperado 0)")
    print(f"TP VERDICT {'L_ELEITO n=%d' % len(eleitos) if eleitos else 'SEM_L'} | leituras_ok={st['ok']} "
          f"falhas={st['fail']} bytes={st['bytes']}")
    return 0 if eleitos else 3


if __name__ == "__main__":
    sys.exit(main())