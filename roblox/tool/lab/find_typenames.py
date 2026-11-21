#!/usr/bin/env python
# find_typenames.py — deriva luaT_typenames POR CONTEUDO na build viva (sem RVA herdada).
# Metodo: acha a string "boolean" e a string "thread" no modulo; procura um array de ponteiros onde
# p[1] -> "boolean" e p[9] -> "thread" (indices medidos: 0 nil,1 boolean,...,9 thread).
# Read-only: abre com PROCESS_QUERY_INFORMATION|VM_READ (0x0410).
import ctypes, ctypes.wintypes as w, json, struct, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]

class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', w.DWORD), ('PartitionId', w.WORD), ('Alignment', w.WORD),
                ('RegionSize', ctypes.c_size_t), ('State', w.DWORD), ('Protect', w.DWORD), ('Type', w.DWORD)]

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

def mod(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me); out = None
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me))
    while ok:
        if me.szModule.lower() == name.lower():
            out = (int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF, int(me.modBaseSize)); break
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap)); return out

def read(h, va, n):
    b = (ctypes.c_ubyte * n)(); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(got)): return None
    return bytes(b[:got.value])

def regions(h, lo, hi):
    va = lo; out = []
    while va < hi:
        m = MBI()
        if not k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(va), ctypes.byref(m), ctypes.sizeof(m)):
            break
        base = int(m.BaseAddress or 0); size = int(m.RegionSize)
        if base + size <= va: break
        out.append((base, size, m.State, m.Protect, m.Type))
        va = base + size
    return out

def scan(h, base, size, needles, max_bytes=200 * 1024 * 1024):
    """procura needles (bytes) nas regioes legiveis; devolve {needle: [va,...]}"""
    hits = {n: [] for n in needles}
    total = 0
    for rbase, rsize, state, prot, typ in regions(h, base, base + size):
        if state != 0x1000: continue
        if prot & 0x01: continue          # NOACCESS
        if not (prot & 0x06): continue    # precisa READ ou WRITE
        off = 0
        while off < rsize and total < max_bytes:
            n = min(0x10000, rsize - off)
            data = read(h, rbase + off, n)
            total += n
            if data:
                for nd in needles:
                    i = data.find(nd)
                    while i >= 0 and len(hits[nd]) < 20:
                        hits[nd].append(rbase + off + i)
                        i = data.find(nd, i + 1)
            off += n
    return hits, total

def find_array(h, str_boolean, str_thread, lo=0, hi=0x7FFFFFFFFFFF):
    """procura ponteiros para 'boolean' com p[9] -> 'thread' (dentro de [lo,hi) se dado)."""
    cands = []
    for pva in str_boolean[:10]:
        needle = pva.to_bytes(8, 'little')
        for rbase, rsize, state, prot, typ in regions(h, lo, hi):
            if state != 0x1000 or (prot & 0x01) or not (prot & 0x06): continue
            if rsize > 0x800000: continue
            data = read(h, rbase, min(rsize, 0x800000))
            if not data: continue
            i = data.find(needle)
            while i >= 0:
                at = rbase + i
                if at >= 8:
                    p1 = read(h, at, 8)
                    p9 = read(h, at + 8 * 8, 8)
                    if p1 and p9:
                        v1 = int.from_bytes(p1, 'little'); v9 = int.from_bytes(p9, 'little')
                        s1 = read(h, v1, 8); s9 = read(h, v9, 8)
                        if s1 and s9 and s1.split(b'\x00')[0] == b'boolean' and s9.split(b'\x00')[0] == b'thread':
                            p0 = read(h, at - 8, 8)
                            v0 = int.from_bytes(p0, 'little') if p0 else 0
                            s0 = read(h, v0, 4) if v0 else None
                            cands.append({'array_base': '0x%X' % (at - 8), 'p1_addr': '0x%X' % at,
                                          's0': (s0.split(b'\x00')[0].decode('latin-1') if s0 else None),
                                          's1': 'boolean', 's9': 'thread'})
                i = data.find(needle, i + 1)
            if len(cands) > 8: break
        if len(cands) > 8: break
    return cands

def run(pid, exe_name='RobloxPlayerBeta.exe'):
    hp = k32.OpenProcess(0x0410, False, pid)
    if not hp: return {'error': 'OpenProcess', 'err': ctypes.get_last_error()}
    h = hp
    try:
        m = mod(pid, exe_name)
        if not m: return {'error': 'modulo_nao_achado', 'exe': exe_name}
        base, size = m
        hits, total = scan(h, base, size, [b'boolean\x00', b'thread\x00'])
        out = {'pid': pid, 'exe_base': '0x%X' % base, 'exe_size': size,
               'bytes_varridos': total, 'boolean_hits': [hex(x) for x in hits[b'boolean\x00']][:6],
               'thread_hits': [hex(x) for x in hits[b'thread\x00']][:6]}
        out['array'] = find_array(h, hits[b'boolean\x00'], hits[b'thread\x00'], base, base + size)
        return out
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))

if __name__ == '__main__':
    print(json.dumps(run(int(sys.argv[1])), ensure_ascii=False))