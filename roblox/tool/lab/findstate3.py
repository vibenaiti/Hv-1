#!/usr/bin/env python
# findstate3.py — acha o lua_State POR CONTEUDO, sem luaT_typenames e sem RVA herdada.
# Varre MEM_PRIVATE legivel e aceita candidato so' com 3 testes independentes no MESMO ponteiro:
#   T1: *(L+0x60) == L+0x90           (assinatura LG{lua_State; global_State} de lua_newstate)
#   T2: *(*(L+0x60)+0x1E0) == L       (global_State.mainthread volta para L)
#   T3: *(L+0x78) e' tabela que resolve "game" (e opcionalmente "workspace") por STRING
# Read-only: PROCESS_QUERY_INFORMATION|VM_READ (0x0410).
import ctypes, ctypes.wintypes as w, json, sys
import numpy as np

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]

class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', w.DWORD), ('PartitionId', w.WORD), ('Alignment', w.WORD),
                ('RegionSize', ctypes.c_size_t), ('State', w.DWORD), ('Protect', w.DWORD), ('Type', w.DWORD)]

def read(h, va, n):
    b = (ctypes.c_ubyte * n)(); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(got)): return None
    return bytes(b[:got.value])

def u64(h, va):
    b = read(h, va, 8)
    return int.from_bytes(b, 'little') if b and len(b) == 8 else None

def regions(h):
    va = 0x10000; out = []
    while va < 0x7FFFFFFFFFFF:
        m = MBI()
        if not k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(va), ctypes.byref(m), ctypes.sizeof(m)):
            break
        base = int(m.BaseAddress or 0); size = int(m.RegionSize)
        if size <= 0 or base + size <= va: break
        out.append((base, size, m.State, m.Protect, m.Type))
        va = base + size
    return out

def t1_candidates(h, stats):
    """procura qword == va+0x90 em regioes MEM_PRIVATE legiveis."""
    cands = []
    for base, size, state, prot, typ in regions(h):
        if state != 0x1000 or typ != 0x20000: continue     # MEM_PRIVATE
        if (prot & 0x01) or not (prot & 0x06): continue
        off = 0
        stats['regioes'] += 1
        while off < size:
            n = min(0x100000, size - off)
            data = read(h, base + off, n)
            if not data: off += n; continue
            stats['bytes'] += len(data)
            usable = len(data) & ~7
            if usable:
                # q == va + 0x90  <=>  q - offset8 == (base+off+0x90), constante por chunk
                a = np.frombuffer(data[:usable], dtype=np.uint64)
                idx = np.arange(a.size, dtype=np.uint64) * np.uint64(8)
                c = np.uint64((base + off + 0x90) & 0xFFFFFFFFFFFFFFFF)
                hits = np.nonzero((a - idx) == c)[0]
                for i in hits[:64]:
                    cands.append(base + off + int(i) * 8)
            off += n
        if len(cands) > 400: break
    return cands

def t2_ok(h, L):
    g = u64(h, L + 0x60)
    if g is None or g != L + 0x90: return False
    mt = u64(h, g + 0x1E0)
    return mt == L

def table_resolve(h, gt, names, max_nodes=4096):
    """le a LuaTable em gt e procura as chaves em names nas nodes; devolve as achadas."""
    hdr = read(h, gt, 0x30)
    if not hdr: return None
    lsizenode = hdr[0x05]
    sizearray = int.from_bytes(hdr[0x08:0x0C], 'little')
    node = int.from_bytes(hdr[0x28:0x30], 'little')
    if lsizenode > 22 or sizearray > 1_000_000 or node < 0x10000: return None
    n = min(1 << lsizenode, max_nodes)
    raw = read(h, node, n * 0x20)
    if not raw: return None
    found = set()
    for k in range(n):
        o = k * 0x20
        kv = int.from_bytes(raw[o:o + 8], 'little')       # TValue.value da chave
        vtt = raw[o + 0x1C]
        if kv < 0x10000 or vtt == 0: continue
        ln = read(h, kv + 0x14, 4)
        dp = u64(h, kv + 0x18)
        if not ln or not dp: continue
        L = int.from_bytes(ln, 'little')
        if L == 0 or L > 64: continue
        s = read(h, dp, L)
        if not s: continue
        try: name = s.decode('latin-1')
        except Exception: continue
        if name in names and raw[o + 0x2C] != 0:          # valor com tt != 0 (nao nil)
            found.add(name)
    return {'lsizenode': lsizenode, 'sizearray': sizearray, 'node': '0x%X' % node, 'achadas': sorted(found)}

def run(pid):
    hp = k32.OpenProcess(0x0410, False, pid)
    if not hp: return {'error': 'OpenProcess', 'err': ctypes.get_last_error()}
    h = hp; stats = {'regioes': 0, 'bytes': 0}
    try:
        c1 = t1_candidates(h, stats)
        c2 = [L for L in c1 if t2_ok(h, L)]
        out = {'pid': pid, 'bytes_varridos': stats['bytes'], 'regioes': stats['regioes'],
               'T1_candidatos': len(c1), 'T2_sobreviventes': len(c2), 'estados': []}
        if not c2:
            # CALIBRA: em que offset o bloco global aponta de volta para L?
            hist = {}
            for L in c1[:200]:
                blk = read(h, L + 0x90, 0x400)
                if not blk: continue
                for o in range(0, len(blk) - 8, 8):
                    if int.from_bytes(blk[o:o + 8], 'little') == L:
                        hist[o] = hist.get(o, 0) + 1
            out['mainthread_offset_hist'] = {('0x%X' % k): v for k, v in sorted(hist.items(), key=lambda x: -x[1])[:8]}
        for L in c2[:8]:
            gt = u64(h, L + 0x78)
            rec = {'L': '0x%X' % L, 'global': '0x%X' % (L + 0x90), 'gt': ('0x%X' % gt) if gt else None}
            if gt:
                rec['tabela'] = table_resolve(h, gt, {'game', 'workspace', 'Instance', 'task', 'print'})
            out['estados'].append(rec)
        return out
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))

if __name__ == '__main__':
    print(json.dumps(run(int(sys.argv[1])), ensure_ascii=False))