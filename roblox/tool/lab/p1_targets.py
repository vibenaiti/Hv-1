#!/usr/bin/env python
# p1_targets.py — preparo OFFLINE/READ-ONLY do P1 (hook image-backed): escolhe funcao alvo e
# code cave dentro de um modulo de IMAGEM do alvo. Somente leitura: abre o processo com
# PROCESS_QUERY_INFORMATION|PROCESS_VM_READ (0x0410), le cabecalhos e .text. Nao escreve nada.
import ctypes, ctypes.wintypes as w, json, struct, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]

CAND = [b'RtlEnterCriticalSection', b'RtlLeaveCriticalSection', b'RtlAllocateHeap',
        b'NtWaitForSingleObject', b'NtUserPeekMessage', b'NtUserGetMessage', b'NtDelayExecution',
        b'RtlFreeHeap', b'memcpy', b'memmove']

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

def modules(pid):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me); out = []
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me))
    while ok:
        out.append((me.szModule.lower(), int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF, int(me.modBaseSize)))
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap)); return out

def rpm(h, va, n):
    buf = (ctypes.c_ubyte * n)()
    got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), buf, n, ctypes.byref(got)):
        return None
    return bytes(buf[:got.value])

def exports(h, base):
    """Le o EAT do modulo mapeado: nome -> RVA."""
    dos = rpm(h, base, 0x40)
    if not dos or dos[:2] != b'MZ': return {}
    e_lfanew = struct.unpack_from('<I', dos, 0x3C)[0]
    nt = rpm(h, base + e_lfanew, 0x108)
    if not nt or nt[:4] != b'PE\x00\x00': return {}
    nsec = struct.unpack_from('<H', nt, 6)[0]
    optsz = struct.unpack_from('<H', nt, 20)[0]
    opt = base + e_lfanew + 24
    magic = struct.unpack_from('<H', nt, 24)[0]
    ddoff = 112 if magic == 0x20b else 96
    exp_rva, exp_sz = struct.unpack_from('<II', nt, 24 + ddoff)
    if not exp_rva: return {}
    ed = rpm(h, base + exp_rva, 0x28)
    if not ed: return {}
    nnames, addr_names = struct.unpack_from('<II', ed, 24)[0], struct.unpack_from('<I', ed, 32)[0]
    out = {}
    names = rpm(h, base + addr_names, 4 * nnames) or b''
    for i in range(min(nnames, 4096)):
        nrva = struct.unpack_from('<I', names, 4 * i)[0]
        s = rpm(h, base + nrva, 64)
        if not s: continue
        out[s.split(b'\x00')[0]] = None
    # ordinais: pega RVA por indice
    nfuncs = struct.unpack_from('<I', ed, 20)[0]
    addr_funcs = struct.unpack_from('<I', ed, 28)[0]
    funcs = rpm(h, base + addr_funcs, 4 * nfuncs) or b''
    ords = rpm(h, base + struct.unpack_from('<I', ed, 36)[0], 2 * nnames) or b''
    res = {}
    for i in range(min(nnames, 4096)):
        nrva = struct.unpack_from('<I', names, 4 * i)[0]
        s = rpm(h, base + nrva, 64)
        if not s: continue
        oi = struct.unpack_from('<H', ords, 2 * i)[0] if len(ords) >= 2 * (i + 1) else None
        if oi is None or 4 * oi + 4 > len(funcs): continue
        res[s.split(b'\x00')[0]] = struct.unpack_from('<I', funcs, 4 * oi)[0]
    return res

def sections(h, base):
    dos = rpm(h, base, 0x40); e = struct.unpack_from('<I', dos, 0x3C)[0]
    nt = rpm(h, base + e, 0x108)
    nsec = struct.unpack_from('<H', nt, 6)[0]; optsz = struct.unpack_from('<H', nt, 20)[0]
    sec = base + e + 24 + optsz
    out = []
    for i in range(nsec):
        s = rpm(h, sec + 40 * i, 40)
        name = s[:8].rstrip(b'\x00').decode('latin-1')
        vs, va, rs, ra = struct.unpack_from('<IIII', s, 8)
        ch = struct.unpack_from('<I', s, 36)[0]
        out.append({'name': name, 'va': va, 'vsize': vs, 'rawsize': rs, 'chars': ch})
    return out

def caves(h, base, sec, minlen=64, limit=6):
    """Corridas de 0xCC ou 0x00 dentro da secao executavel."""
    data = rpm(h, base + sec['va'], min(sec['vsize'], 0x400000))
    if not data: return []
    out = []; i = 0; n = len(data)
    while i < n and len(out) < limit:
        b = data[i]
        if b in (0xCC, 0x00):
            j = i
            while j < n and data[j] == b: j += 1
            if j - i >= minlen:
                out.append({'off': i, 'len': j - i, 'byte': '0x%02X' % b,
                            'va': '0x%X' % (base + sec['va'] + i)})
            i = j
        else:
            i += 1
    return out

def run(pid):
    hp = k32.OpenProcess(0x0410, False, pid)   # QUERY_INFORMATION | VM_READ
    if not hp: return {'error': 'OpenProcess', 'err': ctypes.get_last_error()}
    h = hp; out = {'pid': pid, 'modulos': [], 'alvos': {}}
    try:
        mods = modules(pid)
        out['n_modulos'] = len(mods)
        for want in ('ntdll.dll', 'kernel32.dll', 'win32u.dll'):
            for name, b, sz in mods:
                if name != want: continue
                ex = exports(h, b)
                secs = sections(h, b)
                text = [s for s in secs if s['name'] == '.text']
                rec = {'base': '0x%X' % b, 'size': sz, 'n_exports': len(ex),
                       'secoes': [s['name'] for s in secs],
                       'alvos': {k.decode(): '0x%X' % (b + ex[k]) for k in CAND if k in ex},
                       'caves_text': []}
                if text:
                    rec['caves_text'] = caves(h, b, text[0])
                out['modulos'].append(rec)
                out['alvos'][want] = rec['alvos']
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    print(json.dumps(run(int(sys.argv[1])), ensure_ascii=False))