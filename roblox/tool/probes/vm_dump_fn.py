#!/usr/bin/env python3
"""vm_dump_fn.py — E2 R3, 4a passada (v1.34 continuacao).

Despeja os primeiros N bytes da funcao candidata (RVA 0x25851A0) e extrai, por padrao de instrucao,
os OFFSETS lidos a partir de rcx. Isso da' o layout do estado POR USO (nao por suposicao):

  48 89 4C 24 xx   mov [rsp+xx], rcx      -> salva o 1o argumento (candidato a lua_State*)
  48 8B 41 xx      mov rax, [rcx+xx]      -> campo do estado
  8B 41 xx         mov eax, [rcx+xx]      -> campo de 32 bits (status?)
  48 8B 49 xx      mov rcx, [rcx+xx]      -> indirecao (l_G?)
  4C 8B 41 xx      mov r8,  [rcx+xx]

Saida com pid em cada linha; exit 0 se achou ao menos um acesso a [rcx+xx].
"""
import ctypes as C
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
BASE = 0x7FF7C6BC0000
PID = int(sys.argv[1]) if len(sys.argv) > 1 else 27568
RVA = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x25851A0
N = 96


def main():
    h = k32.OpenProcess(0x0410, False, PID)
    if not h:
        print(f"VM_FN pid={PID} FAIL OpenProcess err={C.get_last_error()}")
        return 2
    va = BASE + RVA
    buf = C.create_string_buffer(N)
    got = C.c_size_t(0)
    if not k32.ReadProcessMemory(h, C.c_void_p(va), buf, N, C.byref(got)) or got.value < N:
        print(f"VM_FN pid={PID} FAIL leitura va=0x{va:X} err={C.get_last_error()} (pagina ilegivel)")
        return 3
    b = buf.raw
    print(f"VM_FN pid={PID} va=0x{va:X} rva=0x{RVA:X} bytes={N}")
    print(f"VM_FN pid={PID} hex={b.hex()}")

    offsets = {}
    saves_rcx = None
    for i in range(len(b) - 4):
        # mov [rsp+d8], rcx  (48 89 4C 24 dd)
        if b[i] == 0x48 and b[i + 1] == 0x89 and b[i + 2] == 0x4C and b[i + 3] == 0x24:
            saves_rcx = b[i + 4]
            print(f"VM_FN pid={PID} SALVA_RCX rsp+0x{saves_rcx:X} (off 0x{i:X})")
        # mov r64, [rcx+d8]  (48 8B 41 dd / 48 8B 49 dd / 4C 8B 41 dd)
        if b[i] in (0x48, 0x4C) and b[i + 1] == 0x8B and b[i + 2] in (0x41, 0x49, 0x51, 0x59):
            d = b[i + 3]
            offsets.setdefault(d, []).append(("qword", i))
        # mov r32, [rcx+d8]  (8B 41 dd)
        if b[i] == 0x8B and b[i + 1] in (0x41, 0x49, 0x51, 0x59):
            d = b[i + 2]
            offsets.setdefault(d, []).append(("dword", i))
        # cmp/ test com deslocamento (83 79 dd xx = cmp dword [rcx+dd], imm8)
        if b[i] == 0x83 and b[i + 1] in (0x79, 0x78, 0x7B):
            d = b[i + 2]
            offsets.setdefault(d, []).append(("cmp8", i))

    if saves_rcx is not None:
        print(f"VM_FN pid={PID} VERDICT_ARGS rcx_salvo_em=0x{saves_rcx:X} (1o argumento e' ponteiro de estado)")
    for d in sorted(offsets):
        kinds = ",".join(sorted({k for k, _ in offsets[d]}))
        print(f"VM_FN pid={PID} OFFSET rcx+0x{d:X} usos={len(offsets[d])} tipos={kinds}")
    print(f"VM_FN pid={PID} RESUMO offsets_distintos={len(offsets)} salvou_rcx={int(saves_rcx is not None)}")
    print(f"VM_FN pid={PID} VERDICT {'LAYOUT_POR_USO' if offsets else 'SEM_ACESSO_A_RCX'} offsets={sorted(hex(d) for d in offsets)}")
    return 0 if offsets else 3


if __name__ == "__main__":
    sys.exit(main())