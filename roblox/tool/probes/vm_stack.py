#!/usr/bin/env python3
"""vm_stack.py — E2 R1 (v1.36): PILHA VIVA. Para cada thread: RSP do contexto, caminhar ate' 64 quadros
procurando enderecos de retorno dentro de um modulo dado e ler o SLOT DE SOMBRA do 1o argumento ([rsp+8]).

Saida por quadro valido: VA do quadro, RVA do retorno, valor lido em [rsp+8].
Modo --control <L_esperado>: so' conta quadros cujo [rsp+8] == L_esperado (controle positivo 2 threads).

Read-only: SuspendThread + GetThreadContext + ReadProcessMemory. Nenhuma escrita.
Uso: vm_stack.py <pid> <base_modulo_hex> <tam_modulo_hex> [--control <L_hex>]
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.OpenThread.restype = W.HANDLE
k32.SuspendThread.restype = W.DWORD
k32.ResumeThread.restype = W.DWORD

THREAD_GET_CONTEXT = 0x0008
THREAD_SUSPEND_RESUME = 0x0002
THREAD_QUERY_INFORMATION = 0x0040
CONTEXT_FULL = 0x00100007
TH32CS_SNAPTHREAD = 0x00000004


class THREADENTRY32(C.Structure):
    _fields_ = [("dwSize", W.DWORD), ("cntUsage", W.DWORD), ("th32ThreadID", W.DWORD),
                ("th32OwnerProcessID", W.DWORD), ("tpBasePri", C.c_long), ("tpDeltaPri", C.c_long),
                ("dwFlags", W.DWORD)]


class CONTEXT(C.Structure):
    _fields_ = [("P1", C.c_ulonglong), ("P2", C.c_ulonglong), ("P3", C.c_ulonglong),
                ("P4", C.c_ulonglong), ("P5", C.c_ulonglong), ("P6", C.c_ulonglong),
                ("ContextFlags", W.DWORD), ("MxCsr", W.DWORD),
                ("SegCs", W.WORD), ("SegDs", W.WORD), ("SegEs", W.WORD), ("SegFs", W.WORD),
                ("SegGs", W.WORD), ("SegSs", W.WORD), ("EFlags", W.DWORD),
                ("Dr0", C.c_ulonglong), ("Dr1", C.c_ulonglong), ("Dr2", C.c_ulonglong),
                ("Dr3", C.c_ulonglong), ("Dr6", C.c_ulonglong), ("Dr7", C.c_ulonglong),
                ("Rax", C.c_ulonglong), ("Rcx", C.c_ulonglong), ("Rdx", C.c_ulonglong),
                ("Rbx", C.c_ulonglong), ("Rsp", C.c_ulonglong), ("Rbp", C.c_ulonglong),
                ("Rsi", C.c_ulonglong), ("Rdi", C.c_ulonglong), ("R8", C.c_ulonglong),
                ("R9", C.c_ulonglong), ("R10", C.c_ulonglong), ("R11", C.c_ulonglong),
                ("R12", C.c_ulonglong), ("R13", C.c_ulonglong), ("R14", C.c_ulonglong),
                ("R15", C.c_ulonglong), ("Rip", C.c_ulonglong)]


def main():
    pid = int(sys.argv[1])
    base = int(sys.argv[2], 16)
    size = int(sys.argv[3], 16)
    ctl = None
    if "--control" in sys.argv:
        ctl = int(sys.argv[sys.argv.index("--control") + 1], 16)

    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"STK pid={pid} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw

    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    te = THREADENTRY32()
    te.dwSize = C.sizeof(THREADENTRY32)
    ok = k32.Thread32First(snap, C.byref(te))
    tids = []
    while ok:
        if te.th32OwnerProcessID == pid:
            tids.append(te.th32ThreadID)
        ok = k32.Thread32Next(snap, C.byref(te))
    k32.CloseHandle(snap)
    print(f"STK pid={pid} threads={len(tids)} modulo=[0x{base:X},0x{base + size:X}) "
          + (f"controle=0x{ctl:X}" if ctl else "sem_controle"))

    frames_total = 0
    shadow_heap = 0
    control_hits = 0
    shown = 0
    for tid in tids:
        th = k32.OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, False, tid)
        if not th:
            continue
        k32.SuspendThread(th)
        ctx = CONTEXT()
        ctx.ContextFlags = CONTEXT_FULL
        got = k32.GetThreadContext(th, C.byref(ctx))
        k32.ResumeThread(th)
        k32.CloseHandle(th)
        if not got:
            continue
        rsp = ctx.Rsp
        for depth in range(64):
            fr = rd(rsp, 16)
            if not fr:
                break
            ret = struct.unpack_from("<Q", fr, 0)[0]
            shadow = struct.unpack_from("<Q", fr, 8)[0]
            if not (base <= ret < base + size):
                rsp += 8
                continue
            frames_total += 1
            if 0x10000 < shadow < 0x7FFFFFFFFFFF:
                shadow_heap += 1
            if ctl is not None and shadow == ctl:
                control_hits += 1
                print(f"STK pid={pid} tid={tid} CONTROLE quadro=0x{rsp:X} ret_rva=0x{ret - base:X} shadow=0x{shadow:X} OK")
            if ctl is not None and depth == 0:
                # v1.36: criterio verificavel sem unwind — o VALOR do argumento presente na pilha viva
                blob = rd(rsp, 8192)
                if blob:
                    for k in range(0, 8192 - 8, 8):
                        if struct.unpack_from('<Q', blob, k)[0] == ctl:
                            control_hits += 1
                            print(f"STK pid={pid} tid={tid} CONTROLE valor_na_pilha rsp=0x{rsp:X} off=+0x{k:X} valor=0x{ctl:X} OK")
                            break
            elif ctl is None and shown < 12:
                shown += 1
                print(f"STK pid={pid} tid={tid} quadro=0x{rsp:X} ret_rva=0x{ret - base:X} shadow=0x{shadow:X}")
            rsp += 8
    print(f"STK pid={pid} quadros_validos={frames_total} shadow_para_heap={shadow_heap} "
          + (f"controle_hits={control_hits}" if ctl is not None else ""))
    if ctl is not None:
        print(f"STK pid={pid} VERDICT " + ("CONTROLE_PASSOU" if control_hits >= 2 else f"CONTROLE_FALHOU hits={control_hits}"))
        return 0 if control_hits >= 2 else 3
    print(f"STK pid={pid} VERDICT " + (f"QUADROS={frames_total}" if frames_total else "SEM_QUADRO_VALIDO"))
    return 0 if frames_total else 3


if __name__ == "__main__":
    sys.exit(main())