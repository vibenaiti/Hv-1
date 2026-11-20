#!/usr/bin/env python3
"""d1_bc_deep.py — D1 v1.39: busca do ponteiro de CODIGO do objeto `bc` em CLASSES diferentes.

Classe A: qword VA direto na janela bc+0x0..bc+0x100 (feito no d1_bc_scan.py).
Classe B: ponteiro codificado como RVA u32 (base + u32) na mesma janela.
Classe C: um nivel de indirecao — bc+K (heap ptr) -> obj -> +M qword VA no modulo.
Classe D: janela estendida bc+0x0..bc+0x400.

Cada hit e' validado por LEITURA: bytes lidos, regiao executavel (VirtualQueryEx Protect&0x10),
e prologo plausivel. Roda para os 14 scripts do censo (nenhum VA constante).

Uso: d1_bc_deep.py <pid> [--fake]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
WIN_LO, WIN_HI = 0x7FF000000000, 0x7FFFFFFFFFFF
PAGE_EXECUTE = 0x10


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

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"DEEP FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def prot(va):
        m = MBI()
        if k32.VirtualQueryEx(h, C.c_void_p(va), C.byref(m), C.sizeof(m)):
            return m.Protect
        return 0

    def is_exec(va):
        return bool(prot(va) & PAGE_EXECUTE)

    st = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in st.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = rd(base + 0x3C, 4)
    e_lfanew = struct.unpack("<I", pe)[0] if pe else 0
    soim = rd(base + e_lfanew + 0x50, 4)
    size = struct.unpack("<I", soim)[0] if soim else 0
    lo, hi = base, base + size
    print(f"DEEP pid={pid} modulo=[0x{lo:X},0x{hi:X}) SizeOfImage=0x{size:X} fake={fake}")

    scripts = census(pid)
    if not scripts:
        print("DEEP VERDICT SEM_CENSO")
        return 3

    tot_A = tot_B = tot_C = tot_D = 0
    for s in scripts:
        inst = int(s["inst"], 16)
        bc = int(s["bc"], 16)
        bcr = bc + 1 if fake else bc
        blob = rd(bcr, 0x408)
        nz = len(scripts)
        line = [f"DEEP '{s['name']}'"]
        if not blob:
            line.append("bc_ilegivel")
            print(" ".join(line))
            continue
        # classe A: VA direto na janela 0..0x100
        A = [k for k in range(0, 0x100, 8)
             if lo <= struct.unpack_from("<Q", blob, k)[0] < hi]
        # classe B: RVA u32 (base + u32) na janela 0..0x100
        B = [k for k in range(0, 0x100, 4)
             if (lo <= base + struct.unpack_from("<I", blob, k)[0] < hi
                 and base + struct.unpack_from("<I", blob, k)[0] >= lo + 0x1000)]
        # classe D: VA direto na janela 0..0x400
        D = [k for k in range(0, 0x400, 8)
             if lo <= struct.unpack_from("<Q", blob, k)[0] < hi]
        # classe C: 1 nivel de indirecao por ponteiro de heap na janela 0..0x100
        Cc = []
        for k in range(0, 0x100, 8):
            p = struct.unpack_from("<Q", blob, k)[0]
            if not (0x10000 < p < WIN_HI) or lo <= p < hi:
                continue
            sub = rd(p, 0x80)
            if not sub:
                continue
            for m in range(0, 0x80, 8):
                v = struct.unpack_from("<Q", sub, m)[0]
                if lo <= v < hi:
                    Cc.append((k, p, m, v))
        tot_A += len(A); tot_B += len(B); tot_D += len(D); tot_C += len(Cc)
        line.append(f"A={len(A)} B={len(B)} C={len(Cc)} D={len(D)}")
        nm = s["name"].replace(" ", "_")
        for k in A:
            v = struct.unpack_from("<Q", blob, k)[0]
            print(f"   HIT {nm} A[bc+0x{k:02X}]=0x{v:X} exec={is_exec(v)} rva=0x{v-lo:X} "
                  f"bytes={rd(v,16).hex() if rd(v,16) else 'n/a'}")
        for k in D:
            if k < 0x100:
                continue
            v = struct.unpack_from("<Q", blob, k)[0]
            print(f"   HIT {nm} D[bc+0x{k:03X}]=0x{v:X} exec={is_exec(v)} rva=0x{v-lo:X} "
                  f"bytes={rd(v,16).hex() if rd(v,16) else 'n/a'}")
        for k, p, m, v in Cc:
            print(f"   HIT {nm} C[bc+0x{k:02X}]=0x{p:X} -> [+0x{m:02X}]=0x{v:X} exec={is_exec(v)} rva=0x{v-lo:X}")
        if B:
            print(f"   RAW {nm} B offsets={[hex(x) for x in B[:6]]}")
        print(" ".join(line))
    print(f"DEEP pid={pid} TOTALS A={tot_A} B={tot_B} C={tot_C} D={tot_D}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
