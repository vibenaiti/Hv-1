#!/usr/bin/env python
# hook_probe.py — E2.0: UMA chamada por execucao (VirtualQuery OU ReadProcessMemory) a partir do
# carrier, para isolar o que mata o cliente. Uma variavel por run: which=vq | rpm.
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

def build(marker1, marker2, arg, payload_va, stolen, back, stub_va):
    s = b'\x49\xBB' + marker1.to_bytes(8, 'little')
    s += b'\xBA' + MARK.to_bytes(4, 'little')
    s += b'\x41\x89\x13'
    s += b'\x51\x52' + b'\x41\x50\x41\x51'
    s += b'\x48\x83\xEC\x08'
    s += b'\x48\xB9' + arg.to_bytes(8, 'little')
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

def run(pid, entry, page, which='vq', watch_s=60, poll_s=10):
    global PENDING
    out = {'pid': pid, 'entry': '0x%X' % entry, 'page': '0x%X' % page, 'which': which}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; return out
    h = hp
    try:
        orig = read(h, entry, STEAL)
        out['bytes_antes'] = orig.hex() if orig else None
        if not orig or orig[:3] != b'\x4c\x8b\xd1' or orig[3] != 0xB8:
            out['error'] = 'PROLOGO_NAO_E_STUB'; return out
        exp = 'HvProbeVQ' if which == 'vq' else 'HvProbeRPM'
        info = blob_parse('C:/hv/lab/hvprobe.dll', exp)
        with open('C:/hv/lab/hvprobe.dll', 'rb') as f:
            raw = f.read()
        blob = raw[info['file_off']:info['file_off'] + 256]
        out['export'] = exp; out['blob_len'] = len(blob)
        kb = next((b for n, b in mods(pid) if n == 'kernel32.dll'), None)
        lb = k32.GetModuleHandleA(b'kernel32.dll')
        vq = kb + ((k32.GetProcAddress(w.HMODULE(lb), b'VirtualQuery') - lb) & 0xFFFFFFFF)
        rpm = kb + ((k32.GetProcAddress(w.HMODULE(lb), b'ReadProcessMemory') - lb) & 0xFFFFFFFF)
        out['vq_va'] = '0x%X' % vq; out['rpm_va'] = '0x%X' % rpm
        probe_page = k32.VirtualAllocEx(ctypes.c_void_p(h), None, 0x1000, 0x3000, 0x04)
        if not probe_page: out['error'] = 'ALLOC'; return out
        target = 0x7FFEBCFA1000   # win32u .text: legivel e estavel no boot
        pc = bytearray(0x60)
        struct.pack_into('<QQQQ', pc, 0x00, vq, rpm, 0xFFFFFFFFFFFFFFFF, target)
        if not write(h, probe_page, bytes(pc)): out['error'] = 'WRITE_PROBE'; return out
        payload_va = page + 0xA00
        stub_va = page + 0x800
        if not write(h, payload_va, blob): out['error'] = 'WRITE_PAYLOAD'; return out
        st = build(page + 0x600, page + 0x640, probe_page, payload_va, orig, entry + STEAL, stub_va)
        out['stub_len'] = len(st)
        ok_s, old_s = prot(h, stub_va, 0x40)
        ok_e, old_e = prot(h, entry, 0x40)
        out['prot'] = {'stub_ok': ok_s, 'entry_ok': ok_e}
        if not (ok_s and ok_e): out['error'] = 'VIRTUALPROTECT'; return out
        if not write(h, stub_va, st): out['error'] = 'WRITE_STUB'; return out
        patch = b'\xE9' + rel32(entry + 5, stub_va) + b'\x90' * (STEAL - 5)
        if not write(h, entry, patch): out['error'] = 'WRITE_PATCH'; return out
        PENDING = {'pid': pid, 'entry': entry, 'orig': orig}
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        t0 = time.time(); last = None
        while (time.time() - t0) < poll_s:
            time.sleep(0.2)
            b = read(h, probe_page, 0x60)
            if not b: break
            calls = struct.unpack_from('<Q', b, 0x20)[0]
            last = {'calls': calls,
                    'vq_result': struct.unpack_from('<Q', b, 0x28)[0],
                    'vq_state': '0x%X' % struct.unpack_from('<Q', b, 0x30)[0],
                    'vq_protect': '0x%X' % struct.unpack_from('<Q', b, 0x38)[0],
                    'rpm_ok': struct.unpack_from('<Q', b, 0x48)[0],
                    'rpm_nread': struct.unpack_from('<Q', b, 0x50)[0],
                    'rpm_value': '0x%X' % struct.unpack_from('<Q', b, 0x58)[0]}
            if calls > 0: break
        out['probe'] = last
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
    which = sys.argv[4] if len(sys.argv) > 4 else 'vq'
    watch = int(sys.argv[5]) if len(sys.argv) > 5 else 60
    try:
        print(json.dumps(run(pid, entry, page, which, watch), ensure_ascii=False))
    finally:
        if PENDING:
            hh = k32.OpenProcess(0x1F0FFF, False, PENDING['pid'])
            if hh:
                got = ctypes.c_size_t(0)
                ok = k32.WriteProcessMemory(ctypes.c_void_p(hh), ctypes.c_void_p(PENDING['entry']),
                                            PENDING['orig'], len(PENDING['orig']), ctypes.byref(got))
                print(json.dumps({'RESTORE_APOS_EXCECAO': bool(ok)}))
                k32.CloseHandle(ctypes.c_void_p(hh))