#!/usr/bin/env python
# mitigate_probe.py — F1 da ORDEM v1.62.
# (a) GetProcessMitigationPolicy em DEP/ASLR/ACG/StrictHandle/SyscallDisable/ExtPoint/CFG/Signature/
#     Font/ImageLoad/RedirectionTrust/ShadowStack.
# (b) Discriminador: NtCreateThreadEx com start em ENDERECO DE IMAGEM (kernel32!Sleep) vs start na
#     NOSSA pagina (stub mov rax,42; ret). Nao usa APC, nao injeta DLL, nao toca driver.
# Saida: JSON de uma linha por pid. Exit 0 se mediu todos.
import ctypes, ctypes.wintypes as w, json, os, subprocess, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
ntdll = ctypes.WinDLL('ntdll', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)

POLICIES = [
    (0, 'DEP'), (1, 'ASLR'), (2, 'DynamicCode'), (3, 'StrictHandle'), (4, 'SystemCallDisable'),
    (5, 'MitigationOptionsMask'), (6, 'ExtensionPointDisable'), (7, 'CFG'), (8, 'Signature'),
    (9, 'FontDisable'), (10, 'ImageLoad'), (11, 'RedirectionTrust'), (12, 'UserShadowStack'),
]
# bits que importam (nome, bit) por politica
BITS = {
    'DEP': [('enable', 0), ('atl_thunk_emulation_disabled', 1)],
    'ASLR': [('bottom_up', 0), ('high_entropy', 1), ('force_relocate', 2)],
    'DynamicCode': [('prohibit_dynamic_code(ACG)', 0), ('allow_thread_opt_out', 1), ('allow_remote_downgrade', 2)],
    'StrictHandle': [('raise_on_invalid', 0), ('permanent', 1)],
    'SystemCallDisable': [('disable_win32k', 0), ('audit', 1)],
    'ExtensionPointDisable': [('disable_extension_points', 0)],
    'CFG': [('enable', 0), ('export_suppression', 1), ('strict', 2)],
    'Signature': [('microsoft_signed_only(CIG)', 0), ('store_signed_only', 1), ('audit', 2)],
    'FontDisable': [('disable_non_system_fonts', 0)],
    'ImageLoad': [('no_remote_images', 0), ('no_low_il_images', 1), ('prefer_system32', 2)],
    'RedirectionTrust': [('enforce', 0), ('audit', 1)],
    'UserShadowStack': [('enable', 0), ('audit', 1), ('strict', 2)],
}

def openproc(pid, access):
    h = k32.OpenProcess(access, False, pid)
    return (h, ctypes.get_last_error()) if h else (None, ctypes.get_last_error())

def policies(pid):
    h, err = openproc(pid, 0x1F0FFF)        # handle completo: DEP exige mais que QLI
    if not h:
        h, err = openproc(pid, 0x1000)      # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        h, err = openproc(pid, 0x0400)      # PROCESS_QUERY_INFORMATION
    if not h:
        return {'ok': False, 'error': 'OpenProcess', 'err': err}
    out = {}
    try:
        for idx, name in POLICIES:
            buf = (ctypes.c_ubyte * 8)()
            rc = k32.GetProcessMitigationPolicy(w.HANDLE(h), ctypes.c_int(idx), ctypes.byref(buf), ctypes.c_size_t(8))
            if not rc:
                e = ctypes.get_last_error()
                buf4 = (ctypes.c_ubyte * 4)()
                rc = k32.GetProcessMitigationPolicy(w.HANDLE(h), ctypes.c_int(idx), ctypes.byref(buf4), ctypes.c_size_t(4))
                if not rc:
                    out[name] = {'rc': 0, 'err': e}
                    continue
                raw = int.from_bytes(bytes(buf4), 'little')
            else:
                raw = int.from_bytes(bytes(buf), 'little')
            bits = {}
            for bn, bit in BITS.get(name, []):
                bits[bn] = bool((raw >> bit) & 1)
            out[name] = {'mask': '0x%X' % raw, 'bits': bits}
    finally:
        k32.CloseHandle(w.HANDLE(h))
    return {'ok': True, 'policies': out}

# ---- discriminador -------------------------------------------------------
NtCreateThreadEx = ntdll.NtCreateThreadEx
NtCreateThreadEx.restype = ctypes.c_long
NtCreateThreadEx.argtypes = [ctypes.POINTER(w.HANDLE), w.DWORD, ctypes.c_void_p, w.HANDLE,
                             ctypes.c_void_p, ctypes.c_void_p, w.ULONG, ctypes.c_size_t,
                             ctypes.c_size_t, ctypes.c_size_t, ctypes.c_void_p]

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

def mod_base(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    if snap == w.HANDLE(-1).value or not snap:
        return None
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me))
    base = None
    while ok:
        if me.szModule.lower() == name.lower():
            base = int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF
            break
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap))
    return base

STATUS = {0: 'STATUS_SUCCESS', 0xC000071C: 'STATUS_INVALID_THREAD', 0xC0000604: 'STATUS_DYNAMIC_CODE_BLOCKED',
          0xC0000022: 'STATUS_ACCESS_DENIED', 0xC000010A: 'STATUS_PROCESS_IS_TERMINATING'}

def discriminate(pid, arms=('page', 'image')):
    r = {'pid': pid, 'arms': list(arms)}
    h, err = openproc(pid, 0x1F0FFF)
    r['open_all_access'] = bool(h)
    r['open_err'] = err
    if not h:
        h, err = openproc(pid, 0x0A00)  # QUERY|VM_OPERATION... apenas para alocar? nao: 0x0A00 = VM_OP|VM_WRITE sem create_thread
        r['open_alt'] = bool(h); r['open_alt_err'] = err
        if not h:
            return r
    HP = w.HANDLE(h)
    try:
        # 1) alocacao RWX (ACG bloqueia)
        k32.VirtualAllocEx.restype = ctypes.c_void_p
        k32.VirtualAllocEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
        page = k32.VirtualAllocEx(HP, None, 0x1000, 0x3000, 0x40)
        r['alloc_rwx'] = ('0x%X' % page) if page else None
        r['alloc_err'] = None if page else ctypes.get_last_error()
        stub = b'\x48\xC7\xC0\x2A\x00\x00\x00\xC3'   # mov rax,42 ; ret
        written = ctypes.c_size_t(0)
        if page:
            okw = k32.WriteProcessMemory(HP, ctypes.c_void_p(page), stub, len(stub), ctypes.byref(written))
            r['write_stub'] = bool(okw); r['write_err'] = None if okw else ctypes.get_last_error()
        # 2) start em IMAGEM: kernel32!Sleep do proprio alvo
        kb_t = mod_base(pid, 'kernel32.dll')
        kb_l = mod_base(os.getpid(), 'kernel32.dll')
        sleep_l = ctypes.cast(k32.GetProcAddress(w.HMODULE(kb_l), b'Sleep'), ctypes.c_void_p).value
        rva_sleep = ((sleep_l - kb_l) & 0xFFFFFFFF) if (kb_l and sleep_l) else None
        start_img = ((kb_t + rva_sleep) & 0xFFFFFFFFFFFFFFFF) if (kb_t and rva_sleep) else None
        r['kernel32_base_target'] = ('0x%X' % kb_t) if kb_t else None
        r['sleep_rva'] = ('0x%X' % rva_sleep) if rva_sleep else None
        r['start_image'] = ('0x%X' % start_img) if start_img else None
        # 3) start na nossa pagina
        r['start_page'] = ('0x%X' % page) if page else None
        arms_list = []
        if 'page' in arms:
            arms_list.append(('thread_page', page, 0))
        if 'image' in arms:
            arms_list.append(('thread_image', start_img, 0))
        for label, start, param in arms_list:
            if not start:
                r[label] = {'ok': False, 'error': 'sem_start'}
                continue
            th = w.HANDLE(0)
            st = NtCreateThreadEx(ctypes.byref(th), 0x1FFFFF, None, HP, ctypes.c_void_p(start),
                                  ctypes.c_void_p(param), 0, 0, 0, 0, None)
            st_u = st & 0xFFFFFFFF
            rec = {'status': '0x%08X' % st_u, 'name': STATUS.get(st_u, '?')}
            if st == 0 and th:
                k32.WaitForSingleObject(th, 2000)
                ec = w.DWORD(0)
                k32.GetExitCodeThread(th, ctypes.byref(ec))
                rec['exit_code'] = '0x%X' % ec.value
                k32.CloseHandle(th)
            r[label] = rec
    finally:
        k32.CloseHandle(HP)
    return r

def pid_of(name):
    out = subprocess.run(['tasklist', '/fo', 'csv', '/nh'], capture_output=True, text=True).stdout
    for line in out.splitlines():
        p = [x.strip('"') for x in line.split('","')]
        if p and p[0].lower() == name.lower():
            return int(p[1].strip('"'))
    return None

if __name__ == '__main__':
    mode = sys.argv[1]
    pids = [int(x) for x in sys.argv[2:]]
    for pid in pids:
        rec = {'pid': pid}
        if mode in ('policies', 'all'):
            rec['policies'] = policies(pid)
        if mode in ('disc', 'all'):
            rec['discriminator'] = discriminate(pid)
        if mode in ('page', 'image'):
            rec['discriminator'] = discriminate(pid, arms=(mode,))
        print(json.dumps(rec, ensure_ascii=False))