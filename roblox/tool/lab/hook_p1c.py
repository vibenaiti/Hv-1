#!/usr/bin/env python
# hook_p1c.py — D1: usa o hook image-backed (win32u!NtUserGetMessage -> stub em .data) para
# chamar LoadLibraryW(hvlab_load.dll) DENTRO do cliente, com pilha scratch propria, e voltar.
# Prova: modulo na lista do alvo + evento nomeado do DllMain + 60 s vivo + 0 dump novo.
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
STEAL = 8
PENDING = None

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

def read(h, va, n):
    b = (ctypes.c_ubyte * n)(); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(got)): return None
    return bytes(b[:got.value])

def write(h, va, data):
    got = ctypes.c_size_t(0)
    return bool(k32.WriteProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), data, len(data), ctypes.byref(got)))

def prot(h, va, new):
    old = w.DWORD(0)
    ok = k32.VirtualProtectEx(ctypes.c_void_p(h), ctypes.c_void_p(va & ~0xFFF), 0x1000, new, ctypes.byref(old))
    return bool(ok), old.value

def rel32(src_next, dst):
    return (dst - src_next).to_bytes(4, 'little', signed=True)

def mods(pid):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me); out = []
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me))
    while ok:
        out.append((me.szModule.lower(), int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF, int(me.modBaseSize)))
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap)); return out

def build(marker, stolen, back, stub_va, path_va, scratch_top, loadlib):
    s = b'\x49\xBB' + marker.to_bytes(8, 'little')        # mov r11, marker
    s += b'\xBA' + MARK.to_bytes(4, 'little')             # mov edx, MARK
    s += b'\x41\x89\x13'                                  # mov [r11], edx
    s += b'\x49\x89\xE3'                                  # mov r11, rsp
    s += b'\x48\xBC' + scratch_top.to_bytes(8, 'little')  # mov rsp, scratch_top
    s += b'\x48\x83\xEC\x20'                              # sub rsp, 0x20 (shadow, 16-alinhado)
    s += b'\x48\xB9' + path_va.to_bytes(8, 'little')      # mov rcx, path
    s += b'\x48\xB8' + loadlib.to_bytes(8, 'little')      # mov rax, LoadLibraryW
    s += b'\xFF\xD0'                                      # call rax
    s += b'\x4C\x89\xDC'                                  # mov rsp, r11
    s += stolen                                           # 8 B roubados do stub de syscall
    off = len(s)
    s += b'\xE9' + rel32(stub_va + off + 5, back)
    return s

def run(pid, entry, stub_va, dll_path, watch_s=60, wait_ms=8000):
    global PENDING
    out = {'pid': pid, 'entry': '0x%X' % entry, 'stub_va': '0x%X' % stub_va, 'dll': dll_path}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    h = hp
    try:
        orig = read(h, entry, STEAL)
        out['bytes_antes'] = orig.hex() if orig else None
        if not orig or orig[:3] != b'\x4c\x8b\xd1' or orig[3] != 0xB8:
            out['error'] = 'PROLOGO_NAO_E_STUB'; return out
        # kernel32!LoadLibraryW no alvo = base_alvo + RVA local
        k32.GetModuleHandleA.restype = ctypes.c_void_p
        k32.GetProcAddress.restype = ctypes.c_void_p
        k32.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        lb = k32.GetModuleHandleA(b'kernel32.dll')
        ll = k32.GetProcAddress(w.HMODULE(lb), b'LoadLibraryW')
        rva = (ll - lb) & 0xFFFFFFFF
        kb_t = next((b for n, b, s in mods(pid) if n == 'kernel32.dll'), None)
        loadlib = kb_t + rva
        out['loadlibrary_va'] = '0x%X' % loadlib
        page = k32.VirtualAllocEx(ctypes.c_void_p(h), None, 0x2000, 0x3000, 0x04)  # RW: marker+stack+path
        if not page: out['error'] = 'ALLOC'; return out
        marker = page
        path_va = page + 0x800
        scratch_top = (page + 0x1800) & ~0xF
        pw = dll_path.encode('utf-16-le') + b'\x00\x00'
        if not write(h, path_va, pw): out['error'] = 'WRITE_PATH'; return out
        out.update({'marker': '0x%X' % marker, 'path_va': '0x%X' % path_va,
                    'scratch_top': '0x%X' % scratch_top})
        st = build(marker, orig, entry + STEAL, stub_va, path_va, scratch_top, loadlib)
        out['stub_len'] = len(st)
        ok_e, old_e = prot(h, entry, 0x40)
        ok_s, old_s = prot(h, stub_va, 0x40)
        out['prot'] = {'entry_ok': ok_e, 'stub_ok': ok_s, 'old_entry': old_e, 'old_stub': old_s}
        if not (ok_e and ok_s): out['error'] = 'VIRTUALPROTECT'; return out
        if not write(h, stub_va, st): out['error'] = 'WRITE_STUB'; return out
        patch = b'\xE9' + rel32(entry + 5, stub_va) + b'\x90' * (STEAL - 5)
        if not write(h, entry, patch): out['error'] = 'WRITE_PATCH'; return out
        PENDING = {'pid': pid, 'entry': entry, 'orig': orig}
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        t0 = time.time(); found = None; seen = None
        vb = (ctypes.c_ulong * 1)(0); rd = ctypes.c_size_t(0)
        while (time.time() - t0) * 1000 < wait_ms:
            if seen is None and k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(marker), vb, 4, ctypes.byref(rd)) and vb[0] == MARK:
                seen = int((time.time() - t0) * 1000)
            for n, b, s in mods(pid):
                if 'hvlab_load' in n:
                    found = {'module': n, 'base': '0x%X' % b, 'size': s, 'ms': int((time.time() - t0) * 1000)}
                    break
            if found: break
            time.sleep(0.01)
        ev = k32.OpenEventA(0x00100000, False, ('hvlab_load_%d' % pid).encode())
        out['evento'] = bool(ev)
        if ev: k32.CloseHandle(w.HANDLE(ev))
        out['marker_lido'] = ('0x%X' % vb[0]) if seen is not None else None
        out['ms_ate_marcador'] = seen
        out['modulo'] = found
        out['restore_write'] = write(h, entry, orig)
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        out['bytes_depois'] = (read(h, entry, STEAL) or b'').hex()
        out['restaurado'] = out['bytes_depois'] == orig.hex()
        PENDING = None
        prot(h, entry, old_e); prot(h, stub_va, old_s)
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
        if watch_s:
            t1 = time.time(); samples = []
            while (time.time() - t1) < watch_s:
                time.sleep(15)
                alive = bool(k32.OpenProcess(0x1000, False, pid))
                samples.append({'t_s': int(time.time() - t1), 'vivo': alive})
                if not alive: break
            out['watch'] = samples
            out['vivo_no_fim'] = bool(k32.OpenProcess(0x1000, False, pid))
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); entry = int(sys.argv[2], 16); stub = int(sys.argv[3], 16); dll = sys.argv[4]
    watch = int(sys.argv[5]) if len(sys.argv) > 5 else 60
    try:
        print(json.dumps(run(pid, entry, stub, dll, watch), ensure_ascii=False))
    finally:
        if PENDING:
            hh = k32.OpenProcess(0x1F0FFF, False, PENDING['pid'])
            if hh:
                got = ctypes.c_size_t(0)
                ok = k32.WriteProcessMemory(ctypes.c_void_p(hh), ctypes.c_void_p(PENDING['entry']),
                                            PENDING['orig'], len(PENDING['orig']), ctypes.byref(got))
                print(json.dumps({'RESTORE_APOS_EXCECAO': bool(ok)}))
                k32.CloseHandle(ctypes.c_void_p(hh))