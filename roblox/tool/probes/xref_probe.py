# xref_probe.py — mede, na imagem VIVA: base, .text real, AOBs das ancoras e os CALLERS
# (E8 rel32 / FF15 [rip+disp] apontando para a IAT) de luaD_rawrunprotected e luaD_throw.
# Sem premissa: tudo que sai aqui e' lido do processo.
import ctypes, struct, sys, json
from ctypes import wintypes

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]

PROC = 0x0410 | 0x0010  # QUERY_INFORMATION|VM_READ

class MODULEINFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p), ("SizeOfImage", wintypes.DWORD), ("EntryPoint", ctypes.c_void_p)]

def find_pid(name="RobloxPlayerBeta.exe"):
    import subprocess
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq ' + name, '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) > 1 and parts[0].lower() == name.lower():
            return int(parts[1])
    return 0

def rpm(hp, va, n):
    buf = ctypes.create_string_buffer(n)
    got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, n, ctypes.byref(got)):
        return None
    if got.value != n:
        return None
    return buf.raw

def rpm_align(hp, va, n):
    """le [va,va+n) pagina a pagina (uma leitura que cruza pagina ilegivel volta vazia inteira)"""
    out = b''
    while len(out) < n:
        cur = va + len(out)
        chunk = min(0x1000 - (cur & 0xFFF), n - len(out))
        b = rpm(hp, cur, chunk)
        if b is None:
            out += b'\x00' * chunk
        else:
            out += b
    return out

def main():
    pid = int(sys.argv[1]) if len(sys.argv) > 1 else find_pid()
    if not pid:
        print(json.dumps({"error": "processo nao encontrado"})); return 1
    hp = k32.OpenProcess(PROC, False, pid)
    if not hp:
        print(json.dumps({"error": "OpenProcess err=%d" % ctypes.get_last_error()})); return 1
    # base do modulo
    mods = (wintypes.HMODULE * 1024)()
    need = wintypes.DWORD()
    psapi.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
    if not psapi.EnumProcessModulesEx(hp, mods, ctypes.sizeof(mods), ctypes.byref(need), 3):
        print(json.dumps({"error": "EnumProcessModules err=%d" % ctypes.get_last_error()})); return 1
    n = need.value // ctypes.sizeof(wintypes.HMODULE)
    base = 0; size = 0
    for i in range(n):
        mi = MODULEINFO()
        psapi.GetModuleInformation.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_void_p, wintypes.DWORD]
        psapi.GetModuleInformation(hp, mods[i], ctypes.byref(mi), ctypes.sizeof(mi))
        nm = ctypes.create_string_buffer(260)
        psapi.GetModuleBaseNameA.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.c_char_p, wintypes.DWORD]
        psapi.GetModuleBaseNameA(hp, mods[i], nm, 260)
        if nm.value.decode('latin1').lower() == 'robloxplayerbeta.exe':
            base = mi.lpBaseOfDll; size = mi.SizeOfImage
            break
    if not base:
        print(json.dumps({"error": "base nao achada"})); return 1

    res = {"pid": pid, "base": hex(base), "size_of_image": hex(size)}
    # cabecalhos PE: .text real
    dos = rpm(hp, base, 0x40)
    e_lfanew = struct.unpack_from('<I', dos, 0x3C)[0]
    nt = rpm(hp, base + e_lfanew, 0x108)
    nsec = struct.unpack_from('<H', nt, 6)[0]
    opt = struct.unpack_from('<H', nt, 0x14)[0]
    secs = []
    for i in range(nsec):
        off = 0x18 + opt + i * 40
        raw = rpm(hp, base + e_lfanew + off, 40)
        name = raw[:8].rstrip(b'\x00').decode('latin1')
        vsize, vaddr, rsize, rptr = struct.unpack_from('<IIII', raw, 8)
        secs.append({"name": name, "va": hex(vaddr), "vsize": hex(vsize), "rawptr": hex(rptr), "rawsize": hex(rsize)})
    res["sections"] = secs
    text = [s for s in secs if s["name"] == ".text"][0]
    tlo, thi = int(text["va"], 16), int(text["va"], 16) + int(text["vsize"], 16)

    anchors = {}
    for nm, rva in (("luaD_rawrunprotected", 0x266A440), ("luaD_throw", 0x266A470)):
        b = rpm(hp, base + rva, 24)
        anchors[nm] = {"rva": hex(rva), "bytes": b.hex() if b else None}
    res["anchors"] = anchors

    # varredura da faixa pedida e da .text inteira, procurando CALLs para as ancoras
    tgt = {base + 0x266A440: "luaD_rawrunprotected", base + 0x266A470: "luaD_throw"}
    found = {"luaD_rawrunprotected": [], "luaD_throw": []}
    ind = {"luaD_rawrunprotected": [], "luaD_throw": []}
    ranges = [("diretiva", 0x2600000, 0x2800000), (".text", tlo, thi)]
    stats = {}
    for label, lo, hi in ranges:
        buf = b''.join(rpm_align(hp, base + lo + o, 0x10000) for o in range(0, hi - lo, 0x10000))
        n_e8 = 0; n_ff15 = 0
        i = buf.find(b'\xe8')
        while i >= 0:
            n_e8 += 1
            rel = struct.unpack_from('<i', buf, i + 1)[0]
            va = base + lo + i
            t = va + 5 + rel
            if t in tgt:
                found[tgt[t]].append({"rva": hex(lo + i), "kind": "E8", "range": label})
            i = buf.find(b'\xe8', i + 1)
        i = buf.find(b'\xff\x15')
        while i >= 0:
            n_ff15 += 1
            disp = struct.unpack_from('<i', buf, i + 2)[0]
            va = base + lo + i
            slot = va + 6 + disp
            sv = rpm(hp, slot, 8)
            if sv:
                t = struct.unpack('<Q', sv)[0]
                if t in tgt:
                    ind[tgt[t]].append({"rva": hex(lo + i), "slot": hex(slot), "range": label})
            i = buf.find(b'\xff\x15', i + 1)
        stats[label] = {"range": [hex(lo), hex(hi)], "E8_total": n_e8, "FF15_total": n_ff15,
                        "padrao_zero": 0}
    res["scan_stats"] = stats
    res["callers_direct"] = {k: v for k, v in found.items()}
    res["callers_indirect"] = {k: v for k, v in ind.items()}
    # bytes de prologo de cada caller direto de rawrun
    pros = []
    for h in found["luaD_rawrunprotected"]:
        b = rpm(hp, base + int(h["rva"], 16), 24)
        pros.append({"rva": h["rva"], "range": h["range"], "pro": b.hex() if b else None})
    res["rawrun_callers_prologues"] = pros
    print(json.dumps(res, indent=1))
    return 0

sys.exit(main())