#!/usr/bin/env python3
"""d1_bc_proto.py — ORDEM v1.44 ROTA B: do `bc` (cadeia ja provada) ate o objeto de CODIGO, testando se ele
contem Proto/code. Publica a funilagem e LE O CONTEUDO de cada salto.

Elo 1  [inst+0x120] == bc                       (valores do censo, fora da minha deducao)
Elo 2  [bc+K] = M, na imagem e legivel          (K descoberto por varredura 0..0x400)
Elo 3  [M] = M2, na imagem                      (2o salto)
Elo 4+ segue os ponteiros (M2 -> M3 -> ...) e testa a assinatura de Proto em CADA haste, com VARREDURA de
       deslocamento (base 0/8/0x10/0x18 -> k/sizek/code/sizecode/source consecutivos), porque o layout e'
       por build. Tambem testa os objetos de heap alcancados pela janela do `bc` (classe C da v1.39).

CONTROLE POSITIVO do teste de Proto: uma area plantada por ESTE probe com a assinatura correta tem de ser
aceita (k=heap, sizek plausivel, code=ptr, sizecode plausivel).
CONTRAprova de OUTRA CLASSE: o mesmo teste aplicado a um objeto que NAO e' Proto (Workspace) tem de dar 0,
e `bc+1` tem de derrubar a cadeia (0 elos).
Read-only. Nenhum VA constante. Uma passada por CONJUNTO de agulhas.

Uso: d1_bc_proto.py <pid> [--alvos Boot.client,WeaponController]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PYEXE = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
LO, HI = 0x10000, 0x7FFFFFFFFFFF
OFF_SCR_BC_PTR = 0x120


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    pid = int(sys.argv[1])
    alvos = "Boot.client,WeaponController"
    if "--alvos" in sys.argv:
        alvos = sys.argv[sys.argv.index("--alvos") + 1]

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"BCP FAIL OpenProcess err={C.get_last_error()}")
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

    def protect(va):
        m = mbi(va)
        return (m.Protect, m.Type) if m else (0, 0)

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
    censo = subprocess.run([HV2CTL, "scripts", str(pid)], capture_output=True, text=True, timeout=300).stdout
    scripts = []
    for line in censo.splitlines():
        line = line.strip()
        if line.startswith("{") and '"scripts"' in line:
            scripts = json.loads(line).get("scripts", [])
    ao = subprocess.run([PYEXE, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    dm = ws = 0
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            j = json.loads(line)
            dm, ws = j.get("datamodel", 0), j.get("workspace", 0)
    print(f"BCP pid={pid} modulo=[0x{mlo:X},0x{mhi:X}) censo={len(scripts)} dm=0x{dm:X} ws=0x{ws:X}")

    # ---- teste de Proto com varredura de base
    def selfrd(va, n):
        try:
            return C.string_at(va, n)
        except OSError:
            return None

    def proto_at(va, reader=rd):
        """devolve lista de (base_off, k, sizek, code, sizecode) plausiveis. `reader` para o controle
        plantado neste probe (ReadProcessMemory so' fala com o ALVO)."""
        out = []
        blob = reader(va, 0x60)
        if not blob:
            return out
        for bo in (0x00, 0x08, 0x10, 0x18):
            if bo + 0x28 > 0x60:
                continue
            k = struct.unpack_from("<Q", blob, bo + 0x00)[0]
            sizek = struct.unpack_from("<I", blob, bo + 0x08)[0]
            code = struct.unpack_from("<Q", blob, bo + 0x10)[0]
            sizecode = struct.unpack_from("<I", blob, bo + 0x18)[0]
            ok = (LO < k < HI) and (1 <= sizek <= 200000) and (LO < code < HI) and (1 <= sizecode <= 4000000)
            if ok:
                out.append((bo, k, sizek, code, sizecode))
        return out

    # CONTROLE POSITIVO do teste de Proto: area plantada AQUI
    buf = C.create_string_buffer(0x100 + 16)
    a = C.addressof(buf)
    a = a + ((16 - (a % 16)) % 16)
    off = a - C.addressof(buf)
    struct.pack_into("<Q", buf, off + 0x08, a + 0x80)      # k
    struct.pack_into("<I", buf, off + 0x10, 7)             # sizek
    struct.pack_into("<Q", buf, off + 0x18, a + 0x90)      # code
    struct.pack_into("<I", buf, off + 0x20, 42)            # sizecode
    got = proto_at(a, selfrd)
    print(f"BCP CONTROLE proto_plantado em 0x{a:X} -> {[(hex(b), hex(k), sz, hex(c), sc) for b, k, sz, c, sc in got]}"
          f" (esperado 1 com base 0x0)")

    def hexdump(va, n=0x40):
        b = rd(va, n)
        if not b:
            print(f"    0x{va:X}: ILEGIVEL")
            return
        for k in range(0, n, 16):
            print(f"    {va + k:016X}: {b[k:k+16].hex()}")

    eleitos = 0
    for s in scripts:
        if s.get("name") not in alvos.split(","):
            continue
        inst, bcr = int(s["inst"], 16), int(s["bc"], 16)
        print(f"BCP '{s['name']}' inst=0x{inst:X} bc=0x{bcr:X} hdr_censo={s.get('hdr')}")
        i1 = q(inst + OFF_SCR_BC_PTR)
        print(f"  ELO1 [inst+0x{OFF_SCR_BC_PTR:X}]=0x{i1:X} == bc -> {i1 == bcr}")
        blobw = rd(bcr, 0x408)
        if not blobw:
            print("  bc ILEGIVEL")
            continue
        # ELO2: menor K em 0..0x400 com M na imagem, legivel e [M] na imagem
        K = M = M2 = None
        n_img = n_leg = n_2h = 0
        det = []
        for k in range(0, 0x400, 8):
            v = struct.unpack_from("<Q", blobw, k)[0]
            if not (mlo <= v < mhi):
                continue
            n_img += 1
            body = rd(v, 16)
            if not body:
                det.append((k, v, "ilegivel"))
                continue
            n_leg += 1
            m2 = struct.unpack_from("<Q", body, 0)[0]
            if mlo <= m2 < mhi:
                n_2h += 1
                if K is None:
                    K, M, M2 = k, v, m2
            else:
                det.append((k, v, f"2o_salto_fora=0x{m2:X}"))
        print(f"  FUNIL_ELO2 VAs_na_imagem={n_img} legiveis={n_leg} com_2o_salto_na_imagem={n_2h}")
        for k, v, why in det[:6]:
            print(f"    bc+0x{k:X}=0x{v:X} -> {why}")
        if K is None:
            print("  ELO2 SEM_LINK (funil publicado acima)")
            continue
        pr, ty = protect(M)
        print(f"  ELO2 [bc+0x{K:X}]=0x{M:X} rva=0x{M-mlo:X} protect=0x{pr:X} type=0x{ty:X}")
        pr2, ty2 = protect(M2)
        print(f"  ELO3 [0x{M:X}]=0x{M2:X} rva=0x{M2-mlo:X} protect=0x{pr2:X} type=0x{ty2:X}")
        print(f"  CONTEUDO elo3 (0x{M2:X}):")
        hexdump(M2, 0x50)
        # ELO4+: seguir ponteiros
        cur = M2
        for hop in range(4, 8):
            nxt = q(cur)
            if not (LO < nxt < HI):
                print(f"  ELO{hop} [0x{cur:X}]=0x{nxt:X} nao e' ponteiro plausivel -> fim da cadeia")
                break
            prn, tyn = protect(nxt)
            print(f"  ELO{hop} [0x{cur:X}]=0x{nxt:X} protect=0x{prn:X} type=0x{tyn:X}")
            hexdump(nxt, 0x30)
            p = proto_at(nxt)
            print(f"  ELO{hop} teste_proto(0x{nxt:X}) -> {'NENHUM' if not p else [(hex(b), hex(k), sz, hex(c), sc) for b, k, sz, c, sc in p]}")
            if p:
                eleitos += 1
            cur = nxt
        # classe C: objetos de heap alcancados pela janela do bc
        print("  CLASSE C (bc+j -> obj -> [+0] imagem):")
        n_c = 0
        for j in range(0, 0x100, 8):
            p = struct.unpack_from("<Q", blobw, j)[0]
            if not (LO < p < HI) or (mlo <= p < mhi):
                continue
            sub = rd(p, 0x60)
            if not sub:
                continue
            v0 = struct.unpack_from("<Q", sub, 0)[0]
            if not (mlo <= v0 < mhi):
                continue
            n_c += 1
            pp = proto_at(p)
            if n_c <= 3:
                print(f"    bc+0x{j:02X} -> 0x{p:X} [+0]=0x{v0:X} proto={'(nenhum)' if not pp else f'{len(pp)} candidato(s)'}")
        print(f"  CLASSE C objetos={n_c}")
        # contraprova de outra classe: teste de Proto no Workspace
        pw = proto_at(ws)
        print(f"  CONTRA outra_classe(Workspace=0x{ws:X}) teste_proto -> {'NENHUM (esperado)' if not pw else pw}")
    # contraprova: bc+1
    for s in scripts:
        if s.get("name") not in alvos.split(","):
            continue
        fake = int(s["bc"], 16) + 1
        fb = rd(fake, 0x100)
        if not fb:
            print(f"BCP CONTRA bc+1 '{s['name']}' -> bc ilegivel (0 elos)")
            continue
        n = 0
        for k in range(0, 0x100, 8):
            v = struct.unpack_from("<Q", fb, k)[0]
            if not (mlo <= v < mhi):
                continue
            body = rd(v, 16)
            if body and mlo <= struct.unpack_from("<Q", body, 0)[0] < mhi:
                n += 1
        print(f"BCP CONTRA bc+1 '{s['name']}' -> elos={n} (esperado 0)")
    print(f"BCP CANDIDATOS_COM_PROTO={eleitos} leituras_ok={st['ok']} falhas={st['fail']} bytes_lidos={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
