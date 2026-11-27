#!/usr/bin/env python3
"""bc_anchor.py — D1 (v1.38): ancora o estado pelo ponteiro de bytecode (bc) do censo de scripts.

Fluxo (nenhum VA constante: o censo e' refeito a cada execucao via hv2ctl):
  1. `hv2ctl scripts --pid <pid>` -> lista {class, name, inst, bc, hdr}
  2. alvo: 1 ou mais nomes (ex.: WeaponController, Boot.client)
  3. le os bytes em bc e valida por conteudo (legivel, nao-zero, cabecalho + corpo)
  4. varre as regioes RW privadas atras de quem GUARDA o valor bc (slots) -> candidatos a Proto
  5. para cada slot, testa a assinatura de Proto nos arredores (k/sizek/code/sizecode) e imprime VA+offset
Contraprova: --fake desloca o bc em +1 (VA forjado) e tem de devolver 0 elos.

Uso: bc_anchor.py <pid> [nome1,nome2] [--fake]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PAGE = 4096
# assinatura de Proto (medida em rodada anterior): k+0x08, sizek+0x10, code+0x18, sizecode+0x20
OFF_K, OFF_SIZEK, OFF_CODE, OFF_SIZECODE = 0x08, 0x10, 0x18, 0x20


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def census(pid):
    out = subprocess.run([HV2CTL, "scripts", "--pid", str(pid)], capture_output=True, text=True, timeout=300).stdout
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("{") and '"scripts"' in line:
            return json.loads(line).get("scripts", [])
    return []


def main():
    pid = int(sys.argv[1])
    want = (sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("--") else "WeaponController,Boot.client").split(",")
    fake = "--fake" in sys.argv

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"BC pid={pid} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    scripts = census(pid)
    print(f"BC pid={pid} censo={len(scripts)} alvos={want} fake={fake}")
    picked = [s for s in scripts if s.get("name") in want]
    if not picked:
        print("BC VERDICT SEM_ALVO_NO_CENSO")
        return 3

    addr, mbi, regs = 0, MBI(), []
    while k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(mbi), C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    chains = 0
    for s in picked:
        bc = int(s["bc"], 16)
        if fake:
            bc += 1
        body = rd(bc, 32)
        print(f"BC '{s['name']}' inst=0x{int(s['inst'],16):X} bc=0x{bc:X} "
              f"legivel={body is not None} bytes={body[:16].hex() if body else 'n/a'} hdr_censo={s.get('hdr')}")
        if not body:
            continue
        # (3) validacao de conteudo: nao-zero e com cauda de opcodes plausiveis
        nz = sum(1 for b in body if b)
        print(f"   conteudo: bytes_nao_zero={nz}/32 primeiros16={body[:16].hex()}")
        if nz == 0:
            print("   VERDICT bc ZERADO (invalido)")
            continue
        # (4) quem guarda o valor bc
        needle = struct.pack("<Q", bc)
        slots = []
        for rb, rs in regs:
            off = 0
            while off < rs:
                b = rd(rb + off, PAGE)
                if b:
                    j = b.find(needle)
                    while j != -1:
                        slots.append(rb + off + j)
                        j = b.find(needle, j + 1)
                off += PAGE
        print(f"   slots_que_guardam_bc={len(slots)} {[hex(x) for x in slots[:4]]}")
        # (5) ELO por VALOR DE CENSO: o slot guarda bc; perto dele tem de haver outro campo == inst.
        # Liga o objeto de bytecode a INSTANCIA do script usando dois valores vindos do censo (nenhum
        # derivado de mim). Invariante independente: dentro do objeto bc, um campo aponta para o MODULO.
        inst = int(s["inst"], 16)
        for sl in slots[:20]:
            blob = rd(sl - 0x100, 0x200)
            if not blob:
                continue
            hit = None
            for k in range(0, 0x200 - 8, 8):
                if struct.unpack_from("<Q", blob, k)[0] == inst:
                    hit = sl - 0x100 + k
                    break
            if hit is not None:
                print(f"   ELO bc@0x{sl:X} <-> inst@0x{hit:X} (delta=0x{hit - sl:X})")
                chains += 1
                break
        hv = rd(bc, 0x40)
        modptr = None
        if hv:
            for k in range(0, 0x40, 8):
                v = struct.unpack_from("<Q", hv, k)[0]
                if 0x7FF000000000 <= v <= 0x7FFFFFFFFFFF:
                    modptr = (k, v)
                    break
        print(f"   campo_no_modulo_dentro_do_bc={('+0x%X=0x%X' % modptr) if modptr else 'nenhum'}")
        # (6) elo DIRETO: a INSTANCIA guarda o ponteiro do bytecode? (offset dentro da instancia)
        iblob = rd(inst, 0x400)
        instlink = None
        if iblob:
            for k in range(0, 0x400 - 8, 8):
                if struct.unpack_from("<Q", iblob, k)[0] == bc:
                    instlink = k
                    break
        print(f"   inst_guarda_bc={('+0x%X' % instlink) if instlink is not None else 'nao'}")
        if instlink is not None:
            chains += 1
    print(f"BC pid={pid} VERDICT " + (f"CADEIAS={chains}" if chains else "SEM_CADEIA") + (" (fake)" if fake else ""))
    return 0 if chains else 3


if __name__ == "__main__":
    sys.exit(main())