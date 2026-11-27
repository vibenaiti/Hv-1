# disasm_candidates.py — desmonta (capstone, memoria VIVA) cada funcao que chama
# luaD_rawrunprotected na janela do nucleo Luau, para identificar luaD_pcall por ESTRUTURA:
#   luaD_pcall(L, func, u, old_top, ef):  ... call rawrun ... test eax,eax ... luaD_seterrorobj(L,status,oldtop)
# Uso: disasm_candidates.py <pid> [rva_base_janela_lo] [rva_base_janela_hi]
import ctypes, struct, sys, subprocess
from ctypes import wintypes
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
PROC = 0x0410 | 0x0010
RAWRUN = 0x266A440
THROW = 0x266A470

class MODULEINFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p), ("SizeOfImage", wintypes.DWORD), ("EntryPoint", ctypes.c_void_p)]

def find_pid(name="RobloxPlayerBeta.exe"):
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq ' + name, '/FO', 'CSV', '/NH'], capture_output=True, text=True).stdout
    for line in out.splitlines():
        p = [x.strip('"') for x in line.split('","')]
        if len(p) > 1 and p[0].lower() == name.lower():
            return int(p[1])
    return 0

def rpm(hp, va, n):
    buf = ctypes.create_string_buffer(n); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, n, ctypes.byref(got)) or got.value != n:
        return None
    return buf.raw

def rpm_pages(hp, va, n):
    out = b''
    while len(out) < n:
        cur = va + len(out); chunk = min(0x1000 - (cur & 0xFFF), n - len(out))
        b = rpm(hp, cur, chunk); out += b if b else b'\x00' * chunk
    return out

def main():
    pid = int(sys.argv[1]) if len(sys.argv) > 1 else find_pid()
    hp = k32.OpenProcess(PROC, False, pid)
    mods = (wintypes.HMODULE * 1024)(); need = wintypes.DWORD()
    psapi.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
    psapi.EnumProcessModulesEx(hp, mods, ctypes.sizeof(mods), ctypes.byref(need), 3)
    psapi.GetModuleInformation.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_void_p, wintypes.DWORD]
    psapi.GetModuleBaseNameA.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_char_p, wintypes.DWORD]
    base = 0
    for i in range(need.value // 8):
        mi = MODULEINFO(); nm = ctypes.create_string_buffer(260)
        psapi.GetModuleInformation(hp, mods[i], ctypes.byref(mi), ctypes.sizeof(mi))
        psapi.GetModuleBaseNameA(hp, mods[i], nm, 260)
        if nm.value.decode('latin1').lower() == 'robloxplayerbeta.exe':
            base = mi.lpBaseOfDll; break
    if not base:
        print("sem base"); return 1

    tgt = struct.pack('<Q', base + RAWRUN)[:6]
    # usa o proprio bytes.find do E8: refaz a varredura so' na janela (rapido) e precisa
    lo, hi = 0x2600000, 0x2800000
    buf = b''.join(rpm_pages(hp, base + lo + o, 0x10000) for o in range(0, hi - lo, 0x10000))
    hits = []
    i = buf.find(b'\xe8')
    while i >= 0:
        rel = struct.unpack_from('<i', buf, i + 1)[0]
        va = base + lo + i
        if va + 5 + rel == base + RAWRUN:
            hits.append(lo + i)
        i = buf.find(b'\xe8', i + 1)

    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = False
    print("call_sites_na_janela=%d" % len(hits))
    for rva in hits:
        # acha o inicio: ultimo 0xCC/0xC3 seguido de padding antes do call site
        back = rpm_pages(hp, base + rva - 0x600, 0x600)
        start = 0
        for k in range(len(back) - 1, 3, -1):
            if back[k] == 0xCC and back[k - 1] in (0xC3, 0xCC):
                while k < len(back) and back[k] == 0xCC:
                    k += 1
                start = k; break
        s_rva = rva - 0x600 + start
        if s_rva < 0x1000:
            s_rva = rva - 0x200
        code = rpm_pages(hp, base + s_rva, (rva - s_rva) + 0x180)
        insns = list(md.disasm(code, base + s_rva))
        # so' mostra a partir do inicio plausivel; para linear sweep, para no call site + 0x40
        out = []
        for ins in insns:
            out.append("  %08X  %-24s %s %s" % (ins.address - base, ins.bytes.hex(), ins.mnemonic, ins.op_str))
            if ins.address - base > rva + 0x40:
                break
        print("\n=== call_site rva=0x%X  inicio_detectado=0x%X (%d instr ate' o call) ===" % (rva, s_rva, len(out)))
        print("\n".join(out[-90:]))
    return 0

sys.exit(main())