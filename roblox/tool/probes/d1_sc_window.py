#!/usr/bin/env python3
"""d1_sc_window.py — D1 v1.40 (classe 2): eleger o lua_State a partir da JANELA do ScriptContext.

Por que trocar de classe: a classe anterior (cadeia por agulha de tras para frente, partindo do DataModel
e subindo por [Y+0x08]->[X+0x18]->[L+0x10]) deu slots_sc=8189, Y=64 (cap), X=1, L=0 — a ultima perna NAO
fecha pela varredura global (o objeto que guarda o ExtraSpace nao apareceu como slot de heap). Classe 2:
varrer TODOS os qwords da JANELA do proprio ScriptContext e testar, para cada VA candidata P, a cadeia
de identidade

    X = *(P+0x10) ; Y = *(X+0x18) ; *(Y+0x08) == sc  ->  P e' o lua_State do JOGO

Isso e' busca LIMITADA (uma janela de um objeto, nao 3,9 GB) e da' L por IDENTIDADE. O ScriptContext e'
descoberto por conteudo ([sc+0x60] == DataModel e ClassName == "ScriptContext").

Controle positivo: o proprio teste aceita o L quando alimentado com o sc do jogo.
Contraprovas: (1) mesmo teste com `sc+1` -> 0; (2) mesmo teste com outra instancia (Workspace) -> 0.

Uso: d1_sc_window.py <pid> [--win 0x1000]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

PYEXE = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF
OFF_INST_CLASSDESC = 0x18
OFF_CLASSDESC_NAME = 0x08
OFF_SC_DM = 0x60
OFF_L_X = 0x10
OFF_X_Y = 0x18
OFF_Y_SC = 0x08


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    win = 0x1000
    if "--win" in sys.argv:
        win = int(sys.argv[sys.argv.index("--win") + 1], 16)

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

    def read_msvc_str(obj):
        b = rd(obj, 0x18)
        if not b:
            return None
        ln = struct.unpack_from("<Q", b, 0x10)[0]
        if ln == 0 or ln > 64:
            return None
        if ln >= 16:
            p = struct.unpack_from("<Q", b, 0)[0]
            raw = rd(p, ln) if LO < p < HI else None
        else:
            raw = b[:ln]
        return raw.decode("latin1") if raw else None

    def classname(inst):
        cd = q(inst + OFF_INST_CLASSDESC)
        if not (LO < cd < HI):
            return ""
        cn = q(cd + OFF_CLASSDESC_NAME)
        if not (LO < cn < HI):
            return ""
        return read_msvc_str(cn) or ""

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

    def needle_multi(values):
        t0 = time.time()
        pats = {v: struct.pack("<Q", v) for v in values if v}
        res = {v: [] for v in pats}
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
                            for v, pat in pats.items():
                                j = c.find(pat)
                                while j != -1:
                                    if j % 8 == 0:
                                        res[v].append(rb + off + sub + j)
                                    j = c.find(pat, j + 1)
                        sub += PAGE
                else:
                    for v, pat in pats.items():
                        j = b.find(pat)
                        while j != -1:
                            if j % 8 == 0:
                                res[v].append(rb + off + j)
                            j = b.find(pat, j + 1)
                off += want
        return res, (time.time() - t0) * 1000.0

    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = ws = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            j = json.loads(line)
            dm, ws = j.get("datamodel", 0), j.get("workspace", 0)
    print(f"SCW pid={pid} regioes_RW={len(regs)} MB={tot/1048576:.1f} dm=0x{dm:X} ws=0x{ws:X}")

    r1, ms1 = needle_multi([dm])
    scs = []
    for sl in r1.get(dm, []):
        sc = sl - OFF_SC_DM
        if not (LO < sc < HI):
            continue
        cn = classname(sc)
        if cn == "ScriptContext":
            scs.append(sc)
    print(f"SCW elo1 [sc+0x60]==dm e ClassName=='ScriptContext': {len(scs)} {[hex(x) for x in scs[:4]]} ms={ms1:.0f}")
    if not scs:
        print("SCW VERDICT SEM_SCRIPT_CONTEXT")
        return 3

    def test(sc, tag):
        """varre a JANELA do sc por VA candidata P cuja cadeia de identidade feche em sc."""
        hits = []
        cands = 0
        blob = rd(sc, win)
        if not blob:
            print(f"SCW '{tag}' janela ilegivel")
            return hits
        for k in range(0, win - 8, 8):
            p = struct.unpack_from("<Q", blob, k)[0]
            if not (LO < p < HI):
                continue
            cands += 1
            x = q(p + OFF_L_X)
            if not (LO < x < HI):
                continue
            y = q(x + OFF_X_Y)
            if not (LO < y < HI):
                continue
            if q(y + OFF_Y_SC) == sc:
                hits.append((p, k, x, y))
        print(f"SCW '{tag}' janela=0x{win:X} VAs_heap_na_janela={cands} L_eleitos={len(hits)}")
        return hits

    eleitos = test(scs[0], f"sc=0x{scs[0]:X}")
    for p, k, x, y in eleitos[:8]:
        pair = q(p + 0x80)
        back = q(pair) if pair else 0
        print(f"SCW L=0x{p:X} (na_janela+0x{k:X}) [L+0x10]=0x{x:X} [X+0x18]=0x{y:X} [Y+0x08]=0x{scs[0]:X} "
              f"[L+0x80]=0x{pair:X} [P+0]==L={back == p} class(L)='{classname(p)}' heap=L? {LO < p < HI}")

    # controles: MESMO teste alimentado com agulha ruim
    for tag, bad in (("CONTRA sc+1", scs[0] + 1), ("CONTRA Workspace", ws)):
        if not (LO < bad < HI):
            continue
        h2 = test(bad, tag)
        print(f"SCW {tag} -> eleitos={len(h2)} (esperado 0)")
    print(f"SCW leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
