#!/usr/bin/env python
# win32u_map.py — READ-ONLY: secoes de win32u no alvo, tipo/protecao por secao, prologo de
# NtUserPeekMessage/NtUserGetMessage e corridas >=16 B de 0xCC/0x00 em .text.
import ctypes, ctypes.wintypes as w, json, struct, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]

class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', w.DWORD), ('PartitionId', w.WORD), ('Alignment', w.WORD),
                ('RegionSize', ctypes.c_size_t), ('State', w.DWORD), ('Protect', w.DWORD), ('Type', w.DWORD)]

def read(h, va, n):
    b = (ctypes.c_ubyte * n)(); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(got)): return None
    return bytes(b[:got.value])

def sections(h, base):
    dos = read(h, base, 0x40); e = struct.unpack_from('<I', dos, 0x3C)[0]
    nt = read(h, base + e, 0x108); nsec = struct.unpack_from('<H', nt, 6)[0]
    optsz = struct.unpack_from('<H', nt, 20)[0]; sec = base + e + 24 + optsz
    out = []
    for i in range(nsec):
        s = read(h, sec + 40 * i, 40)
        name = s[:8].rstrip(b'\x00').decode('latin-1')
        vs, va, rs, ra = struct.unpack_from('<IIII', s, 8); ch = struct.unpack_from('<I', s, 36)[0]
        out.append({'name': name, 'va': va, 'vsize': vs, 'chars': '0x%X' % ch})
    return out

def q(h, va):
    m = MBI(); r = k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(va), ctypes.byref(m), ctypes.sizeof(m))
    if not r: return {'err': ctypes.get_last_error()}
    return {'base': '0x%X' % (m.BaseAddress or 0), 'region': m.RegionSize, 'state': '0x%X' % m.State,
            'protect': '0x%X' % m.Protect, 'type': '0x%X' % m.Type}

def caves(data, base_va, minlen=16, limit=8):
    out = []; i = 0; n = len(data)
    while i < n and len(out) < limit:
        b = data[i]
        if b in (0xCC, 0x00):
            j = i
            while j < n and data[j] == b: j += 1
            if j - i >= minlen:
                out.append({'va': '0x%X' % (base_va + i), 'len': j - i, 'byte': '0x%02X' % b})
            i = j
        else:
            i += 1
    return out

def run(pid, w32base, w32size, peek, getmsg):
    hp = k32.OpenProcess(0x0410, False, pid)
    if not hp: return {'error': 'OpenProcess', 'err': ctypes.get_last_error()}
    h = hp; out = {'pid': pid, 'win32u_base': '0x%X' % w32base}
    try:
        secs = sections(h, w32base)
        out['secoes'] = secs
        out['query_por_secao'] = {s['name']: q(h, w32base + s['va']) for s in secs}
        for name, va in (('NtUserPeekMessage', peek), ('NtUserGetMessage', getmsg)):
            b = read(h, va, 32)
            out[name] = {'va': '0x%X' % va, 'hex': b.hex() if b else None}
        text = [s for s in secs if s['name'] == '.text']
        if text:
            data = read(h, w32base + text[0]['va'], min(text[0]['vsize'], 0x100000)) or b''
            out['caves_text_16'] = caves(data, w32base + text[0]['va'])
        # .data: pode hospedar stub? (executavel depois de VirtualProtectEx)
        d = [s for s in secs if s['name'] == '.data']
        if d:
            out['data_query'] = q(h, w32base + d[0]['va'])
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1])
    print(json.dumps(run(pid, 0x7FFEBCFA0000, 139264, 0x7FFEBCFA1050, 0x7FFEBCFA10F0), ensure_ascii=False))