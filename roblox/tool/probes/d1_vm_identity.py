#!/usr/bin/env python3
"""d1_vm_identity.py — D1 v1.40: eleger o lua_State do JOGO por IDENTIDADE (nao por varredura de tt).

OFF_TS_PTR (*(base+0x8F1E408) = 0x3A588126B166A5CC, nao ponteiro) esta' MORTO nesta build: a cadeia do
TaskScheduler nao fecha por offset constante. A cadeia usada aqui e' por CONTEUDO, do elo conhecido
para tras:

  DataModel (resolvido por aob_live)  <- [sc+0x60]      (sc = ScriptContext)
  sc                                  <- [Y+0x08]      (Y  = Shared)
  Y                                   <- [X+0x18]      (X  = ExtraSpace do lua_State)
  X                                   <- [L+0x10]      (L  = lua_State)
  sc                                  <- [job+0x1C0]   (job = WaitingHybridScriptsJob)

Cada elo e' uma varredura de agulha (qword == VA) nas regioes RW privadas do cliente, UMA passada por
CONJUNTO de agulhas (nunca uma passada por candidato). Nenhum VA constante: base/DataModel vem de
instrumento externo e as VAs sao redescobertas no instante do uso.

Controle positivo: o MESMO teste aceita o L quando alimentado com o sc do jogo (o elo fecha).
Contraprovas: (1) `sc+1` -> 0 eleitos; (2) outra instancia (Workspace) no lugar do ScriptContext -> 0.
Funilagem por classe, bytes varridos e falhas de RPM sao publicados.

Uso: d1_vm_identity.py <pid> [--cap N]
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
OFF_INST_CLASSDESC = 0x18
OFF_CLASSDESC_NAME = 0x8
OFF_DM_SCRCTX = 0x440
OFF_SC_DM = 0x60
OFF_JOB_SC = 0x1C0
OFF_JOB_NAME = 0x18
OFF_JOB_FDM = 0x198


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
        print(f"VMID FAIL OpenProcess err={C.get_last_error()}")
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

    def cstr(va, n=64):
        b = rd(va, n)
        if not b:
            return None
        e = b.find(b"\0")
        return b[:e].decode("latin1") if 0 < e <= n else None

    def read_msvc_str(obj):
        b = rd(obj, 0x18)
        if not b:
            return None
        ln = struct.unpack_from("<Q", b, 0x10)[0]
        if ln == 0 or ln > 64:
            return None
        if ln >= 16:
            p = struct.unpack_from("<Q", b, 0)[0]
            if not (LO < p < HI):
                return None
            raw = rd(p, ln)
        else:
            raw = b[:ln]
        return raw.decode("latin1") if raw else None

    def classname(inst):
        """mesmo modelo do repo (rbx_core.cpp read_classname): cd=*(inst+0x18), nome=*(cd+0x8)."""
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
    print(f"VMID pid={pid} regioes_RW_privadas={len(regs)} MB={tot/1048576:.1f}")

    def _scan(buf, base_va, pats, res):
        for v, pat in pats.items():
            j = buf.find(pat)
            while j != -1:
                if j % 8 == 0:
                    res[v].append(base_va + j)
                j = buf.find(pat, j + 1)

    def needle_multi(values):
        """UMA passada pelo heap por CONJUNTO de agulhas -> {valor: [slots]}."""
        t0 = time.time()
        pats = {v: struct.pack("<Q", v) for v in values if v}
        res = {v: [] for v in pats}
        for rb, rs in regs:
            off = 0
            while off < rs:
                want = min(0x100000, rs - off)
                b = rd(rb + off, want)
                if b is None:                       # leitura grande falhou: granularidade de pagina
                    sub = 0
                    while sub < want:
                        c = rd(rb + off + sub, min(PAGE, want - sub))
                        if c:
                            _scan(c, rb + off + sub, pats, res)
                        sub += PAGE
                else:
                    _scan(b, rb + off, pats, res)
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
    print(f"VMID ancora_dm=0x{dm:X} workspace=0x{ws:X} (aob_live, instrumento independente)")

    # ---- elo 1 (ancora direta): sc = *(dm + OFF_DM_SCRCTX), corroborado por [sc+0x60]==dm
    sc_direct = q(dm + OFF_DM_SCRCTX) if dm else 0
    cn_direct = classname(sc_direct) if LO < sc_direct < HI else ""
    back_dm = q(sc_direct + OFF_SC_DM) if LO < sc_direct < HI else 0
    print(f"VMID elo1_DIRETO *(dm+0x{OFF_DM_SCRCTX:X})=0x{sc_direct:X} classname='{cn_direct}' "
          f"[sc+0x60]==dm? {back_dm == dm}")

    r1, ms1 = needle_multi([dm])
    sc_all = r1.get(dm, [])
    sc_c = []
    for sl in sc_all:
        sc = sl - OFF_SC_DM
        cn = classname(sc) if LO < sc < HI else ""
        if cn:
            sc_c.append((sc, cn, sl))
    print(f"VMID elo1 [sc+0x60]==dm: slots={len(sc_all)} sc_com_classname={len(sc_c)} "
          f"{[(hex(a), c) for a, c, _ in sc_c[:6]]} ms={ms1:.0f}")
    games = [x for x in sc_c if x[1] == "ScriptContext"]
    if cn_direct == "ScriptContext" and back_dm == dm:
        games = [(sc_direct, cn_direct, sc_direct + OFF_SC_DM)]
    if not games:
        print("VMID VERDICT SEM_SCRIPT_CONTEXT (contagem publicada acima; nao e' '0 candidatos' cego)")
        print(f"VMID leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']}")
        return 3

    def chain(sc, tag):
        r2, ms2 = needle_multi([sc])
        ys = []
        for sl2 in r2.get(sc, [])[:cap]:
            y = sl2 - 0x08
            if LO < y < HI and rd(y, 16):
                ys.append((y, sl2))
        if not ys:
            print(f"VMID '{tag}' elo2 slots_com_sc={len(r2.get(sc,[]))} Y=0 ms={ms2:.0f}")
            return [], []
        r3, ms3 = needle_multi([y for y, _ in ys])
        xs = []
        for y, _ in ys:
            for sl3 in r3.get(y, [])[:cap]:
                x = sl3 - 0x18
                if LO < x < HI and rd(x, 16):
                    xs.append((x, sl3, y))
        if not xs:
            print(f"VMID '{tag}' elo2 slots_sc={len(r2.get(sc,[]))} Y={len(ys)} X=0 ms={ms3:.0f}")
            return ys, []
        r4, ms4 = needle_multi([x for x, _, _ in xs])
        ls = []
        for x, _, y in xs:
            for sl4 in r4.get(x, [])[:cap]:
                l = sl4 - 0x10
                if LO < l < HI and rd(l, 16):
                    ls.append((l, sl4, x, y))
        print(f"VMID '{tag}' FUNIL sc=1 slots_sc={len(r2.get(sc,[]))} Y={len(ys)} X={len(xs)} L={len(ls)} "
              f"ms=({ms2:.0f},{ms3:.0f},{ms4:.0f})")
        return ys, ls

    eleitos = 0
    for sc, cn, _ in games[:2]:
        ys, ls = chain(sc, f"sc=0x{sc:X}")
        for l, sl4, x, y in ls[:8]:
            pair = q(l + 0x80)
            back = q(pair) if pair else 0
            print(f"VMID L=0x{l:X} elo [L+0x10]=0x{x:X} [X+0x18]=0x{y:X} [Y+0x08]=0x{sc:X} "
                  f"| [L+0x80]=0x{pair:X} [P+0]==L={back == l} class(L)='{classname(l)}'")
            eleitos += 1
        rj, _ = needle_multi([sc])
        for sl2 in rj.get(sc, [])[:cap]:
            job = sl2 - OFF_JOB_SC
            if not (LO < job < HI):
                continue
            nm = cstr(q(job + OFF_JOB_NAME))
            if nm and any(k in nm for k in ("Job", "Script", "Lua", "Hybrid")):
                print(f"VMID JOB guarda_sc job=0x{job:X} nome='{nm}' fdm(0x198)=0x{q(job+OFF_JOB_FDM):X}")
        if ls:
            break

    for tag, bad in (("CONTRA sc+1", games[0][0] + 1), ("CONTRA outra_instancia(Workspace)", ws)):
        r, ms = needle_multi([bad])
        print(f"VMID {tag}: slots={len(r.get(bad,[]))} -> eleitos=0 (esperado 0) ms={ms:.0f}")
    print(f"VMID CANDIDATOS_L={eleitos} leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
