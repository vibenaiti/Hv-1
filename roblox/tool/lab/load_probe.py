#!/usr/bin/env python
# load_probe.py — carrega nossa DLL no alvo SEM CreateRemoteThread/APC:
# hijack de 1 thread existente (win32u preferida) -> stub chama LoadLibraryW(path) em pilha scratch
# -> poll do module list -> suspende e RESTAURA o contexto original.
import ctypes, ctypes.wintypes as w, json, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
CTX_FULL = 0x0010000B; CTX_SIZE = 1232

class THREADENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('cntUsage', w.DWORD), ('th32ThreadID', w.DWORD),
                ('th32OwnerProcessID', w.DWORD), ('tpBasePri', ctypes.c_long),
                ('tpDeltaPri', ctypes.c_long), ('dwFlags', w.DWORD)]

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

def threads(pid):
    snap = k32.CreateToolhelp32Snapshot(0x4, 0)
    te = THREADENTRY32(); te.dwSize = ctypes.sizeof(te); out = []
    ok = k32.Thread32First(w.HANDLE(snap), ctypes.byref(te))
    while ok:
        if te.th32OwnerProcessID == pid: out.append(te.th32ThreadID)
        ok = k32.Thread32Next(w.HANDLE(snap), ctypes.byref(te))
    k32.CloseHandle(w.HANDLE(snap)); return out

def mod_of(mods, va):
    for n, b, s in mods:
        if b <= va < b + s: return n
    return '?'

def ctx_of(h):
    buf = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memset(buf, 0, CTX_SIZE)
    ctypes.cast(buf, ctypes.POINTER(w.DWORD))[0x30 // 4] = CTX_FULL
    if not k32.GetThreadContext(w.HANDLE(h), ctypes.byref(buf)): return None
    return bytes(buf)

def rva_of_local(dll, fn):
    k32.GetModuleHandleA.restype = ctypes.c_void_p
    k32.GetProcAddress.restype = ctypes.c_void_p
    k32.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    h = k32.GetModuleHandleA(dll.encode())
    if not h: return None
    a = k32.GetProcAddress(w.HMODULE(h), fn.encode())
    if not a: return None
    return (a - h) & 0xFFFFFFFF

def run(pid, dll_path, wait_ms=5000, prio=('win32u.dll', 'robloxplayerbeta.dll', 'ntdll.dll'), max_tries=3):
    out = {'pid': pid, 'dll': dll_path, 'tentativas': []}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    HP = w.HANDLE(hp)
    k32.VirtualAllocEx.restype = ctypes.c_void_p
    k32.VirtualAllocEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
    try:
        base = k32.VirtualAllocEx(HP, None, 0x2000, 0x3000, 0x40)
        if not base: out['error'] = 'VirtualAllocEx'; out['err'] = ctypes.get_last_error(); return out
        path_va = base + 0x100
        scratch_top = base + 0x1F00
        pw = dll_path.encode('utf-16-le') + b'\x00\x00'
        wr = ctypes.c_size_t(0)
        k32.WriteProcessMemory(HP, ctypes.c_void_p(path_va), pw, len(pw), ctypes.byref(wr))
        # kernel32!LoadLibraryW no alvo = base_k32_alvo + RVA local
        kb_t = None
        for n, b, s in modules(pid):
            if n == 'kernel32.dll': kb_t = b
        rva = rva_of_local('kernel32.dll', 'LoadLibraryW')
        ll_va = (kb_t + rva) & 0xFFFFFFFFFFFFFFFF
        stub = (b'\x48\x83\xEC\x20' + b'\x48\xB9' + path_va.to_bytes(8, 'little') +
                b'\x48\xB8' + ll_va.to_bytes(8, 'little') + b'\xFF\xD0' + b'\xEB\xFE')
        k32.WriteProcessMemory(HP, ctypes.c_void_p(base), stub, len(stub), ctypes.byref(wr))
        k32.FlushInstructionCache(HP, ctypes.c_void_p(base), len(stub))
        out.update({'page': '0x%X' % base, 'path_va': '0x%X' % path_va,
                    'loadlibrary_va': '0x%X' % ll_va, 'k32_base': '0x%X' % kb_t, 'stub_bytes': len(stub)})
        mods = modules(pid); tids = threads(pid)
        cand = []
        for want in prio:
            for tid in tids:
                h = k32.OpenThread(0x1FFFFF, False, tid)
                if not h: continue
                c = ctx_of(h)
                if not c:
                    k32.CloseHandle(w.HANDLE(h)); continue
                rip = ctypes.c_uint64.from_address(ctypes.addressof((ctypes.c_ubyte * CTX_SIZE).from_buffer_copy(c)) + 0xF8).value
                m = mod_of(mods, rip)
                if want.lower() in m:
                    cand.append((tid, h, rip, m))
                else:
                    k32.CloseHandle(w.HANDLE(h))
        out['candidatas'] = len(cand)
        loaded = None
        for tid, h, rip0, m in cand[:max_tries]:
            rec = {'tid': tid, 'mod': m, 'rip_antes': '0x%X' % rip0}
            c0 = ctx_of(h)
            if not c0: rec['erro'] = 'ctx'; out['tentativas'].append(rec); k32.CloseHandle(w.HANDLE(h)); continue
            sc = k32.SuspendThread(w.HANDLE(h)); rec['suspend_prev'] = sc
            if sc == 0xFFFFFFFF:
                rec['erro'] = 'suspend'; out['tentativas'].append(rec); k32.CloseHandle(w.HANDLE(h)); continue
            nc = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memmove(nc, c0, CTX_SIZE)
            ctypes.c_uint64.from_address(ctypes.addressof(nc) + 0xF8).value = base        # Rip = stub
            ctypes.c_uint64.from_address(ctypes.addressof(nc) + 0x98).value = scratch_top  # Rsp scratch
            ok = k32.SetThreadContext(w.HANDLE(h), ctypes.byref(nc)); rec['set'] = bool(ok)
            k32.ResumeThread(w.HANDLE(h))
            t0 = time.time(); found = None
            while (time.time() - t0) * 1000 < wait_ms:
                for n, b, s in modules(pid):
                    if 'hvlab_load' in n:
                        found = {'module': n, 'base': '0x%X' % b, 'size': s, 'ms': int((time.time() - t0) * 1000)}
                        break
                if found: break
                time.sleep(0.02)
            ev = k32.OpenEventA(0x00100000, False, ('hvlab_load_%d' % pid).encode())
            rec['evento'] = bool(ev)
            if ev: k32.CloseHandle(w.HANDLE(ev))
            rec['modulo'] = found
            # restaurar sempre
            sc1 = k32.SuspendThread(w.HANDLE(h))
            if sc1 != 0xFFFFFFFF:
                orig = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memmove(orig, c0, CTX_SIZE)
                rec['restore'] = bool(k32.SetThreadContext(w.HANDLE(h), ctypes.byref(orig)))
                k32.ResumeThread(w.HANDLE(h))
            k32.CloseHandle(w.HANDLE(h))
            out['tentativas'].append(rec)
            if found: loaded = rec; break
        out['carregado'] = loaded
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
    finally:
        k32.CloseHandle(HP)
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); dll = sys.argv[2]
    prio = tuple(sys.argv[3].split(',')) if len(sys.argv) > 3 else ('win32u.dll', 'robloxplayerbeta.dll', 'ntdll.dll')
    print(json.dumps(run(pid, dll, prio=prio), ensure_ascii=False))