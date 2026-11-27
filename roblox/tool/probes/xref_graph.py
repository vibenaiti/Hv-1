# xref_graph.py — grafo de chamadas em 2 niveis em volta de luaD_rawrunprotected, na imagem VIVA.
# 1) acha TODOS os call sites (E8 rel32) que decodificam para VA_rawrun;
# 2) para cada call site, acha o INICIO da funcao que o contem (padding int3/ret);
# 3) procura quem chama cada uma dessas funcoes (nivel 2) -> identifica wrappers de API;
# 4) classifica cada funcao nivel-1 pelo uso dos argumentos de entrada (rcx/rdx/r8/r9) no
#    trecho entre o inicio e o call, e pelo que faz DEPOIS do call (test eax,eax = status).
# Saida: JSON com nos, arestas e assinatura de cada no.  Nada presumido.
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

def module_base(hp, name='robloxplayerbeta.exe'):
    mods = (wintypes.HMODULE * 1024)(); need = wintypes.DWORD()
    psapi.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
    psapi.EnumProcessModulesEx(hp, mods, ctypes.sizeof(mods), ctypes.byref(need), 3)
    psapi.GetModuleInformation.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_void_p, wintypes.DWORD]
    psapi.GetModuleBaseNameA.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_char_p, wintypes.DWORD]
    for i in range(need.value // 8):
        mi = MODULEINFO(); nm = ctypes.create_string_buffer(260)
        psapi.GetModuleInformation(hp, mods[i], ctypes.byref(mi), ctypes.sizeof(mi))
        psapi.GetModuleBaseNameA(hp, mods[i], nm, 260)
        if nm.value.decode('latin1').lower() == name:
            return mi.lpBaseOfDll, mi.SizeOfImage
    return 0, 0

def func_start(hp, base, rva, back=0x800):
    """inicio pela convencao do compilador: ultimo bloco de int3 antes do site (>=1 byte)"""
    lo = max(0x1000, rva - back)
    buf = rpm_pages(hp, base + lo, rva - lo)
    k = len(buf) - 1
    while k > 0:
        if buf[k] == 0xCC:
            j = k
            while j > 0 and buf[j] == 0xCC:
                j -= 1
            if j > 0 and buf[j] in (0xC3, 0xCC, 0xC2):   # ret/int3 antes do padding
                return lo + k + 1
        k -= 1
    return None

def main():
    pid = int(sys.argv[1]) if len(sys.argv) > 1 else find_pid()
    hp = k32.OpenProcess(PROC, False, pid)
    if not hp:
        print(json.dumps({"error": "OpenProcess falhou err=%d" % ctypes.get_last_error()})); return 1
    base, size = module_base(hp)
    lo, hi = 0x1000, 0x66177DC
    buf = b''.join(rpm_pages(hp, base + lo + o, 0x10000) for o in range(0, hi - lo, 0x10000))

    # --- 1) call sites para rawrun
    sites = []
    i = buf.find(b'\xe8')
    while i >= 0:
        if i + 5 <= len(buf):
            rel = struct.unpack_from('<i', buf, i + 1)[0]
            rva = lo + i
            if base + rva + 5 + rel == base + RAWRUN:
                sites.append(rva)
        i = buf.find(b'\xe8', i + 1)

    # --- 2) inicio de funcao por site; unicidade
    nodes = {}
    for s in sites:
        fs = func_start(hp, base, s)
        nodes.setdefault(fs, []).append(s)

    md = Cs(CS_ARCH_X86, CS_MODE_64)
    def dis(rva, n):
        return list(md.disasm(rpm_pages(hp, base + rva, n), base + rva))

    # --- 3) nivel 2: quem chama cada no
    edges = []
    for fs in nodes:
        if fs is None: continue
        target = base + fs
        i = buf.find(b'\xe8')
        while i >= 0:
            if i + 5 <= len(buf):
                rel = struct.unpack_from('<i', buf, i + 1)[0]
                rva = lo + i
                if base + rva + 5 + rel == target:
                    edges.append((rva, fs))
            i = buf.find(b'\xe8', i + 1)

    # --- 4) assinatura de cada no: instrucoes antes do call (uso de rcx/rdx/r8/r9) e pos-call
    sig = {}
    for fs, sites_ in nodes.items():
        if fs is None: continue
        code = rpm_pages(hp, base + fs, min(0x100, sites_[0] - fs + 0x30))
        ins = list(md.disasm(code, base + fs))
        pre = [x for x in ins if x.address - base < sites_[0]]
        post = [x for x in ins if x.address - base >= sites_[0]][:6]
        txt_pre = " / ".join("%s %s" % (x.mnemonic, x.op_str) for x in pre[-14:])
        txt_post = " / ".join("%s %s" % (x.mnemonic, x.op_str) for x in post)
        # tamanho aproximado ate' o proximo padding depois do site
        sig[fs] = {"callsites": sites_, "n_instr_pre": len(pre), "pre_tail": txt_pre,
                   "post": txt_post,
                   "usa_rdx_entrada": any(x.mnemonic in ("mov", "lea", "test") and "rdx" in x.op_str for x in pre[:8]),
                   "status_check": any(x.mnemonic == "test" and "eax, eax" in x.op_str for x in post),
                   "callers_lvl2": [r for (r, t) in edges if t == fs]}

    out = {"pid": pid, "base": hex(base), "sites_total": len(sites),
           "funcoes_nivel1": len(nodes), "arestas_nivel2": len(edges),
           "nos": {hex(k): v for k, v in sig.items()}, "edges": [[hex(a), hex(b)] for a, b in edges]}
    print(json.dumps(out, indent=1))
    return 0

sys.exit(main())