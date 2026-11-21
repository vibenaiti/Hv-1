#!/usr/bin/env python
# hook_scan.py — E2.2: varredura do lua_State IN-PROCESS via o carrier do E1.
# O hook (win32u!NtUserGetMessage -> stub em .data) chama HvScan(ctx) a cada mensagem do pump.
# HvScan caminha o espaco de endereco do PROPRIO cliente com VirtualQuery (passada por ponteiro no
# ctx), respeita guard/no-access, e guarda cursor/candidatos/histograma no ctx (pagina RW nossa).
import ctypes, ctypes.wintypes as w, json, struct, sys, time
sys.path.insert(0, 'C:/hv/lab')
from blob_export import parse as blob_parse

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
k32.GetModuleHandleA.restype = ctypes.c_void_p
k32.GetProcAddress.restype = ctypes.c_void_p
k32.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_char_p]

MARK = 0x12345678
STEAL = 8
PENDING = None

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', w.DWORD), ('th32ModuleID', w.DWORD), ('th32ProcessID', w.DWORD),
                ('GlblcntUsage', w.DWORD), ('ProccntUsage', w.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', w.DWORD), ('hModule', w.HMODULE), ('szModule', w.WCHAR * 256),
                ('szExePath', w.WCHAR * 260)]

def mods(pid):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me); out = []
    ok = k32.Module32FirstW(w.HANDLE(snap), ctypes.byref(me))
    while ok:
        out.append((me.szModule.lower(), int(me.modBaseAddr or 0) & 0xFFFFFFFFFFFFFFFF))
        ok = k32.Module32NextW(w.HANDLE(snap), ctypes.byref(me))
    k32.CloseHandle(w.HANDLE(snap)); return out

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

def build(marker1, marker2, ctx, payload_va, stolen, back, stub_va):
    s = b'\x49\xBB' + marker1.to_bytes(8, 'little')
    s += b'\xBA' + MARK.to_bytes(4, 'little')
    s += b'\x41\x89\x13'
    s += b'\x51\x52' + b'\x41\x50\x41\x51'      # push rcx/rdx/r8/r9
    s += b'\x48\x83\xEC\x08'
    s += b'\x48\xB9' + ctx.to_bytes(8, 'little')
    s += b'\x48\xB8' + payload_va.to_bytes(8, 'little')
    s += b'\xFF\xD0'
    s += b'\x48\x83\xC4\x08'
    s += b'\x49\xBB' + marker2.to_bytes(8, 'little')
    s += b'\x49\x89\x03'
    s += b'\x41\x59\x41\x58' + b'\x5A\x59'
    s += stolen
    off = len(s)
    s += b'\xE9' + rel32(stub_va + off + 5, back)
    return s

def ctx_read(h, ctx):
    raw = read(h, ctx, 0x2B8)
    if not raw or len(raw) < 0x2B8: return None
    d = {}
    d['pVirtualQuery'] = '0x%X' % struct.unpack_from('<Q', raw, 0x00)[0]
    d['pReadProcessMemory'] = '0x%X' % struct.unpack_from('<Q', raw, 0x08)[0]
    d['cursor'] = '0x%X' % struct.unpack_from('<Q', raw, 0x18)[0]
    d['budget'] = struct.unpack_from('<Q', raw, 0x20)[0]
    d['done'] = struct.unpack_from('<Q', raw, 0x28)[0]
    d['scans'] = struct.unpack_from('<Q', raw, 0x30)[0]
    d['ncand'] = struct.unpack_from('<Q', raw, 0x38)[0]
    d['hist'] = list(struct.unpack_from('<8Q', raw, 0x40))
    d['cand'] = ['0x%X' % v for v in struct.unpack_from('<8Q', raw, 0x80) if v]
    d['bytes_read'] = struct.unpack_from('<Q', raw, 0x2A0)[0]
    d['last'] = {'base': '0x%X' % struct.unpack_from('<Q', raw, 0x280)[0],
                 'size': struct.unpack_from('<Q', raw, 0x288)[0],
                 'state': '0x%X' % struct.unpack_from('<Q', raw, 0x290)[0],
                 'protect': '0x%X' % struct.unpack_from('<Q', raw, 0x298)[0]}
    return d

def run(pid, entry, page, ctx_page, watch_s=120, budget=0x400000, poll_s=40):
    global PENDING
    out = {'pid': pid, 'entry': '0x%X' % entry, 'page': '0x%X' % page, 'ctx': '0x%X' % ctx_page}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; return out
    h = hp
    try:
        orig = read(h, entry, STEAL)
        out['bytes_antes'] = orig.hex() if orig else None
        if not orig or orig[:3] != b'\x4c\x8b\xd1' or orig[3] != 0xB8:
            out['error'] = 'PROLOGO_NAO_E_STUB'; return out
        info = blob_parse('C:/hv/lab/hvscan3.dll', 'HvScan')
        with open('C:/hv/lab/hvscan3.dll', 'rb') as f:
            dllraw = f.read()
        blob = dllraw[info['file_off']:info['file_off'] + 1024]
        out['blob_len'] = len(blob)
        kb_t = next((b for n, b in mods(pid) if n == 'kernel32.dll'), None)
        lb = k32.GetModuleHandleA(b'kernel32.dll')
        vq = k32.GetProcAddress(w.HMODULE(lb), b'VirtualQuery')
        vq_rva = (vq - lb) & 0xFFFFFFFF
        vq_va = kb_t + vq_rva
        rpm = k32.GetProcAddress(w.HMODULE(lb), b'ReadProcessMemory')
        rpm_va = kb_t + ((rpm - lb) & 0xFFFFFFFF)
        out['virtualquery_va'] = '0x%X' % vq_va
        out['readprocessmemory_va'] = '0x%X' % rpm_va
        # ctx zerado, com pVirtualQuery/cursor/budget
        ctx = bytearray(0x2B8)
        struct.pack_into('<QQQ', ctx, 0x00, vq_va, rpm_va, 0xFFFFFFFFFFFFFFFF)
        struct.pack_into('<Q', ctx, 0x18, 0x10000)
        struct.pack_into('<Q', ctx, 0x20, budget)
        struct.pack_into('<QQ', ctx, 0x2A8, ctx_page + 0x1000, 4096)   # buffer fora da pilha
        if not write(h, ctx_page, bytes(ctx)): out['error'] = 'WRITE_CTX'; return out
        marker1 = page + 0x600
        marker2 = page + 0x640
        payload_va = page + 0xA00   # 512 B de blob; nao pode sobrepor o stub em +0x800
        stub_va = page + 0x800
        if not write(h, payload_va, blob): out['error'] = 'WRITE_PAYLOAD'; return out
        st = build(marker1, marker2, ctx_page, payload_va, orig, entry + STEAL, stub_va)
        out['stub_len'] = len(st)
        ok_s, old_s = prot(h, stub_va, 0x40)
        ok_e, old_e = prot(h, entry, 0x40)
        out['prot'] = {'stub_ok': ok_s, 'entry_ok': ok_e, 'old_entry': old_e, 'old_stub': old_s}
        if not (ok_s and ok_e): out['error'] = 'VIRTUALPROTECT'; return out
        if not write(h, stub_va, st): out['error'] = 'WRITE_STUB'; return out
        patch = b'\xE9' + rel32(entry + 5, stub_va) + b'\x90' * (STEAL - 5)
        if not write(h, entry, patch): out['error'] = 'WRITE_PATCH'; return out
        PENDING = {'pid': pid, 'entry': entry, 'orig': orig}
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        # amostras do ctx enquanto o pump chama HvScan
        samples = []
        t0 = time.time(); last = None
        while (time.time() - t0) < poll_s:
            time.sleep(0.5)
            d = ctx_read(h, ctx_page)
            if not d: break
            last = d
            samples.append({'t': round(time.time() - t0, 1), 'scans': d['scans'], 'ncand': d['ncand'],
                            'cursor': d['cursor'], 'done': d['done']})
            if d['done']: break
        out['amostras'] = samples[-8:]
        out['ctx_final'] = last
        # restore
        out['restore_write'] = write(h, entry, orig)
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        out['bytes_depois'] = (read(h, entry, STEAL) or b'').hex()
        out['restaurado'] = out['bytes_depois'] == orig.hex()
        PENDING = None
        prot(h, entry, old_e); prot(h, stub_va, old_s)
        out['processo_vivo'] = bool(k32.OpenProcess(0x1000, False, pid))
        if watch_s:
            t1 = time.time(); alive = True
            while (time.time() - t1) < watch_s:
                time.sleep(10)
                alive = bool(k32.OpenProcess(0x1000, False, pid))
                if not alive: break
            out['vivo_no_fim'] = alive
    finally:
        k32.CloseHandle(ctypes.c_void_p(h))
    return out

if __name__ == '__main__':
    pid = int(sys.argv[1]); entry = int(sys.argv[2], 16); page = int(sys.argv[3], 16)
    watch = int(sys.argv[4]) if len(sys.argv) > 4 else 60
    poll = int(sys.argv[5]) if len(sys.argv) > 5 else 40
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    ctxb = k32.VirtualAllocEx(ctypes.c_void_p(hp), None, 0x2000, 0x3000, 0x04) if hp else None
    if not ctxb:
        print(json.dumps({'error': 'ALLOC_CTX', 'err': ctypes.get_last_error()})); sys.exit(1)
    try:
        print(json.dumps(run(pid, entry, page, ctxb, watch, poll_s=poll), ensure_ascii=False))
    finally:
        if PENDING:
            hh = k32.OpenProcess(0x1F0FFF, False, PENDING['pid'])
            if hh:
                got = ctypes.c_size_t(0)
                ok = k32.WriteProcessMemory(ctypes.c_void_p(hh), ctypes.c_void_p(PENDING['entry']),
                                            PENDING['orig'], len(PENDING['orig']), ctypes.byref(got))
                print(json.dumps({'RESTORE_APOS_EXCECAO': bool(ok)}))
                k32.CloseHandle(ctypes.c_void_p(hh))