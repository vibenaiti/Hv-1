#!/usr/bin/env python
# hijack2.py — P2 user-mode: tenta threads em ordem de ATIVIDADE (modulo), uma por vez, com
# restauracao completa entre tentativas. Sucesso = marcador 0x12345678 lido de dentro do alvo.
import ctypes, ctypes.wintypes as w, json, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
CTX_FULL = 0x0010000B; CTX_SIZE = 1232
MARK = 0x12345678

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

def stub(marker_va):
    return (b'\x48\xB8' + marker_va.to_bytes(8, 'little') + b'\xBA'
            + MARK.to_bytes(4, 'little') + b'\x89\x10' + b'\xEB\xFE')

def main(pid, prio, wait_ms=3000, max_tries=4):
    out = {'pid': pid, 'prioridade': prio, 'tentativas': []}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    HP = w.HANDLE(hp)
    k32.VirtualAllocEx.restype = ctypes.c_void_p
    k32.VirtualAllocEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
    try:
        base = k32.VirtualAllocEx(HP, None, 0x2000, 0x3000, 0x40)
        if not base: out['error'] = 'VirtualAllocEx'; out['err'] = ctypes.get_last_error(); return out
        marker = base + 0x1000
        s = stub(marker)
        wr = ctypes.c_size_t(0)
        k32.WriteProcessMemory(HP, ctypes.c_void_p(base), s, len(s), ctypes.byref(wr))
        k32.FlushInstructionCache(HP, ctypes.c_void_p(base), len(s))
        out.update({'page': '0x%X' % base, 'marker': '0x%X' % marker, 'stub_bytes': len(s)})
        mods = modules(pid); tids = threads(pid)
        cand = []
        for want in prio:
            for tid in tids:
                h = k32.OpenThread(0x1FFFFF, False, tid)
                if not h: continue
                c = ctx_of(h)
                if c:
                    rip = ctypes.c_uint64.from_address(ctypes.addressof((ctypes.c_ubyte * CTX_SIZE).from_buffer_copy(c)) + 0xF8).value
                    m = mod_of(mods, rip)
                    if want.lower() in m:
                        cand.append((tid, h, rip, m))
                    else:
                        k32.CloseHandle(w.HANDLE(h))
                        continue
                else:
                    k32.CloseHandle(w.HANDLE(h))
        out['candidatas'] = [{'tid': t, 'rip': '0x%X' % r, 'mod': m} for t, h, r, m in cand]
        seen = None
        for tid, h, rip0, m in cand[:max_tries]:
            rec = {'tid': tid, 'mod': m, 'rip_antes': '0x%X' % rip0}
            c0 = ctx_of(h)
            if not c0: rec['erro'] = 'ctx'; out['tentativas'].append(rec); k32.CloseHandle(w.HANDLE(h)); continue
            # zera marcador
            z = (ctypes.c_ulong * 1)(0); w2 = ctypes.c_size_t(0)
            k32.WriteProcessMemory(HP, ctypes.c_void_p(marker), z, 4, ctypes.byref(w2))
            sc = k32.SuspendThread(w.HANDLE(h))
            rec['suspend_prev'] = sc
            if sc == 0xFFFFFFFF:
                rec['erro'] = 'suspend'; out['tentativas'].append(rec); k32.CloseHandle(w.HANDLE(h)); continue
            newc = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memmove(newc, c0, CTX_SIZE)
            ctypes.c_uint64.from_address(ctypes.addressof(newc) + 0xF8).value = base
            ok = k32.SetThreadContext(w.HANDLE(h), ctypes.byref(newc))
            rec['set'] = bool(ok)
            k32.ResumeThread(w.HANDLE(h))
            t0 = time.time(); got = None
            vb = (ctypes.c_ulong * 1)(0); rd = ctypes.c_size_t(0)
            while (time.time() - t0) * 1000 < wait_ms:
                if k32.ReadProcessMemory(HP, ctypes.c_void_p(marker), vb, 4, ctypes.byref(rd)) and vb[0] == MARK:
                    got = int((time.time() - t0) * 1000); break
                time.sleep(0.02)
            rec['marker'] = ('0x%X' % vb[0]) if got is not None else None
            rec['ms'] = got
            # restaurar sempre
            sc1 = k32.SuspendThread(w.HANDLE(h))
            if sc1 != 0xFFFFFFFF:
                orig = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memmove(orig, c0, CTX_SIZE)
                rec['restore'] = bool(k32.SetThreadContext(w.HANDLE(h), ctypes.byref(orig)))
                k32.ResumeThread(w.HANDLE(h))
            k32.CloseHandle(w.HANDLE(h))
            out['tentativas'].append(rec)
            if got is not None:
                seen = rec
                break
        out['sucesso'] = seen
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
        out['n_candidatas'] = len(cand)
    finally:
        k32.CloseHandle(HP)
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); prio = (sys.argv[2] if len(sys.argv) > 2 else 'robloxplayerbeta.dll,win32u.dll,ntdll.dll').split(',')
    print(json.dumps(main(pid, prio), ensure_ascii=False))