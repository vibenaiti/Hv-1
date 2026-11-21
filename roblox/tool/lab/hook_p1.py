#!/usr/bin/env python
# hook_p1.py — P1 autorizado (1 teste letal): patch image-backed em RtlEnterCriticalSection
# -> cave de 64 B em .text da ntdll, com stub que marca, executa os bytes roubados e volta por
# `jmp [rip+0]` SEM clobberar registrador. Restaura os 19 B originais por fora e verifica readback.
#
# Layout medido (pid 3976, build pe-4F25C703-154566656):
#   target 0x7FFEBF7FFAA0: 48 83 EC 28 | 65 48 8B 04 25 30 00 00 00 | F0 0F BA 71 08 00  (=19 B)
#   cave   0x7FFEBF874480: 64 B de 0xCC
import ctypes, ctypes.wintypes as w, json, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.WriteProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualAllocEx.restype = ctypes.c_void_p
k32.VirtualAllocEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
k32.VirtualProtectEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, ctypes.POINTER(w.DWORD)]
k32.FlushInstructionCache.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]

MARK = 0x12345678
STOLEN = 19

def read(h, va, n):
    b = (ctypes.c_ubyte * n)(); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(got)):
        return None
    return bytes(b[:got.value])

def write(h, va, data):
    got = ctypes.c_size_t(0)
    return bool(k32.WriteProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), data, len(data), ctypes.byref(got)))

def prot(h, va, new):
    old = w.DWORD(0)
    ok = k32.VirtualProtectEx(ctypes.c_void_p(h), ctypes.c_void_p(va), 0x1000, new, ctypes.byref(old))
    return (bool(ok), old.value)

def jmp_abs(dst):
    return b'\xFF\x25\x00\x00\x00\x00' + dst.to_bytes(8, 'little')

def stub(marker_va, stolen, back_va):
    s = b'\x50\x52'                                   # push rax ; push rdx
    s += b'\x48\xB8' + marker_va.to_bytes(8, 'little')  # mov rax, marker
    s += b'\xBA' + MARK.to_bytes(4, 'little')           # mov edx, 0x12345678
    s += b'\x89\x10'                                   # mov [rax], edx
    s += b'\x5A\x58'                                   # pop rdx ; pop rax
    s += stolen                                        # instrucoes roubadas
    s += jmp_abs(back_va)                              # volta sem clobberar
    return s

def run(pid, target, cave, wait_ms=3000):
    out = {'pid': pid, 'target': '0x%X' % target, 'cave': '0x%X' % cave, 'stolen': STOLEN}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    h = hp
    try:
        orig = read(h, target, STOLEN)
        out['bytes_antes'] = orig.hex() if orig else None
        expect = bytes.fromhex('4883ec2865488b042530000000f00fba710800')
        if orig != expect:
            out['error'] = 'PROLOGO_DIVERGE_DO_MEDIDO'; out['esperado'] = expect.hex(); return out
        marker_page = k32.VirtualAllocEx(ctypes.c_void_p(h), None, 0x1000, 0x3000, 0x04)  # RW
        if not marker_page: out['error'] = 'VirtualAllocEx'; out['err'] = ctypes.get_last_error(); return out
        marker = marker_page
        out['marker'] = '0x%X' % marker
        st = stub(marker, orig, target + STOLEN)
        out['stub_len'] = len(st)
        if len(st) > 64:
            out['error'] = 'STUB_NAO_CABE_NO_CAVE'; return out
        ok1, old_t = prot(h, target & ~0xFFF, 0x40)   # RWX na pagina do alvo
        ok2, old_c = prot(h, cave & ~0xFFF, 0x40)     # RWX na pagina do cave
        out['prot'] = {'target_ok': ok1, 'cave_ok': ok2, 'old_target': old_t, 'old_cave': old_c}
        if not (ok1 and ok2):
            out['error'] = 'VIRTUALPROTECT'; out['err'] = ctypes.get_last_error(); return out
        if not write(h, cave, st + b'\xCC' * (64 - len(st))):
            out['error'] = 'WRITE_CAVE'; return out
        patch = jmp_abs(cave) + b'\x90' * (STOLEN - 14)
        if not write(h, target, patch):
            out['error'] = 'WRITE_PATCH'; return out
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(target), STOLEN)
        out['patch_hex'] = patch.hex()
        t0 = time.time(); seen = None
        vb = (ctypes.c_ulong * 1)(0); rd = ctypes.c_size_t(0)
        while (time.time() - t0) * 1000 < wait_ms:
            if k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(marker), vb, 4, ctypes.byref(rd)) and vb[0] == MARK:
                seen = int((time.time() - t0) * 1000); break
            time.sleep(0.01)
        out['marker_lido'] = ('0x%X' % vb[0]) if seen is not None else None
        out['ms_ate_marcador'] = seen
        # restaura sempre, uma escrita so
        out['restore_write'] = write(h, target, orig)
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(target), STOLEN)
        out['bytes_depois'] = (read(h, target, STOLEN) or b'').hex()
        out['restaurado'] = out['bytes_depois'] == orig.hex()
        prot(h, target & ~0xFFF, old_t)
        prot(h, cave & ~0xFFF, old_c)
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); target = int(sys.argv[2], 16); cave = int(sys.argv[3], 16)
    print(json.dumps(run(pid, target, cave), ensure_ascii=False))