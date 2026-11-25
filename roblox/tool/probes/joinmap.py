#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""joinmap.py — probe de MAPEAMENTO do fluxo de JOIN do cliente Roblox (leitura pura).

Objetivo (fase 1 do "gamelib como ferramenta do loader" / join in-process vmclient):
achar as STRINGS do fluxo de launch/join no modulo do RobloxPlayerBeta com RVA medido,
para depois xrefar as funcoes (fase 2) e chama-las via a VM in-client / hv2mcp.

Metodo: Toolhelp (base+SizeOfImage do modulo) + VirtualQueryEx + ReadProcessMemory por pagina
(nunca cruza pagina; pula NOACCESS; controle positivo obrigatorio). ASCII e UTF-16LE.

Uso: python joinmap.py [pid] [--json out]
Saida: tabela alvo x RVA x encoding + resumo (paginas lidas/puladas) + JSON.
"""
import ctypes, ctypes.wintypes as wt, json, subprocess, sys, time

k32 = ctypes.windll.kernel32

th32 = ctypes.windll.kernel32
MAX_PATH = 260


class PROCESSENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('cntUsage', wt.DWORD), ('th32ProcessID', wt.DWORD),
                ('th32DefaultHeapID', ctypes.POINTER(ctypes.c_ulong)), ('th32ModuleID', wt.DWORD),
                ('cntThreads', wt.DWORD), ('th32ParentProcessID', wt.DWORD), ('pcPriClassBase', ctypes.c_long),
                ('dwFlags', wt.DWORD), ('szExeFile', ctypes.c_char * MAX_PATH)]


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('th32ModuleID', wt.DWORD), ('th32ProcessID', wt.DWORD),
                ('GlblcntUsage', wt.DWORD), ('ProccntUsage', wt.DWORD), ('modBaseAddr', ctypes.POINTER(ctypes.c_byte)),
                ('modBaseSize', wt.DWORD), ('hModule', wt.HMODULE), ('szModule', ctypes.c_char * 256),
                ('szExePath', ctypes.c_char * MAX_PATH)]


class MEMORY_BASIC_INFORMATION(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', wt.DWORD), ('RegionSize', ctypes.c_size_t),
                ('State', wt.DWORD), ('Protect', wt.DWORD), ('Type', wt.DWORD)]


PAGE_READABLE = {0x02, 0x04, 0x20, 0x40, 0x80}  # READONLY, READWRITE, EXECUTE_READ, EXECUTE_READWRITE, EXECUTE_WRITECOPY

ALVOS = [
    b'launchmode',
    b'roblox-player',
    b'PlaceLauncherUrl',
    b'gameJoin',
    b'joinScript',
    b'gameinfo',
    b'LaunchGame',
    b'JoinGame',
    b'AppShellService',
    b'RequestPlay',
    b'PlaceLauncher.ashx',
    b'startGame',
]


def find_pid():
    r = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq RobloxPlayerBeta.exe', '/FO', 'CSV', '/NH'],
                       capture_output=True, text=True, encoding='utf-8', errors='replace')
    for line in r.stdout.splitlines():
        parts = line.split('","')
        if len(parts) > 1 and parts[1].strip().isdigit():
            return int(parts[1].strip())
    return 0


def module_bounds(pid, name='RobloxPlayerBeta.exe'):
    snap = th32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)  # MODULE | PROCESS
    me = MODULEENTRY32()
    me.dwSize = ctypes.sizeof(me)
    ok = th32.Module32First(snap, ctypes.byref(me))
    while ok:
        if me.szModule.decode(errors='replace').lower() == name.lower():
            base = ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value
            size = me.modBaseSize
            th32.CloseHandle(snap)
            return base, size
        ok = th32.Module32Next(snap, ctypes.byref(me))
    th32.CloseHandle(snap)
    return 0, 0


def main():
    args = sys.argv[1:]
    pid = 0
    out = ''
    if args and args[0].isdigit():
        pid = int(args[0])
    if '--json' in args:
        out = args[args.index('--json') + 1]
    if not pid:
        pid = find_pid()
    if not pid:
        print('SEM CLIENTE'); return 2

    base, size = module_bounds(pid)
    if not base:
        print('MODULO NAO ACHADO no pid %d' % pid); return 2

    h = k32.OpenProcess(0x0400 | 0x0010, False, pid)  # VM_READ | VM_OPERATION(noop)
    if not h:
        print('OpenProcess falhou err=%d' % k32.GetLastError()); return 2

    t0 = time.time()
    mbi = MEMORY_BASIC_INFORMATION()
    addr = base
    end = base + size
    page = ctypes.create_string_buffer(4096)
    read = ctypes.c_size_t(0)
    hits = []
    n_read = n_skip = n_err = n_pages = 0
    found_rvas = set()

    while addr < end:
        if not k32.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
            n_err += 1; break
        reg_base = mbi.BaseAddress or 0
        reg_size = mbi.RegionSize or 0
        readable = (mbi.State == 0x1000) and (mbi.Protect in PAGE_READABLE)
        if readable:
            off = 0
            while off < reg_size:
                va = reg_base + off
                step = min(4096 - (va & 0xFFF), reg_size - off, end - va)
                if step <= 0: break
                ok = k32.ReadProcessMemory(h, ctypes.c_void_p(va), page, step, ctypes.byref(read))
                if ok and read.value == step:
                    data = page.raw[:step]
                    n_read += 1
                    for alvo in ALVOS:
                        for enc, patt in (('ascii', alvo), ('utf16', alvo.decode().encode('utf-16-le'))):
                            start = 0
                            while True:
                                i = data.find(patt, start)
                                if i < 0:
                                    break
                                rva = va + i - base
                                if (rva, alvo, enc) not in found_rvas:
                                    found_rvas.add((rva, alvo, enc))
                                    lo = max(0, i - 20)
                                    hi = min(len(data), i + len(patt) + 24)
                                    ctx = data[lo:hi].decode('latin-1').replace('\x00', '.')
                                    hits.append({'alvo': alvo.decode(), 'encoding': enc, 'rva': '0x%X' % rva,
                                                 'ctx': ctx})
                                start = i + 1
                else:
                    n_err += 1
                off = (va - reg_base) + step
        else:
            n_skip += 1
        n_pages += 1
        nxt = reg_base + reg_size
        if nxt <= addr:
            break
        addr = nxt

    k32.CloseHandle(h)
    dur = time.time() - t0
    print('pid=%d base=0x%X size=0x%X (%.1f MB) | regioes lidas=%d puladas=%d erros=%d | %.1fs'
          % (pid, base, size, size / 1048576.0, n_read, n_skip, n_err, dur))
    print('hits=%d' % len(hits))
    por_alvo = {}
    for hh in hits:
        por_alvo.setdefault(hh['alvo'], []).append(hh)
    for alvo in sorted(por_alvo):
        lst = por_alvo[alvo]
        print('  %-20s %d hit(s): %s' % (alvo, len(lst), ', '.join('%s[%s] %s' % (x['rva'], x['encoding'], x['ctx'][:60]) for x in lst[:3])))
    if out:
        json.dump({'pid': pid, 'base': '0x%X' % base, 'size': size, 'when': time.strftime('%Y-%m-%dT%H:%M:%S'),
                   'hits': hits}, open(out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
        print('WROTE', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
