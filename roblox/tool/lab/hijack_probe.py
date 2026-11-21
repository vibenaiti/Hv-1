#!/usr/bin/env python
# hijack_probe.py — P2 sem driver: redireciona Rip de UMA thread existente para um stub nosso
# (escreve marcador e gira), confirma o marcador por ReadProcessMemory, e RESTAURA o contexto salvo.
# Nao cria thread, nao usa APC, nao toca kernel. Stub nao usa a pilha e so altera RAX/RDX (restaurados).
import ctypes, ctypes.wintypes as w, json, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
CTX_FULL = 0x0010000B
CTX_SIZE = 1232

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
    if not snap or snap == w.HANDLE(-1).value:
        return []
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me)); out = []
    while ok:
        out.append((me.szModule.lower(), int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF, int(me.modBaseSize)))
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap))
    return out

def threads(pid):
    snap = k32.CreateToolhelp32Snapshot(0x4, 0)
    if not snap or snap == w.HANDLE(-1).value:
        return []
    te = THREADENTRY32(); te.dwSize = ctypes.sizeof(te)
    ok = k32.Thread32First(w.HANDLE(snap), ctypes.byref(te)); out = []
    while ok:
        if te.th32OwnerProcessID == pid:
            out.append(te.th32ThreadID)
        ok = k32.Thread32Next(w.HANDLE(snap), ctypes.byref(te))
    k32.CloseHandle(w.HANDLE(snap))
    return out

def module_of(mods, va):
    for name, base, size in mods:
        if base <= va < base + size:
            return name
    return None

def build_stub(marker_va):
    # mov rax, imm64 ; mov edx, 0x12345678 ; mov [rax], edx ; jmp $
    return (b'\x48\xB8' + marker_va.to_bytes(8, 'little') +
            b'\xBA\x78\x56\x34\x12' + b'\x89\x10' + b'\xEB\xFE')

def run(pid, image_name, wait_ms=2000, prefer='ntdll'):
    out = {'pid': pid, 'image': image_name}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp:
        out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    HP = w.HANDLE(hp)
    try:
        k32.VirtualAllocEx.restype = ctypes.c_void_p
        k32.VirtualAllocEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
        base = k32.VirtualAllocEx(HP, None, 0x2000, 0x3000, 0x40)
        out['page'] = ('0x%X' % base) if base else None
        if not base:
            out['error'] = 'VirtualAllocEx'; out['err'] = ctypes.get_last_error(); return out
        marker = base + 0x1000
        stub = build_stub(marker)
        wr = ctypes.c_size_t(0)
        k32.WriteProcessMemory(HP, ctypes.c_void_p(base), stub, len(stub), ctypes.byref(wr))
        k32.FlushInstructionCache(HP, ctypes.c_void_p(base), len(stub))
        mods = modules(pid)
        out['marker'] = '0x%X' % marker
        out['stub_bytes'] = len(stub)
        # escolher thread: Rip dentro do modulo preferido (ntdll = esperando syscall)
        cand = None
        for tid in threads(pid):
            h = k32.OpenThread(0x1FFFFF, False, tid)
            if not h:
                continue
            buf = (ctypes.c_ubyte * CTX_SIZE)()
            ctypes.memset(buf, 0, CTX_SIZE)
            ctypes.cast(buf, ctypes.POINTER(w.DWORD))[0x30 // 4] = CTX_FULL
            if not k32.GetThreadContext(w.HANDLE(h), ctypes.byref(buf)):
                k32.CloseHandle(w.HANDLE(h)); continue
            rip = ctypes.c_uint64.from_address(ctypes.addressof(buf) + 0xF8).value
            mod = module_of(mods, rip) or '?'
            if prefer in mod:
                cand = {'tid': tid, 'h': h, 'ctx': bytes(buf), 'rip': rip, 'mod': mod}
                break
            k32.CloseHandle(w.HANDLE(h))
        if not cand:
            out['error'] = 'NENHUMA_THREAD_EM_' + prefer.upper(); return out
        out['thread'] = {'tid': cand['tid'], 'rip_antes': '0x%X' % cand['rip'], 'mod': cand['mod']}
        h = cand['h']
        try:
            sc0 = k32.SuspendThread(w.HANDLE(h))
            out['suspend_prev'] = sc0
            if sc0 == 0xFFFFFFFF:
                out['error'] = 'SuspendThread'; out['err'] = ctypes.get_last_error(); return out
            # confirma o contexto salvo com o thread parado
            cur = (ctypes.c_ubyte * CTX_SIZE)()
            ctypes.memmove(cur, cand['ctx'], CTX_SIZE)
            ok_get = k32.GetThreadContext(w.HANDLE(h), ctypes.byref(cur))
            out['get_ctx_parado'] = bool(ok_get)
            # novo contexto: so' Rip
            newctx = (ctypes.c_ubyte * CTX_SIZE)()
            ctypes.memmove(newctx, cand['ctx'], CTX_SIZE)
            ctypes.c_uint64.from_address(ctypes.addressof(newctx) + 0xF8).value = base
            ok_set = k32.SetThreadContext(w.HANDLE(h), ctypes.byref(newctx))
            out['set_ctx'] = bool(ok_set)
            out['set_err'] = None if ok_set else ctypes.get_last_error()
            if not ok_set:
                k32.ResumeThread(w.HANDLE(h)); return out
            k32.ResumeThread(w.HANDLE(h))
            t0 = time.time()
            seen = None
            buf = (ctypes.c_ulong * 1)()
            read = ctypes.c_size_t(0)
            while (time.time() - t0) * 1000 < wait_ms:
                okr = k32.ReadProcessMemory(HP, ctypes.c_void_p(marker), buf, 4, ctypes.byref(read))
                if okr and buf[0] == 0x12345678:
                    seen = int((time.time() - t0) * 1000)
                    break
                time.sleep(0.02)
            out['marker_lido'] = ('0x%X' % buf[0]) if seen is not None else None
            out['ms_ate_marcador'] = seen
            # restaurar SEMPRE
            if seen is None:
                sc1 = k32.SuspendThread(w.HANDLE(h))
                out['suspend_antes_restore'] = sc1
                if sc1 != 0xFFFFFFFF:
                    orig = (ctypes.c_ubyte * CTX_SIZE)()
                    ctypes.memmove(orig, cand['ctx'], CTX_SIZE)
                    out['restore_set'] = bool(k32.SetThreadContext(w.HANDLE(h), ctypes.byref(orig)))
                    k32.ResumeThread(w.HANDLE(h))
            else:
                sc1 = k32.SuspendThread(w.HANDLE(h))
                out['suspend_antes_restore'] = sc1
                if sc1 != 0xFFFFFFFF:
                    orig = (ctypes.c_ubyte * CTX_SIZE)()
                    ctypes.memmove(orig, cand['ctx'], CTX_SIZE)
                    out['restore_set'] = bool(k32.SetThreadContext(w.HANDLE(h), ctypes.byref(orig)))
                    k32.ResumeThread(w.HANDLE(h))
            time.sleep(0.1)
            # confere Rip de volta
            buf2 = (ctypes.c_ubyte * CTX_SIZE)()
            ctypes.memset(buf2, 0, CTX_SIZE)
            ctypes.cast(buf2, ctypes.POINTER(w.DWORD))[0x30 // 4] = CTX_FULL
            sc2 = k32.SuspendThread(w.HANDLE(h))
            if sc2 != 0xFFFFFFFF:
                if k32.GetThreadContext(w.HANDLE(h), ctypes.byref(buf2)):
                    rip2 = ctypes.c_uint64.from_address(ctypes.addressof(buf2) + 0xF8).value
                    out['rip_depois'] = '0x%X' % rip2
                    out['rip_restaurado'] = (rip2 == cand['rip']) or (module_of(mods, rip2) is not None)
                k32.ResumeThread(w.HANDLE(h))
        finally:
            k32.CloseHandle(w.HANDLE(h))
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
    finally:
        k32.CloseHandle(HP)
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); img = sys.argv[2] if len(sys.argv) > 2 else 'x.exe'
    print(json.dumps(run(pid, img), ensure_ascii=False))