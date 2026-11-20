#!/usr/bin/env python3
"""d1_bc_scan.py — D1 v1.39: onde o objeto `bc` (ponteiro de bytecode do censo) guarda CODIGO.

Diferente do bc_anchor.py (v1.38), este probe NAO para no "campo no modulo": ele varre a janela
bc+0x0..bc+0x100, enumera TODO qword cuja VA caia na imagem do modulo, e VALIDA cada um por leitura
(readback de 32 B + dentro do modulo por mapa de VA: base <= VA < base+SizeOfImage). Nenhum VA constante:
o censo e' refeito a cada execucao e a base/SizeOfImage vem do PE do processo vivo.

Controle positivo: a propria cadeia elo1 [inst+OFF_SCR_BC_PTR] == bc (valor vindo do censo) e a leitura
do proprio modulo na base (bytes 'MZ').
Contraprova: --fake desloca bc em +1 -> tem de devolver 0 elos de codigo.

Uso: d1_bc_scan.py <pid> [nome1,nome2] [--fake]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PAGE = 4096
OFF_SCR_BC_PTR = 0x120                      # roblox/include/rbx_offsets.h (conferido: inst+0x120)
WIN_LO, WIN_HI = 0x7FF000000000, 0x7FFFFFFFFFFF
WINDOW = 0x100


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def census(pid):
    out = subprocess.run([HV2CTL, "scripts", "--pid", str(pid)],
                         capture_output=True, text=True, timeout=300).stdout
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("{") and '"scripts"' in line:
            return json.loads(line).get("scripts", [])
    return []


def main():
    pid = int(sys.argv[1])
    want = (sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("--")
            else "Boot.client,WeaponController").split(",")
    fake = "--fake" in sys.argv

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"D1 pid={pid} FAIL OpenProcess err={C.get_last_error()}")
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

    scripts = census(pid)
    if not scripts:
        print(f"D1 pid={pid} VERDICT SEM_CENSO (instrumento invalido)")
        return 3
    print(f"D1 pid={pid} censo={len(scripts)} alvos={want} fake={fake}")

    # base + SizeOfImage do PE vivo (nenhum VA constante: base vem do CLI)
    st = subprocess.run([HV2CTL, "status", str(pid)],
                        capture_output=True, text=True, timeout=120).stdout
    base = None
    for line in st.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    if not base:
        print("D1 VERDICT SEM_BASE")
        return 3
    pe = rd(base + 0x3C, 4)
    e_lfanew = struct.unpack("<I", pe)[0] if pe else 0
    soim = rd(base + e_lfanew + 0x50, 4)
    size_of_image = struct.unpack("<I", soim)[0] if soim else 0
    mzok = rd(base, 2) == b"MZ"
    print(f"D1 base=0x{base:X} SizeOfImage=0x{size_of_image:X} "
          f"modulo=[0x{base:X},0x{base+size_of_image:X}) MZ_no_base={mzok}")

    picked = [s for s in scripts if s.get("name") in want]
    if not picked:
        print("D1 VERDICT SEM_ALVO_NO_CENSO")
        return 3

    chains = 0
    for s in picked:
        inst = int(s["inst"], 16)
        bc = int(s["bc"], 16)
        bcr = bc + 1 if fake else bc
        blob = rd(bcr, WINDOW + 8)
        elo1 = (q(inst + OFF_SCR_BC_PTR) == bcr)
        print(f"D1 '{s['name']}' inst=0x{inst:X} bc=0x{bcr:X} "
              f"legivel={blob is not None} elo1_[inst+0x{OFF_SCR_BC_PTR:X}]==bc={elo1} "
              f"hdr_censo={s.get('hdr')}")
        if not blob:
            continue
        # elo2: qwords na janela cujo valor cai na janela de modulo E validam por leitura
        mod_hits = []
        for k in range(0, WINDOW, 8):
            v = struct.unpack_from("<Q", blob, k)[0]
            if WIN_LO <= v <= WIN_HI:
                body = rd(v, 32)
                in_img = base <= v < base + size_of_image
                nz = sum(1 for b in body if b) if body else -1
                mod_hits.append((k, v, body is not None, in_img, nz))
        print(f"   qwords_no_range_modulo={len(mod_hits)}")
        for k, v, ok, in_img, nz in mod_hits:
            tag = "IMAGEM" if in_img else "fora_da_imagem"
            print(f"     +0x{k:02X} = 0x{v:X} leitura_ok={ok} {tag} bytes_nz32={nz}")
        if elo1 and mod_hits:
            chains += 1
    print(f"D1 pid={pid} VERDICT " + (f"CADEIAS={chains}" if chains else "SEM_CADEIA")
          + (" (fake)" if fake else ""))
    return 0 if chains else 3


if __name__ == "__main__":
    sys.exit(main())
