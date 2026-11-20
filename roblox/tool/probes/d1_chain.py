#!/usr/bin/env python3
"""d1_chain.py — D1 v1.39: cadeias script -> codigo pelo objeto `bc`, com 3 invariantes por cadeia.

LEITURA PURA (OpenProcess + ReadProcessMemory + VirtualQueryEx). Nenhum VA constante: censo via
`hv2ctl scripts`, base/SizeOfImage do PE vivo, e o proprio modulo medido por VirtualQueryEx.

Cadeia (3 invariantes, com VA+offset de cada elo):
  I1  [inst+0x120] == bc                                   (valores do censo, fora da minha deducao)
  I2  [bc+K] = M, M na imagem do modulo E legivel por RPM   (K descoberto por varredura 0..0x400)
  I3  [M] = M2, M2 tambem na imagem do modulo               (2o salto, validado por leitura)

Classes de busca declaradas: A (VA direto em bc+0..0x100), B (RVA u32 em bc+0..0x100),
C (1 nivel de indirecao por ponteiro de heap em bc+0..0x100), D (VA direto em bc+0..0x400).
A classe que fecha e' a que produz K para a cadeia; classes que falharam ficam registradas.

Controle positivo do instrumento: a varredura do MESMO scanner na janela da INSTANCIA (inst+0..0x400)
tem de achar >=1 VA na imagem (prova que o scanner acha VA de modulo em objeto de heap).
Contraprova: --fake desloca bc em +1 -> tem de dar 0 elos.

Uso: d1_chain.py <pid> [--fake] [--alvos Boot.client,WeaponController]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
WIN_LO, WIN_HI = 0x7FF000000000, 0x7FFFFFFFFFFF
EXEC_PROTECT = (0x10, 0x20, 0x40, 0x80)          # PAGE_EXECUTE*, valores distintos
OFF_SCR_BC_PTR = 0x120


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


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
    alvos = "Boot.client,WeaponController"
    if "--alvos" in sys.argv:
        alvos = sys.argv[sys.argv.index("--alvos") + 1]
    want = alvos.split(",")

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"D1C pid={pid} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    stats = {"rd_ok": 0, "rd_fail": 0, "bytes": 0}

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        ok = k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) and g.value >= n
        if ok:
            stats["rd_ok"] += 1
            stats["bytes"] += n
        else:
            stats["rd_fail"] += 1
        return bb.raw if ok else None

    def mbi(va):
        m = MBI()
        return m if k32.VirtualQueryEx(h, C.c_void_p(va), C.byref(m), C.sizeof(m)) else None

    st = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in st.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    if not base:
        print("D1C VERDICT SEM_BASE (instrumento invalido)")
        return 3
    pe = rd(base + 0x3C, 4)
    e_lfanew = struct.unpack("<I", pe)[0] if pe else 0
    soim = rd(base + e_lfanew + 0x50, 4)
    size = struct.unpack("<I", soim)[0] if soim else 0
    lo, hi = base, base + size
    print(f"D1C pid={pid} base=0x{lo:X} SizeOfImage=0x{size:X} fake={fake} alvos={want} MZ={rd(base,2)==b'MZ'}")

    scripts = census(pid)
    if len(scripts) != 14:
        print(f"D1C VERDICT CENSO_ANOMALO count={len(scripts)} (esperado 14; instrumento invalido)")
        return 3

    def in_img(v):
        return lo <= v < hi

    picked = [s for s in scripts if s.get("name") in want]
    if len(picked) != len(want):
        print(f"D1C VERDICT SEM_ALVO_NO_CENSO picked={[s['name'] for s in picked]}")
        return 3

    cadeias = 0
    for s in picked:
        inst = int(s["inst"], 16)
        bcreal = int(s["bc"], 16)
        bc = bcreal + 1 if fake else bcreal
        v1 = rd(inst + OFF_SCR_BC_PTR, 8)
        I1 = bool(v1) and struct.unpack("<Q", v1)[0] == bc
        print(f"D1C '{s['name']}' inst=0x{inst:X} bc=0x{bc:X} hdr_censo={s.get('hdr')}")
        print(f"    I1 [inst+0x{OFF_SCR_BC_PTR:X}]=0x{struct.unpack('<Q', v1)[0]:X} == bc -> {I1}")

        # classes de busca (contagem de candidatos por classe)
        blobw = rd(bc, 0x408)
        if not blobw:
            print("    bc ILEGIVEL -> cadeia descartada")
            continue
        A = [k for k in range(0, 0x100, 8) if in_img(struct.unpack_from("<Q", blobw, k)[0])]
        B = [k for k in range(0, 0x100, 4)
             if in_img(base + struct.unpack_from("<I", blobw, k)[0])
             and base + struct.unpack_from("<I", blobw, k)[0] >= lo + 0x1000]
        Ccl = []
        for k in range(0, 0x100, 8):
            p = struct.unpack_from("<Q", blobw, k)[0]
            if not (0x10000 < p < WIN_HI) or in_img(p):
                continue
            sub = rd(p, 0x80)
            if not sub:
                continue
            for m in range(0, 0x80, 8):
                v = struct.unpack_from("<Q", sub, m)[0]
                if in_img(v):
                    Ccl.append((k, p, m, v))
        D = [k for k in range(0, 0x400, 8) if in_img(struct.unpack_from("<Q", blobw, k)[0])]
        print(f"    classes: A={len(A)}{['%#x'%k for k in A[:4]]} B={len(B)}{['%#x'%k for k in B[:4]]} "
              f"C={len(Ccl)} D={len(D)}{['%#x'%k for k in D[:4]]}")

        # I2/I3: K = menor offset em 0..0x400 com M na imagem, M legivel por RPM, e [M] na imagem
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
        I2 = I3 = False
        if K is not None:
            I2 = True
            I3 = True
            mm = mbi(M)
            print(f"    I2 [bc+0x{K:X}] = 0x{M:X} in_img=True legivel=True rva=0x{M-lo:X} "
                  f"protect=0x{(mm.Protect if mm else 0):X}")
            print(f"    I3 [0x{M:X}] = 0x{M2:X} in_img=True rva=0x{M2-lo:X}")
        else:
            print("    I2/I3 nenhum K em 0..0x400 com M na imagem, legivel e com 2o salto na imagem")

        # controle positivo do instrumento: mesma varredura na janela da INSTANCIA
        ib = rd(inst, 0x400)
        PC = [k for k in range(0, 0x400, 8) if ib and in_img(struct.unpack_from("<Q", ib, k)[0])]
        print(f"    CONTROLE_POSITIVO janela_inst 0..0x400 -> VAs_na_imagem={len(PC)}"
              f"{['%#x'%k for k in PC[:4]]}")

        inv = sum([I1, I2, I3])
        print(f"    INVARIANTES = {inv}/3  (I1={I1} I2={I2} I3={I3})")
        if inv >= 3:
            cadeias += 1

    print(f"D1C pid={pid} VERDICT " + (f"CADEIAS_3x3={cadeias}/{len(picked)}" if cadeias else "SEM_CADEIA")
          + (" (fake)" if fake else ""))
    print(f"D1C leituras_ok={stats['rd_ok']} falhas={stats['rd_fail']} bytes_lidos={stats['bytes']}")
    return 0 if cadeias == len(picked) else 3


if __name__ == "__main__":
    sys.exit(main())
