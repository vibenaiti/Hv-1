#!/usr/bin/env python
# vq_probe.py — decide se pagina de IMAGEM do alvo aceita mudanca de protecao e escrita.
# Para cada VA: VirtualQueryEx (estado/protecao/tipo) + VirtualProtectEx(RWX) + (se ok) restaura.
# READ-ONLY no conteudo: nao escreve byte nenhum.
import ctypes, ctypes.wintypes as w, json, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.VirtualQueryEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
k32.VirtualProtectEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, ctypes.POINTER(w.DWORD)]
k32.VirtualAllocEx.restype = ctypes.c_void_p
k32.VirtualAllocEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]

class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', w.DWORD), ('PartitionId', w.WORD),
                ('Alignment', w.WORD), ('RegionSize', ctypes.c_size_t),
                ('State', w.DWORD), ('Protect', w.DWORD), ('Type', w.DWORD)]

def one(h, va, label, query_only=False):
    mbi = MBI()
    q = k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(va), ctypes.byref(mbi), ctypes.sizeof(mbi))
    rec = {'label': label, 'va': '0x%X' % va}
    if not q:
        rec['query_err'] = ctypes.get_last_error(); return rec
    rec.update({'base': '0x%X' % (mbi.BaseAddress or 0), 'region': mbi.RegionSize,
                'state': '0x%X' % mbi.State, 'protect': '0x%X' % mbi.Protect, 'type': '0x%X' % mbi.Type})
    if query_only:
        return rec
    old = w.DWORD(0)
    ok = k32.VirtualProtectEx(ctypes.c_void_p(h), ctypes.c_void_p(mbi.BaseAddress), 0x1000, 0x40, ctypes.byref(old))
    rec['protect_rwx'] = bool(ok)
    rec['protect_err'] = None if ok else ctypes.get_last_error()
    rec['old'] = '0x%X' % old.value
    if ok:
        back = w.DWORD(0)
        rec['restore'] = bool(k32.VirtualProtectEx(ctypes.c_void_p(h), ctypes.c_void_p(mbi.BaseAddress), 0x1000, old.value, ctypes.byref(back)))
    return rec

def run(pid, pages, query_only=False):
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: return {'error': 'OpenProcess', 'err': ctypes.get_last_error()}
    h = hp; out = {'pid': pid, 'query_only': query_only, 'paginas': []}
    try:
        for label, va in pages:
            out['paginas'].append(one(h, va, label, query_only))
        if query_only:
            return out
        # controle: pagina privada recem-alocada
        p = k32.VirtualAllocEx(ctypes.c_void_p(h), None, 0x1000, 0x3000, 0x40)
        out['alloc_rwx'] = ('0x%X' % p) if p else None
        out['alloc_err'] = None if p else ctypes.get_last_error()
        if p:
            out['paginas'].append(one(h, p, 'privada_alocada_rwx'))
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1])
    qo = len(sys.argv) > 2 and sys.argv[2] == 'q'
    rest = sys.argv[3:] if qo else sys.argv[2:]
    pages = [('ntdll_text', 0x7FFEBF7FF000), ('win32u_text', 0x7FFEBCFA1000),
             ('win32u_data', 0x7FFEBCFBB000), ('exe_base', 0x7FF766CA0000 + 0x1000)]
    for a in rest:
        label, va = a.split('=')
        pages.append((label, int(va, 16)))
    print(json.dumps(run(pid, pages, query_only=qo), ensure_ascii=False))