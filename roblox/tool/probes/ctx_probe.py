"""ctx_probe.py - v1.23: leitura INDEPENDENTE de CONTEXT por ctypes (sem C++, sem stub).

Serve para cruzar com o injetor: se o C++ e o ctypes discordarem, o instrumento C++ esta errado.
Uso:  ctx_probe.py <pid> [--set-same] [--tid N]

Imprime, por thread: tid, NTSTATUS do get, Rip, Rsp, SegCs, EFlags.
Com --set-same: escreve de volta o MESMO Rip (no-op de execucao) e re-le (mede sanitizacao de escrita).
"""
import ctypes as C
import sys

ntdll = C.WinDLL("ntdll")
kernel32 = C.WinDLL("kernel32")

THREAD_SUSPEND_RESUME = 0x0002
THREAD_GET_CONTEXT = 0x0008
THREAD_SET_CONTEXT = 0x0010
THREAD_QUERY_INFORMATION = 0x0040
TH32CS_SNAPTHREAD = 0x00000004
CONTEXT_AMD64 = 0x00100000
CONTEXT_CONTROL = CONTEXT_AMD64 | 0x1
CONTEXT_INTEGER = CONTEXT_AMD64 | 0x2
CONTEXT_SEGMENTS = CONTEXT_AMD64 | 0x4
CONTEXT_FLOATING_POINT = CONTEXT_AMD64 | 0x8
CONTEXT_DEBUG_REGISTERS = CONTEXT_AMD64 | 0x10
CONTEXT_ALL = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_SEGMENTS | CONTEXT_FLOATING_POINT | CONTEXT_DEBUG_REGISTERS


class M128A(C.Structure):
    _fields_ = [("Low", C.c_ulonglong), ("High", C.c_longlong)]


class CONTEXT(C.Structure):
    # layout x64 (winnt.h) — Rip em 0xF8, Rsp em 0x98, SegCs 0x38, SegSs 0x3A, EFlags 0x44
    _fields_ = [
        ("P1Home", C.c_ulonglong), ("P2Home", C.c_ulonglong), ("P3Home", C.c_ulonglong),
        ("P4Home", C.c_ulonglong), ("P5Home", C.c_ulonglong), ("P6Home", C.c_ulonglong),
        ("ContextFlags", C.c_ulong), ("MxCsr", C.c_ulong),
        ("SegCs", C.c_ushort), ("SegDs", C.c_ushort), ("SegEs", C.c_ushort), ("SegFs", C.c_ushort),
        ("SegGs", C.c_ushort), ("SegSs", C.c_ushort), ("EFlags", C.c_ulong),
        ("Dr0", C.c_ulonglong), ("Dr1", C.c_ulonglong), ("Dr2", C.c_ulonglong), ("Dr3", C.c_ulonglong),
        ("Dr6", C.c_ulonglong), ("Dr7", C.c_ulonglong),
        ("Rax", C.c_ulonglong), ("Rcx", C.c_ulonglong), ("Rdx", C.c_ulonglong), ("Rbx", C.c_ulonglong),
        ("Rsp", C.c_ulonglong), ("Rbp", C.c_ulonglong), ("Rsi", C.c_ulonglong), ("Rdi", C.c_ulonglong),
        ("R8", C.c_ulonglong), ("R9", C.c_ulonglong), ("R10", C.c_ulonglong), ("R11", C.c_ulonglong),
        ("R12", C.c_ulonglong), ("R13", C.c_ulonglong), ("R14", C.c_ulonglong), ("R15", C.c_ulonglong),
        ("Rip", C.c_ulonglong),
        ("FltSave", C.c_byte * 512),
        ("VectorRegister", M128A * 26),
        ("VectorControl", C.c_ulonglong),
        ("DebugControl", C.c_ulonglong),
        ("LastBranchToRip", C.c_ulonglong), ("LastBranchFromRip", C.c_ulonglong),
        ("LastExceptionToRip", C.c_ulonglong), ("LastExceptionFromRip", C.c_ulonglong),
    ]


class THREADENTRY32(C.Structure):
    _fields_ = [("dwSize", C.c_ulong), ("cntUsage", C.c_ulong), ("th32ThreadID", C.c_ulong),
                ("th32OwnerProcessID", C.c_ulong), ("tpBasePri", C.c_long), ("tpDeltaPri", C.c_long),
                ("dwFlags", C.c_ulong)]


ntdll.NtGetContextThread.restype = C.c_long
ntdll.NtSetContextThread.restype = C.c_long
ntdll.NtSuspendThread.restype = C.c_long
ntdll.NtResumeThread.restype = C.c_long


def tids_of(pid):
    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    te = THREADENTRY32()
    te.dwSize = C.sizeof(THREADENTRY32)
    out = []
    ok = kernel32.Thread32First(snap, C.byref(te))
    while ok:
        if te.th32OwnerProcessID == pid:
            out.append(te.th32ThreadID)
        ok = kernel32.Thread32Next(snap, C.byref(te))
    kernel32.CloseHandle(snap)
    return out


def main():
    if len(sys.argv) < 2:
        print("uso: ctx_probe.py <pid> [--set-same] [--tid N]")
        return 2
    pid = int(sys.argv[1], 0)
    do_set = "--set-same" in sys.argv
    only = None
    if "--tid" in sys.argv:
        only = int(sys.argv[sys.argv.index("--tid") + 1], 0)
    rip_set = None
    keep = "--keep" in sys.argv
    if "--rip-set" in sys.argv:
        rip_set = int(sys.argv[sys.argv.index("--rip-set") + 1], 0)
    tids = tids_of(pid)
    print("pid=%d threads=%d sizeof(CONTEXT)=%d" % (pid, len(tids), C.sizeof(CONTEXT)))
    for t in tids:
        if only and t != only:
            continue
        h = kernel32.OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                                THREAD_QUERY_INFORMATION, False, t)
        if not h:
            print("  tid=%d OpenThread FAIL err=%d" % (t, C.get_last_error()))
            continue
        prev = C.c_ulong(0)
        if ntdll.NtSuspendThread(h, C.byref(prev)) < 0:
            print("  tid=%d suspend FAIL" % t)
            kernel32.CloseHandle(h)
            continue
        ctx = CONTEXT()
        C.memset(C.byref(ctx), 0, C.sizeof(ctx))
        ctx.ContextFlags = CONTEXT_ALL
        st = ntdll.NtGetContextThread(h, C.byref(ctx))
        print("  tid=%d nts=0x%08X rip=0x%016X rsp=0x%016X cs=0x%04X ss=0x%04X eflags=0x%08X"
              % (t, st & 0xFFFFFFFF, ctx.Rip, ctx.Rsp, ctx.SegCs, ctx.SegSs, ctx.EFlags))
        if do_set:
            ctx.ContextFlags = CONTEXT_ALL
            s2 = ntdll.NtSetContextThread(h, C.byref(ctx))
            after = CONTEXT()
            C.memset(C.byref(after), 0, C.sizeof(after))
            after.ContextFlags = CONTEXT_ALL
            g2 = ntdll.NtGetContextThread(h, C.byref(after))
            print("    SET_SAME nts=0x%08X readback=0x%016X get=0x%08X match=%d"
                  % (s2 & 0xFFFFFFFF, after.Rip, g2 & 0xFFFFFFFF, 1 if after.Rip == ctx.Rip else 0))
        if rip_set is not None:
            orig = CONTEXT()
            C.memmove(C.byref(orig), C.byref(ctx), C.sizeof(CONTEXT))
            mod = CONTEXT()
            C.memmove(C.byref(mod), C.byref(orig), C.sizeof(CONTEXT))
            mod.ContextFlags = CONTEXT_ALL
            mod.Rip = rip_set
            s3 = ntdll.NtSetContextThread(h, C.byref(mod))
            after = CONTEXT()
            C.memset(C.byref(after), 0, C.sizeof(after))
            after.ContextFlags = CONTEXT_ALL
            g3 = ntdll.NtGetContextThread(h, C.byref(after))
            print("    SET_FULL_RIP nts=0x%08X quer=0x%016X readback=0x%016X get=0x%08X match=%d cs=0x%04X"
                  % (s3 & 0xFFFFFFFF, rip_set, after.Rip, g3 & 0xFFFFFFFF,
                     1 if after.Rip == rip_set else 0, after.SegCs))
            # restaura ANTES de retomar (a thread nunca executa o endereco injetado)
            if keep:
                print("    RESTORE pulado (--keep): rip fica em 0x%016X" % after.Rip)
            else:
                orig.ContextFlags = CONTEXT_ALL
                s4 = ntdll.NtSetContextThread(h, C.byref(orig))
                back = CONTEXT()
                C.memset(C.byref(back), 0, C.sizeof(back))
                back.ContextFlags = CONTEXT_ALL
                ntdll.NtGetContextThread(h, C.byref(back))
                print("    RESTORE nts=0x%08X readback=0x%016X match=%d"
                      % (s4 & 0xFFFFFFFF, back.Rip, 1 if back.Rip == orig.Rip else 0))
        p2 = C.c_ulong(0)
        ntdll.NtResumeThread(h, C.byref(p2))
        kernel32.CloseHandle(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())