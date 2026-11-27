#!/usr/bin/env python3
"""vm_dump_fn2.py — E2 R3, 4a passada (rev): offsets do estado POR USO, com rastreio de alias.

A versao anterior so' reconhecia `[rcx+X]` e `mov [rsp+d], rcx`; na funcao real o compilador faz
`mov rsi, rcx` e depois `mov rax, [rsi+0x80]`. Aqui:
  1) rastreia quais registradores recebem rcx (48 8B /r com reg=rcx) e mantem o conjunto de aliases;
  2) coleta TODO acesso [alias + deslocamento] (8B/8D/89/83/FF/cmp), classificando leitura/escrita;
  3) mostra os deslocamentos ordenados com contagem — o layout medido, nao suposto.
Saida com pid; exit 0 se >=1 offset.
"""
import ctypes as C
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
BASE = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x7FF7C6BC0000   # v1.35 P5: base parametrizavel
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
RVA = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x2584460
N = int(sys.argv[3]) if len(sys.argv) > 3 else 512

# nomes dos registradores por (reg field) para REX 48/4C 8B
REGS = ["rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"]


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"VM_FN2 pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    va = BASE + RVA
    buf = C.create_string_buffer(N)
    got = C.c_size_t(0)
    if not k32.ReadProcessMemory(h, C.c_void_p(va), buf, N, C.byref(got)) or got.value < N:
        print(f"VM_FN2 pid={PID} FAIL leitura va=0x{va:X} err={C.get_last_error()}")
        return 3
    b = buf.raw
    print(f"VM_FN2 pid={PID} va=0x{va:X} rva=0x{RVA:X} bytes={N}")

    alias = {"rcx"}                      # registradores que carregam o estado
    hits = {}
    for i in range(len(b) - 4):
        # mov r64, rcx   (48 8B C1 / 48 8B F1 / 48 8B D9 ...): modrm mod=11, rm=001
        if b[i] == 0x48 and b[i + 1] == 0x8B and (b[i + 2] & 0xC7) == 0xC1:
            reg = (b[i + 2] >> 3) & 7
            if reg != 4:                 # rsp nao interessa
                alias.add(REGS[reg])
                print(f"VM_FN2 pid={PID} ALIAS {REGS[reg]}=rcx (off 0x{i:X})")
    print(f"VM_FN2 pid={PID} aliases={sorted(alias)}")

    for i in range(len(b) - 4):
        for rname in alias:
            rnum = REGS.index(rname)
            import struct as _st
            # disp32 (mod=10): RE X 8B/89 modrm=0x80|rm -> 4 bytes
            if b[i] in (0x48, 0x4C) and b[i+1] in (0x8B, 0x89) and (b[i+2] & 0xC7) == (0x80 | rnum):
                d32 = _st.unpack_from('<i', b, i+3)[0]
                if 0 <= d32 < 0x400:
                    hits.setdefault(d32, []).append('qword_read32' if b[i+1]==0x8B else 'qword_write32')
            # mov r64, [rX+d8]   (REX 48/4C + 8B + modrm mod=01/10, rm=rX)
            if b[i] in (0x48, 0x4C) and b[i + 1] == 0x8B and (b[i + 2] & 0xC7) == (0x40 | rnum):
                d = b[i + 3]
                hits.setdefault(d, []).append("qword_read")
            # mov [rX+d8], r64   (REX + 89 + modrm)
            if b[i] in (0x48, 0x4C) and b[i + 1] == 0x89 and (b[i + 2] & 0xC7) == (0x40 | rnum):
                d = b[i + 3]
                hits.setdefault(d, []).append("qword_write")
            # mov r32, [rX+d8]   (8B modrm)
            if b[i] == 0x8B and b[i + 1] in (0x41 + (rnum << 3), 0x49 + (rnum << 3)):
                hits.setdefault(b[i + 2], []).append("dword_read")
            # cmp dword [rX+d8], imm8 / mov qword [rX+d8], imm
            if b[i] == 0x83 and b[i + 1] == (0x78 + rnum):
                hits.setdefault(b[i + 2], []).append("cmp8")

    for d in sorted(hits):
        kinds = sorted(set(hits[d]))
        print(f"VM_FN2 pid={PID} OFFSET +0x{d:X} usos={len(hits[d])} tipos={','.join(kinds)}")
    print(f"VM_FN2 pid={PID} RESUMO offsets_distintos={len(hits)} aliases={len(alias)}")
    print(f"VM_FN2 pid={PID} VERDICT {'LAYOUT_POR_USO' if hits else 'SEM_ACESSO'} "
          f"offsets={sorted(hex(d) for d in hits)}")
    return 0 if hits else 3


if __name__ == "__main__":
    sys.exit(main())