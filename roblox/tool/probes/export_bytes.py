"""export_bytes.py - v1.24: compara os BYTES de um export no alvo contra o proprio processo.

Responde por medicao a pergunta "existe hook de user-mode nessa API?": se os primeiros bytes do
export no alvo forem identicos aos do nosso processo (mesma imagem em disco), nao ha' inline hook
naquele ponto; se comecarem com E9/FF25/jmp, ha'.

Uso: export_bytes.py <pid> <modulo> <export> [nbytes]
"""
import ctypes as C
import sys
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


def hexs(b):
    return " ".join("%02X" % x for x in b)


def main():
    if len(sys.argv) < 4:
        print("uso: export_bytes.py <pid> <modulo> <export> [nbytes]")
        return 2
    pid = int(sys.argv[1], 0)
    mod = sys.argv[2]
    fn = sys.argv[3]
    n = int(sys.argv[4]) if len(sys.argv) > 4 else 32
    h = k32.OpenProcess(0x0010 | 0x0400, False, pid)   # VM_READ | QUERY_INFORMATION
    if not h:
        print("OpenProcess falhou err=%d" % C.get_last_error())
        return 2
    hm = k32.GetModuleHandleA(mod.encode())
    if not hm:
        hm = k32.LoadLibraryA(mod.encode())
    gp = k32.GetProcAddress(hm, fn.encode())
    if not gp:
        print("export %s!%s nao existe no NOSSO processo" % (mod, fn))
        return 2
    rva = gp - hm
    # base do modulo NO ALVO: percorre a lista de modulos por Toolhelp (independente do PEB)
    TH32CS_SNAPMODULE = 0x08

    class MODULEENTRY32(C.Structure):
        _fields_ = [("dwSize", C.c_ulong), ("th32ModuleID", C.c_ulong), ("th32ProcessID", C.c_ulong),
                    ("GlblcntUsage", C.c_ulong), ("ProccntUsage", C.c_ulong), ("modBaseAddr", C.c_void_p),
                    ("modBaseSize", C.c_ulong), ("hModule", W.HMODULE), ("szModule", C.c_char * 256),
                    ("szExePath", C.c_char * 260)]

    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)
    me = MODULEENTRY32()
    me.dwSize = C.sizeof(MODULEENTRY32)
    tbase = None
    ok = k32.Module32First(snap, C.byref(me))
    while ok:
        if me.szModule.decode(errors="ignore").lower() == mod.lower():
            tbase = me.modBaseAddr
            break
        ok = k32.Module32Next(snap, C.byref(me))
    k32.CloseHandle(snap)
    if not tbase:
        print("modulo %s ausente no alvo %d" % (mod, pid))
        return 2
    tva = tbase + rva
    buf_t = (C.c_ubyte * n)()
    buf_l = (C.c_ubyte * n)()
    got = C.c_size_t(0)
    rok = k32.ReadProcessMemory(h, C.c_void_p(tva), C.byref(buf_t), n, C.byref(got))
    C.memmove(C.byref(buf_l), C.c_void_p(gp), n)
    bt = bytes(buf_t)
    bl = bytes(buf_l)
    print("alvo:    %s!%s base=0x%X va=0x%X rva=0x%X read=%d got=%d" %
          (mod, fn, tbase, tva, rva, rok, got.value))
    print("  alvo [%s]" % hexs(bt))
    print("  local[%s]" % hexs(bl))
    print("IGUAL=%d  primeiro_byte=0x%02X (E9=jmp rel32, FF=indirect/jmp)" % (1 if bt == bl else 0, bt[0]))
    k32.CloseHandle(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())