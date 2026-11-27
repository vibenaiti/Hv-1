# pfunc_id.py — para cada funcao que chama luaD_rawrunprotected, resolve o Pfunc CONSTANTE
# (ultimo `lea rdx,[rip+disp]` antes do call) e desmonta o alvo. Serve para distinguir:
#   f_call      -> 2-3 instrucoes, le [rdx] e [rdx+8] (struct CallS) e cai em luau_call
#   f_parser    -> grande, monta LexState/Parser
#   resume      -> chama luau_execute
import ctypes, struct, sys, subprocess, json
from ctypes import wintypes
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
PROC = 0x0410 | 0x0010
RAWRUN = 0x266A440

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

    lo, hi = 0x1000, 0x66177DC
    buf = b''.join(rpm_pages(hp, base + lo + o, 0x10000) for o in range(0, hi - lo, 0x10000))
    sites = []
    i = buf.find(b'\xe8')
    while i >= 0 and i + 5 <= len(buf):
        rel = struct.unpack_from('<i', buf, i + 1)[0]
        rva = lo + i
        if base + rva + 5 + rel == base + RAWRUN:
            sites.append(rva)
        i = buf.find(b'\xe8', i + 1)

    def fstart(rva, back=0x800):
        l = max(0x1000, rva - back)
        b = rpm_pages(hp, base + l, rva - l)
        k = len(b) - 1
        while k > 0:
            if b[k] == 0xCC:
                j = k
                while j > 0 and b[j] == 0xCC: j -= 1
                if j > 0 and b[j] in (0xC3, 0xCC, 0xC2): return l + k + 1
            k -= 1
        return None

    md = Cs(CS_ARCH_X86, CS_MODE_64)
    seen = {}
    for s in sites:
        fs = fstart(s)
        if fs is None or fs in seen: continue
        seen[fs] = s

    out = []
    for fs, s in sorted(seen.items()):
        code = rpm_pages(hp, base + fs, s - fs + 0x40)
        ins = list(md.disasm(code, base + fs))
        pfunc = None
        for x in ins:
            if x.address - base >= s: break
            if x.mnemonic == 'lea' and x.op_str.startswith('rdx, [rip'):
                # lea rdx,[rip+disp32] = 48 8D 15 dd dd dd dd -> disp e' o ultimo campo de 4 bytes
                disp = struct.unpack_from('<i', x.bytes, len(x.bytes) - 4)[0]
                pfunc = x.address + x.size + disp
        rec = {"node_rva": hex(fs), "call_rva": hex(s), "pfunc": hex(pfunc - base) if pfunc else None}
        if pfunc:
            code2 = rpm_pages(hp, pfunc, 0x40)
            ins2 = list(md.disasm(code2, pfunc))
            rec["pfunc_disasm"] = ["%s %s" % (y.mnemonic, y.op_str) for y in ins2[:8]]
        out.append(rec)
    print(json.dumps(out, indent=1))
    return 0

sys.exit(main())