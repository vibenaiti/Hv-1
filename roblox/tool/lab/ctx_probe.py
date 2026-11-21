#!/usr/bin/env python
# ctx_probe.py — mede se da' para controlar contexto de thread do alvo por USER-MODE
# (OpenThread THREAD_ALL_ACCESS -> SuspendThread -> GetThreadContext -> SetThreadContext identico -> Resume).
# NAO altera Rip. Serve para decidir a primitiva P2 sem driver e sem kdnet.
import ctypes, ctypes.wintypes as w, json, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)

class THREADENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('cntUsage', w.DWORD), ('th32ThreadID', w.DWORD),
                ('th32OwnerProcessID', w.DWORD), ('tpBasePri', ctypes.c_long),
                ('tpDeltaPri', ctypes.c_long), ('dwFlags', w.DWORD)]

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

CTX_FULL = 0x0010000B
CTX_SIZE = 1232

def main_module(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    if not snap or snap == w.HANDLE(-1).value:
        return None
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me)); out = None
    while ok:
        if me.szModule.lower() == name.lower():
            out = (int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF, int(me.modBaseSize))
            break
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

def probe(pid, imgname, sample=4):
    img = main_module(pid, imgname)
    tids = threads(pid)
    r = {'pid': pid, 'threads': len(tids), 'img': ('0x%X+0x%X' % img) if img else None, 'sample': []}
    rights_ok = 0; suspended = 0; ctx_ok = 0; set_ok = 0
    for tid in tids[:sample]:
        h = k32.OpenThread(0x1FFFFF, False, tid)
        e_open = ctypes.get_last_error()
        rec = {'tid': tid, 'open_all': bool(h), 'open_err': e_open}
        if h:
            rights_ok += 1
            sc = k32.SuspendThread(w.HANDLE(h))
            rec['suspend_prev'] = sc
            if sc != 0xFFFFFFFF:
                suspended += 1
                buf = (ctypes.c_ubyte * CTX_SIZE)()
                ctypes.memset(buf, 0, CTX_SIZE)
                ctypes.cast(buf, ctypes.POINTER(w.DWORD))[0x30 // 4] = CTX_FULL
                okg = k32.GetThreadContext(w.HANDLE(h), ctypes.byref(buf))
                rec['get_ctx'] = bool(okg); rec['get_err'] = None if okg else ctypes.get_last_error()
                if okg:
                    ctx_ok += 1
                    base = ctypes.addressof(buf)
                    rip = ctypes.c_uint64.from_address(base + 0xF8).value
                    rsp = ctypes.c_uint64.from_address(base + 0x98).value
                    rec['rip'] = '0x%X' % rip
                    rec['rsp'] = '0x%X' % rsp
                    rec['rip_in_img'] = bool(img and img[0] <= rip < img[0] + img[1])
                    oks = k32.SetThreadContext(w.HANDLE(h), ctypes.byref(buf))  # no-op: mesmo contexto
                    rec['set_ctx_identico'] = bool(oks)
                    rec['set_err'] = None if oks else ctypes.get_last_error()
                    if oks:
                        set_ok += 1
                k32.ResumeThread(w.HANDLE(h))
            k32.CloseHandle(w.HANDLE(h))
        r['sample'].append(rec)
    r['n_open_all'] = rights_ok; r['n_suspended'] = suspended; r['n_ctx'] = ctx_ok; r['n_set'] = set_ok
    return r

if __name__ == '__main__':
    pid = int(sys.argv[1]); img = sys.argv[2] if len(sys.argv) > 2 else 'RobloxPlayerBeta.exe'
    print(json.dumps(probe(pid, img), ensure_ascii=False))