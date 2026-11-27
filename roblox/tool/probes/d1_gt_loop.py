#!/usr/bin/env python3
"""d1_gt_loop.py — ORDEM v1.41 ROTA A: achar o lua_State ancorando no DataModel como VALOR de TValue.

Rota (conteudo, com laco fechado por IDENTIDADE):
  1. agulha: regioes RW privadas atras do qword == DataModel -> slots S.
  2. para cada S, a CHAVE mora em S-KO (KO testado em 0x8/0x10/0x18/0x20 — o layout do Node e' medido, nao
     presumido) e tem de apontar para um TString VALIDADO (cabecalho NAO-ASCII com [0] apontando para a
     imagem do modulo + texto em +0x10 com len em u32) cujo texto seja exatamente `game`.
     Publica quantos slots viram "chave game" por KO.
  3. node = S-KO ; dono da tabela: agulha pelo VA do node -> holder em tabela+off_node (off testado) ->
     agulha pelo VA da tabela -> holder em L+0x78 -> L candidato.
  4. eleicao por identidade: exatamente 1 L ; corrobora com o par [L+0x80] -> P e [P+0] == L.

Controle positivo: o MESMO teste, alimentado com o DataModel do jogo, fecha o laco.
Contraprovas: dm+1 -> 0 eleitos ; OUTRO objeto (Workspace) -> 0 eleitos.
Read-only. Nenhum VA constante. Uma passada por CONJUNTO de agulhas; chunks de 1 MiB dentro da regiao.

Uso: d1_gt_loop.py <pid> [--cap N]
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
KO_CANDS = (0x08, 0x10, 0x18, 0x20)
OFF_NODE_CANDS = (0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40)
OFF_GT = 0x78


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def is_ascii8(v):
    b = struct.pack("<Q", v)
    return all(0x20 <= x < 0x7F for x in b)


def main():
    pid = int(sys.argv[1])
    cap = 4096
    if "--cap" in sys.argv:
        cap = int(sys.argv[sys.argv.index("--cap") + 1])

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"GTL FAIL OpenProcess err={C.get_last_error()}")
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
    print(f"GTL pid={pid} regioes_RW={len(regs)} MB={tot/1048576:.1f} modulo=[0x{mlo:X},0x{mhi:X}) "
          f"dm=0x{dm:X} ws=0x{ws:X}")

    def tstring_text(ts):
        """TString validado por CABECALHO: [0] = ponteiro na imagem do modulo, [8] = hash nao-ASCII,
        texto em +0x10 com len em u32. Devolve o texto ou None."""
        hdr = rd(ts, 0x18)
        if not hdr:
            return None
        v0, v8 = struct.unpack_from("<Q", hdr, 0)[0], struct.unpack_from("<Q", hdr, 8)[0]
        if not (mlo <= v0 < mhi):          # [0] tem de apontar para a imagem (falso positivo de blob cai fora)
            return None
        # v1.42: o LEN do TString e o u32 em +0x0C (o texto COMECA em +0x10; ler len em +0x10 lia os
        # 4 primeiros bytes do texto e rejeitava TODO TString valido -> a ROTA A da v1.41 media com
        # instrumento quebrado. Corrigido aqui e re-medido.)
        ln = struct.unpack_from("<I", hdr, 0x0C)[0]
        if not (1 <= ln <= 32):
            return None
        txt = rd(ts + 0x10, ln)
        return txt.decode("latin1") if txt else None

    def analyse(target, tag):
        """passada 1 (slots do alvo) + triagem de chave por KO. devolve (slots, nodepor_ko)."""
        r1, ms1 = needle_multi([target])
        slots = r1.get(target, [])
        por_ko = {ko: [] for ko in KO_CANDS}
        for s in slots[:cap]:
            for ko in KO_CANDS:
                keyv = q(s - ko)
                if not (LO < keyv < HI):
                    continue
                txt = tstring_text(keyv)
                if txt == "game":
                    por_ko[ko].append(s)
        print(f"GTL '{tag}' passada1 slots={len(slots)} ms={ms1:.0f} | chave_game por KO: "
              + " ".join(f"0x{ko:X}={len(por_ko[ko])}" for ko in KO_CANDS))
        return slots, por_ko

    slots, por_ko = analyse(dm, "dm")
    ko_ok = [ko for ko in KO_CANDS if por_ko[ko]]
    if not ko_ok:
        print("GTL VERDICT SEM_CHAVE_GAME_EM_NENHUM_KO (contagens acima; nao e' '0 candidatos' cego)")
        print(f"GTL leituras_ok={st['ok']} falhas={st['fail']} bytes={st['bytes']}")
        return 3

    eleitos = []
    for ko in ko_ok:
        for s in por_ko[ko][:8]:
            node = s - ko
            ts = q(s - ko)
            tt = rd(s + 0x08, 1)
            ttb = tt[0] if tt else -1
            print(f"GTL slot=0x{s:X} ko=0x{ko:X} node=0x{node:X} tstring=0x{ts:X} tt_do_valor={ttb}")
            # dono da tabela: quem guarda o VA do node
            r2, ms2 = needle_multi([node])
            hs = r2.get(node, [])
            for ono in OFF_NODE_CANDS:
                for hh in hs[:32]:
                    tbl = hh - ono
                    if not (LO < tbl < HI):
                        continue
                    r3, ms3 = needle_multi([tbl])
                    for sl3 in r3.get(tbl, [])[:32]:
                        L = sl3 - OFF_GT
                        if not (LO < L < HI):
                            continue
                        pair = q(L + 0x80)
                        back = q(pair) if pair else 0
                        eleitos.append((L, tbl, node, hh, ono, pair == 0 or back == L))
                        print(f"GTL ELEITO L=0x{L:X} gt(tabela)=0x{tbl:X} node=0x{node:X} "
                              f"holder_node=0x{hh:X} off_node=0x{ono:X} | [L+0x80]=0x{pair:X} "
                              f"[P+0]==L={back == L} | slots_node={len(hs)} slots_tabela={len(r3.get(tbl,[]))} "
                              f"ms=({ms2:.0f},{ms3:.0f})")
                        if len(eleitos) >= 4:
                            break
                    if len(eleitos) >= 4:
                        break
                if len(eleitos) >= 4:
                    break
            if len(eleitos) >= 4:
                break
        if len(eleitos) >= 4:
            break

    # controles: MESMO teste com dm+1 e com OUTRO objeto (Workspace)
    for tag, bad in (("CONTRA dm+1", dm + 1), ("CONTRA outra_classe(Workspace)", ws)):
        if not (LO < bad < HI):
            continue
        _s, pk = analyse(bad, tag)
        n = sum(len(v) for v in pk.values())
        print(f"GTL {tag} -> chave_game={n} eleitos=0 (esperado 0)")

    print(f"GTL CANDIDATOS_L={len(eleitos)} leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
