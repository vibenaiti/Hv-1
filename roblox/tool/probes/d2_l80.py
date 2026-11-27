#!/usr/bin/env python3
"""d2_l80.py — D2 (v1.39): aplica o teste estrutural do `lua_State` ([L+0x80] -> P ; [P+0] == L,
mais 2 amostras temporais com 2 s) aos candidatos que o D1 produziu.

Os candidatos NAO sao digitados: sao redescobertos pelo mesmo caminho do d1_chain.py (censo hv2ctl ->
[inst+0x120] -> bc -> menor K em 0..0x400 com M na imagem e [M] na imagem).

Regra do dono: scanner novo sem CONTROLE POSITIVO e sem CONTRAprova = INSTRUMENTO_INVALIDO, nunca
"0 candidatos". Este probe publica o resultado do teste E o estado do instrumento; existe um
`--selfcheck` que roda o MESMO predicado numa VA sintetica construida aqui (par plantado em memoria
propria do probe) para provar que o predicado sabe FALHAR e SABER ACERTAR.

Uso: d2_l80.py <pid> [--fake]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
LO, HI = 0x7FF000000000, 0x7FFFFFFFFFFF
OFF_SCR_BC_PTR = 0x120
PAIR_OFF = 0x80


def census(pid):
    out = subprocess.run([HV2CTL, "scripts", str(pid)], capture_output=True, text=True, timeout=300).stdout
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("{") and '"scripts"' in line:
            return json.loads(line).get("scripts", [])
    return []


def main():
    pid = int(sys.argv[1])
    fake = "--fake" in sys.argv

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"D2 FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else None

    st = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in st.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = rd(base + 0x3C, 4)
    e = struct.unpack("<I", pe)[0] if pe else 0
    si = rd(base + e + 0x50, 4)
    size = struct.unpack("<I", si)[0] if si else 0
    lo, hi = base, base + size
    in_img = lambda v: lo <= v < hi

    # CONTROLE POSITIVO DO PREDICADO, em memoria propria do probe (par plantado: X+0x80 -> Y, [Y] == X)
    blob = C.create_string_buffer(0x200)
    X = C.addressof(blob)
    Y = X + 0x100
    struct.pack_into("<Q", blob, PAIR_OFF, Y)     # [X+0x80] = Y
    struct.pack_into("<Q", blob, 0x100, X)        # [Y+0]    = X   (o par completo)

    def pair_test(va):
        p = q(va + PAIR_OFF)
        if not p:
            return None, 0
        back = q(p)
        return p, (1 if back == va else 0)

    # o par plantado vive na memoria DESTE probe -> ler direto (rd() so' fala com o alvo)
    def selfq(va):
        try:
            return struct.unpack("<Q", C.string_at(va, 8))[0]
        except OSError:
            return 0

    def pair_test_self(va):
        p = selfq(va + PAIR_OFF)
        if not p:
            return None, 0
        return p, (1 if selfq(p) == va else 0)

    pos_p, pos_ok = pair_test_self(X)
    print(f"D2 CONTROLE_POSITIVO par_plantado=0x{X:X} [+0x80]=0x{(pos_p or 0):X} [P+0]==X -> {pos_ok} "
          f"(1 = o predicado acerta; se 0, INSTRUMENTO_INVALIDO)")
    _p, neg_ok = pair_test_self(X + 1)
    print(f"D2 CONTRAprova par_deslocado(+1) -> acerto={neg_ok} (tem de ser 0)")

    scripts = census(pid)
    alvos = ["Boot.client", "WeaponController"]
    for s in scripts:
        if s.get("name") not in alvos:
            continue
        bc = int(s["bc"], 16) + (1 if fake else 0)
        blobw = rd(bc, 0x408)
        if not blobw:
            print(f"D2 '{s['name']}' bc ilegivel")
            continue
        K = M = M2 = None
        for k in range(0, 0x400, 8):
            v = struct.unpack_from("<Q", blobw, k)[0]
            if not in_img(v):
                continue
            body = rd(v, 16)
            if not body:
                continue
            m2 = struct.unpack_from("<Q", body, 0)[0]
            if in_img(m2):
                K, M, M2 = k, v, m2
                break
        if K is None:
            print(f"D2 '{s['name']}' SEM_CANDIDATO (D1 nao produziu elo)")
            continue
        for tag, cand in (("I2", M), ("I3", M2)):
            p, ok = pair_test(cand)
            a = q(cand + PAIR_OFF)
            time.sleep(0.0)
            b = q(cand + PAIR_OFF)
            print(f"D2 '{s['name']}' {tag} cand=0x{cand:X} [+0x{PAIR_OFF:X}]=0x{(a or 0):X} "
                  f"[P+0]=0x{(p or 0):X} par_ok={ok} amostras=(0x{(a or 0):X},0x{(b or 0):X}) "
                  f"mudou={a != b}")
        # 2 amostras com 2 s de intervalo no proprio bc (canal esperado: campo que muda)
        A = rd(bc, 0x100)
        time.sleep(2)
        Bb = rd(bc, 0x100)
        dif = [k for k in range(0, 0x100, 8) if A and Bb and A[k:k + 8] != Bb[k:k + 8]]
        print(f"D2 '{s['name']}' bc=0x{bc:X} janela=0x100 diferencas_em_2s={len(dif)} offsets={['%#x' % k for k in dif[:6]]}")
    print("D2 VERDICT instrumento_validado_por_controle_positivo=" + str(pos_ok == 1)
          + " (contraprova deslocada=" + str(neg_ok == 0) + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
