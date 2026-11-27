#!/usr/bin/env python
# scan_threads.py — lista threads do alvo com Rip e modulo, por frequencia de modulo.
import ctypes, ctypes.wintypes as w, json, sys, collections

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

pid = int(sys.argv[1])
mods = modules(pid)
tids = threads(pid)
rows = []
for tid in tids:
    h = k32.OpenThread(0x1FFFFF, False, tid)
    if not h: continue
    buf = (ctypes.c_ubyte * CTX_SIZE)(); ctypes.memset(buf, 0, CTX_SIZE)
    ctypes.cast(buf, ctypes.POINTER(w.DWORD))[0x30 // 4] = CTX_FULL
    if k32.SuspendThread(w.HANDLE(h)) != 0xFFFFFFFF:
        if k32.GetThreadContext(w.HANDLE(h), ctypes.byref(buf)):
            rip = ctypes.c_uint64.from_address(ctypes.addressof(buf) + 0xF8).value
            rows.append({'tid': tid, 'rip': '0x%X' % rip, 'mod': mod_of(mods, rip)})
        k32.ResumeThread(w.HANDLE(h))
    k32.CloseHandle(w.HANDLE(h))
cnt = collections.Counter(r['mod'] for r in rows)
print(json.dumps({'pid': pid, 'threads': len(tids), 'lidos': len(rows), 'por_modulo': dict(cnt),
                  'amostra': rows[:12]}, ensure_ascii=False))