#!/usr/bin/env python3
"""d1_oracle_sc.py — ORDEM v1.46 D1 fase 2: aplica os offsets MEDIDOS pelo oraculo (oracle_layout.cpp) na
janela LIMITADA do ScriptContext do cliente, read-only.

Offsets vem de C:/hv/oracle_offsets.json (medidos na MINHA VM, mesma arvore Luau do repo):
  lua_State: global=0x18, gt=0x58 ; global-L=0x90
  LuaTable : node=0x20, lsizenode=0x6
  LuaNode  : size=0x20, val=+0x00, key=+0x10   (key = {Value(+0), extra(+8)} -> tt em extra[0])
  TString  : hash=0x10, len=0x14, data=0x18
  TValue   : size=0x10, tt=0x0C, payload=+0x00
  par [L+k]->[Q+0]==L: NAO EXISTE nesta build (oraculo: k=-1) -> checagem (ii) NAO se aplica
Cadeia exigida por candidato P: [P+0x58]=gt -> [gt+0x20]=node ; no com chave "game" (TString) / valor == DataModel.
Controles: sc+1 -> 0 ; OUTRA CLASSE (janela do Workspace, mesmos offsets) -> 0 ; 3/3 execucoes.

Uso: d1_oracle_sc.py <pid> [--win 0x2000] [--cap 4096]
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
    win = 0x2000
    if "--win" in sys.argv:
        win = int(sys.argv[sys.argv.index("--win") + 1], 16)
    cap = 4096
    if "--cap" in sys.argv:
        cap = int(sys.argv[sys.argv.index("--cap") + 1])

    O = json.load(open(JSONF, encoding="utf-8"))
    OFF_L_GLOBAL = O["off_lua_State_global"]          # 0x18
    OFF_L_GT = O["off_lua_State_gt"]                  # 0x58
    OFF_TB_NODE = O["luatable"]["node"]               # 0x20
    OFF_TB_LSIZE = O["luatable"]["lsizenode"]         # 0x6
    OFF_ND_KEY = O["luanode"]["key"]                  # 0x10
    OFF_TS_LEN = O["tstring"]["len"]                  # 0x14
    OFF_TS_DATA = O["tstring"]["data"]                # 0x18
    OFF_TV_TT = O["tvalue"]["tt"]                     # 0xC
    print(f"OSC offsets_do_oraculo: L.global=0x{OFF_L_GLOBAL:X} L.gt=0x{OFF_L_GT:X} "
          f"LuaTable.node=0x{OFF_TB_NODE:X} lsizenode=0x{OFF_TB_LSIZE:X} LuaNode.key=0x{OFF_ND_KEY:X} "
          f"TString.len=0x{OFF_TS_LEN:X} data=0x{OFF_TS_DATA:X} TValue.tt=0x{OFF_TV_TT:X} "
          f"global_minus_L=0x{O['global_minus_L']:X} par={O.get('pair_off', 'nao_no_json')}")

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"OSC FAIL OpenProcess err={C.get_last_error()}")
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

    def needle(value):
        pat = struct.pack("<Q", value)
        hits = []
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
                            j = c2.find(pat)
                            while j != -1:
                                if j % 8 == 0:
                                    hits.append(rb + off + sub + j)
                                j = c2.find(pat, j + 1)
                        sub += PAGE
                else:
                    j = buf.find(pat)
                    while j != -1:
                        if j % 8 == 0:
                            hits.append(rb + off + j)
                        j = buf.find(pat, j + 1)
                off += want
        return hits

    def classname(inst):
        cd = q(inst + 0x18)
        if not (LO < cd < HI):
            return ""
        cn = q(cd + 0x8)
        if not (LO < cn < HI):
            return ""
        b = rd(cn, 0x18)
        if not b:
            return ""
        ln = struct.unpack_from("<Q", b, 0x10)[0]
        if not (1 <= ln <= 64):
            return ""
        raw = rd(struct.unpack_from("<Q", b, 0)[0], ln) if ln >= 16 else b[:ln]
        return raw.decode("latin1") if raw else ""

    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = ws = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            j = json.loads(line)
            dm, ws = j.get("datamodel", 0), j.get("workspace", 0)
    sc = 0
    for sl in needle(dm):
        cand = sl - 0x60
        if classname(cand) == "ScriptContext":
            sc = cand
            break
    print(f"OSC pid={pid} dm=0x{dm:X} ws=0x{ws:X} sc=0x{sc:X} (por conteudo: [sc+0x60]==dm e ClassName)")
    if not sc:
        print("OSC VERDICT SEM_SCRIPT_CONTEXT")
        return 3

    def key_text(node_va):
        """chave do no: key em node+0x10 = {Value(+0), extra(+8)}; tt em extra[0]; TString texto em +0x18."""
        kp = q(node_va + OFF_ND_KEY)
        if not (LO < kp < HI):
            return None
        ttb = rd(node_va + OFF_ND_KEY + 8, 1)
        if not ttb or ttb[0] != LUA_TSTRING:
            return None
        lnb = rd(kp + OFF_TS_LEN, 4)
        if not lnb:
            return None
        ln = struct.unpack("<I", lnb)[0]
        if not (1 <= ln <= 32):
            return None
        t = rd(kp + OFF_TS_DATA, ln)
        return t.decode("latin1") if t else None

    def scan(center, tag):
        """varre center-win..center+win; devolve (eleitos, funil)."""
        t0 = center - win
        buf = rd(t0, 2 * win)
        if not buf:
            print(f"OSC '{tag}' janela ilegivel")
            return [], {}
        cands = 0
        f = {"P": 0, "G": 0, "gt": 0, "node_array": 0, "chave_game": 0, "identidade_dm": 0, "chave_ws": 0}
        hits = []
        for k in range(0, 2 * win - 8, 8):
            p = struct.unpack_from("<Q", buf, k)[0]
            if not (LO < p < HI):
                continue
            cands += 1
            if cands > cap:
                break
            f["P"] += 1
            g = q(p + OFF_L_GLOBAL)
            if not (LO < g < HI):
                continue
            f["G"] += 1
            gt = q(p + OFF_L_GT)
            if not (LO < gt < HI):
                continue
            f["gt"] += 1
            node = q(gt + OFF_TB_NODE)
            lsb = rd(gt + OFF_TB_LSIZE, 1)
            if not (LO < node < HI) or not lsb:
                continue
            n = 1 << (lsb[0] & 0x1F)
            if n > 1024:
                continue
            f["node_array"] += 1
            got_game = 0
            for i in range(n):
                nv = node + i * O["luanode"]["size"]
                t = key_text(nv)
                if t == "game":
                    f["chave_game"] += 1
                    got_game = q(nv + O["luanode"]["val"])
                    if got_game == dm:
                        f["identidade_dm"] += 1
                elif t == "workspace":
                    f["chave_ws"] += 1
            if f["identidade_dm"] and got_game == dm:
                hits.append((p, gt, node, n))
        m = mbi(center)
        pr = m.Protect if m else 0
        print(f"OSC '{tag}' centro=0x{center:X} janela=0x{win:X} candidatos={f['P']} (cap={cap}) FUNIL={f} "
              f"eleitos={len(hits)} centro_protect=0x{pr:X}")
        return hits, f

    ele, funil = scan(sc, "sc")
    for p, gt, node, n in ele[:4]:
        m = mbi(p)
        print(f"OSC ELEITO L=0x{p:X} [L+0x{OFF_L_GT:X}]=gt=0x{gt:X} node=0x{node:X} n={n} "
              f"protect=0x{(m.Protect if m else 0):X} type=0x{(m.Type if m else 0):X}")
    h2, f2 = scan(sc + 1, "CONTRA sc+1")
    h3, f3 = scan(ws, "CONTRA outra_classe(Workspace)")
    print(f"OSC CONTRA sc+1 -> eleitos={len(h2)} (esperado 0) | CONTRA Workspace -> eleitos={len(h3)} (esperado 0)")
    print(f"OSC VERDICT {'L_ELEITO n=%d' % len(ele) if ele else 'SEM_L'} | "
          f"leituras_ok={st['ok']} falhas={st['fail']} bytes={st['bytes']}")
    return 0 if ele else 3


if __name__ == "__main__":
    sys.exit(main())