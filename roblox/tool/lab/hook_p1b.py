#!/usr/bin/env python
# hook_p1b.py — P1 adaptado ao medido: hook image-backed em win32u!NtUserPeekMessage.
# Motivo da troca: no cliente, ntdll e o EXE sao MEM_MAPPED (0x40000) e recusam VirtualProtectEx
# (erro 87); win32u e MEM_PRIVATE e aceita RWX. Stub fica no padding zerado de .data do MESMO
# modulo (RIP nunca sai de win32u) e o patch e um E9 rel32 de 5 B + 3 NOPs (8 B roubados).
# Restaura os 8 B por fora e verifica readback. Nao cria thread, nao toca contexto.
import ctypes, ctypes.wintypes as w, json, sys, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
u32 = ctypes.WinDLL('user32', use_last_error=True)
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
EXPECT = bytes.fromhex('4c8bd1b801100000')
PENDING = None   # {pid, entry, orig} enquanto o patch estiver ativo (restore garantido no caller)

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
    d = dst - src_next
    if not (-2**31 <= d < 2**31): raise ValueError('fora do alcance rel32')
    return d.to_bytes(4, 'little', signed=True)

def build_stub(marker_va, stolen, back_va, stub_va):
    s = b'\x49\xBB' + marker_va.to_bytes(8, 'little')      # mov r11, marker
    s += b'\xBA' + MARK.to_bytes(4, 'little')               # mov edx, 0x12345678
    s += b'\x41\x89\x13'                                    # mov [r11], edx
    s += stolen                                             # 8 B roubados
    # jmp back: E9 rel32 a partir do fim da instrucao
    off = len(s)
    s += b'\xE9' + rel32(stub_va + off + 5, back_va)
    return s

def run(pid, entry, stub_va, watch_s=0, wait_ms=5000, poke_class=None):
    global PENDING
    out = {'pid': pid, 'entry': '0x%X' % entry, 'stub_va': '0x%X' % stub_va, 'steal': STEAL}
    hp = k32.OpenProcess(0x1F0FFF, False, pid)
    if not hp: out['error'] = 'OpenProcess'; out['err'] = ctypes.get_last_error(); return out
    h = hp
    try:
        orig = read(h, entry, STEAL)
        out['bytes_antes'] = orig.hex() if orig else None
        # syscall stub: mov r10,rcx (4C 8B D1) + mov eax, imm32 (B8 ....)
        if not orig or orig[:3] != b'\x4c\x8b\xd1' or orig[3] != 0xB8 or orig[6:8] != b'\x00\x00':
            out['error'] = 'PROLOGO_NAO_E_STUB_DE_SYSCALL'; return out
        mp = k32.VirtualAllocEx(ctypes.c_void_p(h), None, 0x1000, 0x3000, 0x04)  # RW
        if not mp: out['error'] = 'ALLOC_MARKER'; return out
        out['marker'] = '0x%X' % mp
        st = build_stub(mp, orig, entry + STEAL, stub_va)
        out['stub_len'] = len(st)
        ok_e, old_e = prot(h, entry, 0x40)
        ok_s, old_s = prot(h, stub_va, 0x40)
        out['prot'] = {'entry_ok': ok_e, 'stub_ok': ok_s, 'old_entry': old_e, 'old_stub': old_s}
        if not (ok_e and ok_s):
            out['error'] = 'VIRTUALPROTECT'; out['err'] = ctypes.get_last_error(); return out
        if not write(h, stub_va, st):
            out['error'] = 'WRITE_STUB'; return out
        patch = b'\xE9' + rel32(entry + 5, stub_va) + b'\x90' * (STEAL - 5)
        out['patch_hex'] = patch.hex()
        if not write(h, entry, patch):
            out['error'] = 'WRITE_PATCH'; return out
        PENDING = {'pid': pid, 'entry': entry, 'orig': orig}
        k32.FlushInstructionCache(ctypes.c_void_p(h), ctypes.c_void_p(entry), STEAL)
        t0 = time.time(); seen = None
        vb = (ctypes.c_ulong * 1)(0); rd = ctypes.c_size_t(0)
        hwnd = None
        if poke_class:
            u32.FindWindowW.restype = ctypes.c_void_p
            hwnd = u32.FindWindowW(poke_class.encode(), None)
            out['poke_hwnd'] = ('0x%X' % hwnd) if hwnd else None
        n = 0
        while (time.time() - t0) * 1000 < wait_ms:
            if hwnd and n % 5 == 0:
                u32.PostMessageW(ctypes.c_void_p(hwnd), 0, 0, 0)
            n += 1
            if k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(mp), vb, 4, ctypes.byref(rd)) and vb[0] == MARK:
                seen = int((time.time() - t0) * 1000); break
            time.sleep(0.01)
        out['marker_lido'] = ('0x%X' % vb[0]) if seen is not None else None
        out['ms_ate_marcador'] = seen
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
    pid = int(sys.argv[1]); entry = int(sys.argv[2], 16); stub = int(sys.argv[3], 16)
    watch = int(sys.argv[4]) if len(sys.argv) > 4 else 0
    poke = sys.argv[5] if len(sys.argv) > 5 else None
    try:
        print(json.dumps(run(pid, entry, stub, watch, poke_class=poke), ensure_ascii=False))
    finally:
        if PENDING:
            hh = k32.OpenProcess(0x1F0FFF, False, PENDING['pid'])
            if hh:
                got = ctypes.c_size_t(0)
                ok = k32.WriteProcessMemory(ctypes.c_void_p(hh), ctypes.c_void_p(PENDING['entry']),
                                            PENDING['orig'], len(PENDING['orig']), ctypes.byref(got))
                k32.FlushInstructionCache(ctypes.c_void_p(hh), ctypes.c_void_p(PENDING['entry']), len(PENDING['orig']))
                print(json.dumps({'RESTORE_APOS_EXCECAO': bool(ok), 'entry': hex(PENDING['entry'])}))
                k32.CloseHandle(ctypes.c_void_p(hh))