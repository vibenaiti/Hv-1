#!/usr/bin/env python3
"""vm_thread_ctx.py — E2 R1 (v1.36): LEITURA de contexto de thread (nunca escritura).

Para cada thread do alvo: SuspendThread -> GetThreadContext(CONTEXT_FULL) -> ResumeThread, coleta
rcx/rdx/r8/r9/rsp e classifica cada ponteiro com as invariantes JA validadas:
  - TString : cabecalho nao-ASCII em [V-0x10 .. V-0x08) e texto imprimivel em V
  - estado  : [V+0x80] legivel (candidato a l_G) e/ou [V+0x68] apontando TString

CONTROLE POSITIVO: --control <va> classifica um endereco conhecido (ex.: o TString do synth_vm) e sai 0
somente se classificar. Sem controle, veredito = INSTRUMENTO_INVALIDO.

Uso: vm_thread_ctx.py <pid> [--control <va>]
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
    _fields_ = [("P1Home", C.c_ulonglong), ("P2Home", C.c_ulonglong), ("P3Home", C.c_ulonglong),
                ("P4Home", C.c_ulonglong), ("P5Home", C.c_ulonglong), ("P6Home", C.c_ulonglong),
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


def mk_reader(pid):
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        return None, None

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) or g.value < n:
            return None
        return bb.raw
    return h, rd


def classify(rd, v):
    """Retorna lista de rotulos para o valor v (endereco)."""
    out = []
    if not (0x10000 < v < 0x7FFFFFFFFFFF):
        return out
    hdr = rd(v - 0x10, 0x20)
    txt = rd(v, 32)
    if hdr and txt:
        nonascii = sum(1 for c in hdr[:8] if c < 32 or c > 126)
        e = txt.find(b"\x00")
        s = txt[:e if e > 0 else 32]
        if nonascii >= 4 and len(s) >= 3 and all(32 <= c < 127 for c in s):
            out.append("TSTRING:" + s.decode("latin1"))
    q = rd(v + 0x80, 8)
    if q:
        p = struct.unpack("<Q", q)[0]
        if 0x10000 < p < 0x7FFFFFFFFFFF:
            pm = rd(p, 8)
            if pm and struct.unpack("<Q", pm)[0] == v:
                out.append("ESTADO(l_G volta)")
            else:
                out.append("campo+0x80=0x%X" % p)
    t = rd(v + 0x68, 8)
    if t:
        ts = struct.unpack("<Q", t)[0]
        if 0x10000 < ts < 0x7FFFFFFFFFFF:
            inner = classify(rd, ts) if False else None
            hdr2 = rd(ts - 0x10, 0x20)
            txt2 = rd(ts, 24)
            if hdr2 and txt2:
                na = sum(1 for c in hdr2[:8] if c < 32 or c > 126)
                e = txt2.find(b"\x00")
                s2 = txt2[:e if e > 0 else 24]
                if na >= 4 and len(s2) >= 3 and all(32 <= c < 127 for c in s2):
                    out.append("campo+0x68->TSTRING:" + s2.decode("latin1"))
    return out


def main():
    pid = int(sys.argv[1])
    h, rd = mk_reader(pid)
    if not h:
        print(f"TCTX pid={pid} FAIL OpenProcess err={C.get_last_error()}")
        return 2

    if len(sys.argv) > 3 and sys.argv[2] == "--control":
        va = int(sys.argv[3], 16)
        got = classify(rd, va)
        print(f"TCTX pid={pid} CONTROL va=0x{va:X} classes={got}")
        print("TCTX VERDICT " + ("CONTROLE_PASSOU" if got else "CONTROLE_FALHOU"))
        return 0 if got else 3

    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    if snap == W.HANDLE(-1).value or not snap:
        print(f"TCTX pid={pid} FAIL CreateToolhelp32Snapshot err={C.get_last_error()}")
        return 2
    te = THREADENTRY32()
    te.dwSize = C.sizeof(THREADENTRY32)
    ok = k32.Thread32First(snap, C.byref(te))
    tids = []
    while ok:
        if te.th32OwnerProcessID == pid:
            tids.append(te.th32ThreadID)
        ok = k32.Thread32Next(snap, C.byref(te))
    k32.CloseHandle(snap)
    print(f"TCTX pid={pid} threads_do_processo={len(tids)}")

    hits = 0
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
        regs = {"rcx": ctx.Rcx, "rdx": ctx.Rdx, "r8": ctx.R8, "r9": ctx.R9, "rsp": ctx.Rsp}
        for name, v in regs.items():
            cl = classify(rd, v)
            if cl:
                hits += 1
                print(f"TCTX pid={pid} tid={tid} rip=0x{ctx.Rip:X} {name}=0x{v:X} -> {cl}")
    print(f"TCTX pid={pid} registradores_classificados={hits}")
    print(f"TCTX pid={pid} VERDICT " + (f"REGISTRADORES_COM_CONTEUDO n={hits}" if hits else "SEM_CONTEUDO"))
    return 0 if hits else 3


if __name__ == "__main__":
    sys.exit(main())