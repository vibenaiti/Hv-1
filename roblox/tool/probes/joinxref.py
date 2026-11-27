#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""joinxref.py — FASE 2 do join in-process (vmclient): xref das ancoras do joinmap NA MEMORIA.

Descoberta medida (25/11): a .text NO DISCO esta cifrada (BYFRON decifra em runtime) — ex.: o
"mov rax,\"gameinfo\"" existe em memoria no RVA 0x14CA7A mas no arquivo o RVA correspondente tem
bytes aleatorios (0 ocorrencias de 'gameinfo' no disco; .rdata bate disco==memoria). Logo: xref e
disasm SO' na memoria do processo.

Faz: le as regioes legiveis do modulo (indexado por RVA) para um buffer; varre por referencias
RIP-relativas (alvo_rva == k+4+int32(buf[k:k+4]), overlap por byte); confirma com capstone;
--dump salva o buffer (layout RVA; abrir no IDA/Ghidra como binario com base=image_base).

Uso: joinxref.py [pid] [--json out.json] [--dump out.bin]
"""
import ctypes, ctypes.wintypes as wt, json, subprocess, sys, time

try:
    import numpy as np
except Exception:
    np = None
try:
    from capstone import Cs, CS_ARCH_X86, CS_MODE_64
except Exception:
    Cs = None

ALVOS = {
    0x718CD66: 'PlaceLauncher.ashx',
    0x718C780: 'joinScriptUrl(a)',
    0x718E1C0: 'joinScriptUrl(b)',
    0x74C34CA: 'joinScriptUrl(c)',
    0x74CA4D5: 'joinScriptUrl(d)',
    0x74C25E0: '[FLog::GameJoinUtil',
    0x745AFE8: 'launchmode',
    0x6649718: 'roblox-player:',
    0x14CA7A: 'gameinfo(code-inline)',
}

k32 = ctypes.windll.kernel32


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('th32ModuleID', wt.DWORD), ('th32ProcessID', wt.DWORD),
                ('GlblcntUsage', wt.DWORD), ('ProccntUsage', wt.DWORD), ('modBaseAddr', ctypes.POINTER(ctypes.c_byte)),
                ('modBaseSize', wt.DWORD), ('hModule', wt.HMODULE), ('szModule', ctypes.c_char * 256),
                ('szExePath', ctypes.c_char * 260)]


class MEMORY_BASIC_INFORMATION(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', wt.DWORD), ('RegionSize', ctypes.c_size_t),
                ('State', wt.DWORD), ('Protect', wt.DWORD), ('Type', wt.DWORD)]


PAGE_READABLE = {0x02, 0x04, 0x20, 0x40, 0x80}


def find_pid():
    r = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq RobloxPlayerBeta.exe', '/FO', 'CSV', '/NH'],
                       capture_output=True, text=True, encoding='utf-8', errors='replace')
    for line in r.stdout.splitlines():
        parts = line.split('","')
        if len(parts) > 1 and parts[1].strip().isdigit():
            return int(parts[1].strip())
    return 0


def module_bounds(pid, name='RobloxPlayerBeta.exe'):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32First(snap, ctypes.byref(me))
    while ok:
        if me.szModule.decode(errors='replace').lower() == name.lower():
            base = ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value
            size = me.modBaseSize
            k32.CloseHandle(snap)
            return base, size
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return 0, 0


def read_image(pid, base, size):
    """Le as regioes legiveis do modulo para um bytearray indexado por RVA (gaps ficam 0)."""
    h = k32.OpenProcess(0x0410, False, pid)  # QUERY_INFORMATION | VM_READ
    buf = bytearray(size)
    mbi = MEMORY_BASIC_INFORMATION()
    addr, end = base, base + size
    chunk = ctypes.create_string_buffer(1 << 20)
    read = ctypes.c_size_t(0)
    n_ok = n_skip = n_err = 0
    while addr < end:
        if not k32.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
            n_err += 1; break
        rb, rs = mbi.BaseAddress or 0, mbi.RegionSize or 0
        if mbi.State == 0x1000 and mbi.Protect in PAGE_READABLE:
            off = 0
            while off < rs:
                va = rb + off
                step = min(1 << 20, rs - off, end - va)
                if step <= 0:
                    break
                ok = k32.ReadProcessMemory(h, ctypes.c_void_p(va), chunk, step, ctypes.byref(read))
                if ok and read.value == step:
                    buf[va - base: va - base + step] = chunk.raw[:step]
                    n_ok += 1
                else:
                    n_err += 1
                off += step
        else:
            n_skip += 1
        nxt = rb + rs
        if nxt <= addr:
            break
        addr = nxt
    k32.CloseHandle(h)
    return bytes(buf), n_ok, n_skip, n_err


def main():
    args = sys.argv[1:]
    pid = int(args[0]) if args and args[0].isdigit() else find_pid()
    out = args[args.index('--json') + 1] if '--json' in args else 'C:/hv/hv2out/joinxref.json'
    dump = args[args.index('--dump') + 1] if '--dump' in args else ''
    if not pid:
        print('SEM CLIENTE'); return 2

    base, size = module_bounds(pid)
    if not base:
        print('MODULO NAO ACHADO'); return 2

    t0 = time.time()
    buf, n_ok, n_skip, n_err = read_image(pid, base, size)
    print('pid=%d base=0x%X size=0x%X (%.1f MB) | chunks_ok=%d regioes_skip=%d erros=%d | leitura %.1fs'
          % (pid, base, size, size / 1048576.0, n_ok, n_skip, n_err, time.time() - t0))

    if dump:
        open(dump, 'wb').write(buf)
        print('DUMP salvo: %s (%d B, layout por RVA; abrir com base=0x%X)' % (dump, len(buf), base))

    result = {'pid': pid, 'base': '0x%X' % base, 'alvos': {}}
    t0 = time.time()
    if np is not None:
        b = np.frombuffer(buf, dtype=np.uint8)
        CH = 8 << 20
        cand = {nome: [] for nome in ALVOS.values()}
        for off0 in range(0, len(b), CH):
            seg = b[off0:off0 + CH + 3]
            if len(seg) < 8:
                break
            x = seg.astype(np.uint32)
            u = (x[:-3] | (x[1:-2] << 8) | (x[2:-1] << 16) | (x[3:] << 24)).view(np.int32).astype(np.int64)
            ref = np.arange(len(u), dtype=np.int64) + off0 + 4 + u   # disp32 em CADA byte offset (overlap)
            for rva, nome in ALVOS.items():
                hs = np.where(ref == rva)[0]
                for hh in hs[:80]:
                    cand[nome].append(int(off0 + hh))
        for rva, nome in ALVOS.items():
            c = cand[nome]
            result['alvos'][nome] = {'rva_alvo': rva, 'n_candidatos': len(c),
                                     'candidatos': ['0x%X' % v for v in c[:24]]}
            print('%-24s alvo=0x%-9X -> %d candidato(s): %s' % (nome, rva, len(c),
                  ', '.join('0x%X' % v for v in c[:12])))
        print('varredura %.1fs' % (time.time() - t0))
    else:
        print('numpy ausente')

    if Cs is not None:
        md = Cs(CS_ARCH_X86, CS_MODE_64)
        def dis(rva, n=48, back=24):
            o = max(0, rva - back)
            return list(md.disasm(buf[o:o + 224], o))[:n]
        for nome, info in result['alvos'].items():
            for c in info['candidatos'][:3]:
                rva = int(c, 16)
                for i in dis(rva):
                    if i.address <= rva < i.address + i.size + 4:
                        print('   conf %-22s 0x%X: %s %s' % (nome, i.address, i.mnemonic, i.op_str))
                        break
        print('== disasm regiao gameinfo=0x14CA7A (da MEMORIA decifrada) ==')
        for i in dis(0x14CA40, 50):
            print('  0x%X: %-9s %s' % (i.address, i.mnemonic, i.op_str))

    json.dump(result, open(out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print('WROTE', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
