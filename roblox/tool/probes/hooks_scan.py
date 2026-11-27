"""hooks_scan.py - v1.24: censo de hooks inline (E9 jmp rel32) em exports de um modulo do alvo.

Mostra o destino de cada jmp e agrupa: varios exports que apontam para o MESMO destino indicam
trampoline compartilhado (patchar esse destino quebra todos de uma vez -> medir antes).

Uso: hooks_scan.py <pid> <modulo> [export1 export2 ...]
"""
import ctypes as C
import sys
from collections import defaultdict
from ctypes import wintypes as W

k32 = C.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
k32.OpenProcess.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.ReadProcessMemory.restype = W.BOOL
k32.GetModuleHandleA.argtypes = [C.c_char_p]
k32.GetModuleHandleA.restype = C.c_void_p
k32.GetProcAddress.argtypes = [C.c_void_p, C.c_char_p]
k32.GetProcAddress.restype = C.c_void_p
k32.LoadLibraryA.argtypes = [C.c_char_p]
k32.LoadLibraryA.restype = C.c_void_p

DEFAULT = ["NtCreateSection", "NtCreateFile", "NtOpenFile", "NtMapViewOfSection", "NtProtectVirtualMemory",
           "NtWriteVirtualMemory", "NtReadVirtualMemory", "NtAllocateVirtualMemory", "NtQueryVirtualMemory",
           "NtCreateThreadEx", "NtQuerySystemInformation", "NtSetContextThread", "NtGetContextThread",
           "NtOpenProcess", "NtQueryInformationProcess", "NtCreateUserProcess", "LdrLoadDll"]


class MODULEENTRY32(C.Structure):
    _fields_ = [("dwSize", C.c_ulong), ("th32ModuleID", C.c_ulong), ("th32ProcessID", C.c_ulong),
                ("GlblcntUsage", C.c_ulong), ("ProccntUsage", C.c_ulong), ("modBaseAddr", C.c_void_p),
                ("modBaseSize", C.c_ulong), ("hModule", W.HMODULE), ("szModule", C.c_char * 256),
                ("szExePath", C.c_char * 260)]


def main():
    if len(sys.argv) < 3:
        print("uso: hooks_scan.py <pid> <modulo> [exports...]")
        return 2
    pid = int(sys.argv[1], 0)
    mod = sys.argv[2]
    names = sys.argv[3:] or DEFAULT
    h = k32.OpenProcess(0x0010 | 0x0400, False, pid)
    if not h:
        print("OpenProcess err=%d" % C.get_last_error())
        return 2
    snap = k32.CreateToolhelp32Snapshot(0x08, pid)
    me = MODULEENTRY32(); me.dwSize = C.sizeof(MODULEENTRY32)
    tbase = None
    ok = k32.Module32First(snap, C.byref(me))
    while ok:
        if me.szModule.decode(errors="ignore").lower() == mod.lower():
            tbase = me.modBaseAddr; break
        ok = k32.Module32Next(snap, C.byref(me))
    k32.CloseHandle(snap)
    if not tbase:
        print("modulo %s ausente no alvo" % mod)
        return 2
    hm = k32.GetModuleHandleA(mod.encode()) or k32.LoadLibraryA(mod.encode())
    by_target = defaultdict(list)
    hooked = 0
    read_ok = 0
    for n in names:
        gp = k32.GetProcAddress(hm, n.encode())
        if not gp:
            print("%-28s (export ausente no nosso processo)" % n)
            continue
        rva = gp - hm
        buf = (C.c_ubyte * 8)()
        got = C.c_size_t(0)
        if not k32.ReadProcessMemory(h, C.c_void_p(tbase + rva), C.byref(buf), 8, C.byref(got)):
            print("%-28s leitura falhou err=%d" % (n, C.get_last_error()))
            continue
        read_ok += 1
        b = bytes(buf)
        if b[0] == 0xE9:
            rel = int.from_bytes(b[1:5], "little", signed=True)
            dst = tbase + rva + 5 + rel
            hooked += 1
            by_target[dst].append(n)
            print("%-28s HOOK E9 -> 0x%X" % (n, dst))
        else:
            print("%-28s limpo (primeiro byte 0x%02X)" % (n, b[0]))
    print("---")
    print("lidos=%d hooks=%d destinos_distintos=%d" % (read_ok, hooked, len(by_target)))
    for dst, fns in sorted(by_target.items(), key=lambda kv: -len(kv[1])):
        print("destino 0x%X <- %d export(s): %s" % (dst, len(fns), ",".join(fns)))
    k32.CloseHandle(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())