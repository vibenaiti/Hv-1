"""page_probe.py - v1.24: mostra a protecao real de uma pagina no alvo e testa escrita sem alterar nada.

Responde: a pagina do hook e' NOACCESS? (o old=0x1 do NtProtectVirtualMemory pode ser mentira/efeito
de outro erro) e o ALVO do jmp (codigo do protetor) e' gravavel?

Uso: page_probe.py <pid> <va-hex> [<va-hex> ...]
"""
import ctypes as C
import sys
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
nt = C.WinDLL("ntdll")


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD),
                ("RegionSize", C.c_size_t), ("State", W.DWORD), ("Protect", W.DWORD),
                ("Type", W.DWORD), ("__b", W.DWORD)]


k32.VirtualQueryEx.argtypes = [W.HANDLE, C.c_void_p, C.POINTER(MBI), C.c_size_t]
k32.VirtualQueryEx.restype = C.c_size_t
k32.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
k32.OpenProcess.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.ReadProcessMemory.restype = W.BOOL
k32.WriteProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.WriteProcessMemory.restype = W.BOOL
nt.NtProtectVirtualMemory.argtypes = [W.HANDLE, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t),
                                      W.ULONG, C.POINTER(W.ULONG)]
nt.NtProtectVirtualMemory.restype = C.c_long

ST = {0x1000: "COMMIT", 0x2000: "RESERVE", 0x10000: "FREE"}
TY = {0x20000: "PRIVATE", 0x40000: "MAPPED", 0x1000000: "IMAGE"}
PR = {0x01: "NOACCESS", 0x02: "R", 0x04: "RW", 0x08: "WC", 0x10: "X", 0x20: "XR",
      0x40: "XRW", 0x80: "XWC", 0x100: "GUARD", 0x200: "NOCACHE"}


def fmt(v):
    out = []
    for bit, name in ((0x100, "GUARD"), (0x40, "RWX"), (0x80, "XWC"), (0x20, "XR"), (0x10, "X"),
                      (0x04, "RW"), (0x02, "R"), (0x01, "NOACCESS"), (0x08, "WC")):
        if v & bit:
            out.append(name)
            break
    return "+".join(out) if out else hex(v)


def main():
    if len(sys.argv) < 3:
        print("uso: page_probe.py <pid> <va> [va...]")
        return 2
    pid = int(sys.argv[1], 0)
    h = k32.OpenProcess(0x0008 | 0x0010 | 0x0020 | 0x0400, False, pid)  # OPERATION|VM_READ|VM_WRITE|QUERY
    if not h:
        print("OpenProcess err=%d" % C.get_last_error())
        return 2
    for a in sys.argv[2:]:
        va = int(a, 0)
        m = MBI()
        r = k32.VirtualQueryEx(h, C.c_void_p(va), C.byref(m), C.sizeof(m))
        if not r:
            print("VA 0x%X: VirtualQueryEx falhou err=%d" % (va, C.get_last_error()))
            continue
        print("VA 0x%X -> base=0x%X size=0x%X state=%s type=%s protect=%s (0x%X) alloc_prot=0x%X" % (
            va, m.BaseAddress, m.RegionSize, ST.get(m.State, hex(m.State)),
            TY.get(m.Type, hex(m.Type)), fmt(m.Protect), m.Protect, m.AllocationProtect))
        # teste 1: escrita do MESMO byte (nao altera nada)
        buf = (C.c_ubyte * 1)()
        got = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), C.byref(buf), 1, C.byref(got)):
            same = bytes(buf)
            wok = k32.WriteProcessMemory(h, C.c_void_p(va), same, 1, C.byref(got))
            print("   write_mesmo_byte ok=%d err=%d" % (1 if wok else 0, 0 if wok else C.get_last_error()))
        else:
            print("   leitura falhou err=%d" % C.get_last_error())
        # teste 2: pedir RWX (sem escrever): mostra o NTSTATUS e a protecao antiga REPORTADA
        pv = C.c_void_p(va & ~0xFFF)
        sz = C.c_size_t(0x1000)
        old = W.ULONG(0)
        st = nt.NtProtectVirtualMemory(h, C.byref(pv), C.byref(sz), 0x40, C.byref(old))
        print("   NtProtectVirtualMemory(RWX) nts=0x%08X old_reportado=0x%X" % (st & 0xFFFFFFFF, old.value))
        if st >= 0:
            old2 = W.ULONG(0)
            nt.NtProtectVirtualMemory(h, C.byref(pv), C.byref(sz), old.value or 0x02, C.byref(old2))
            print("   (restaurado para 0x%X)" % (old.value or 0x02))
    k32.CloseHandle(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())