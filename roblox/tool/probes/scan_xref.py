#!/usr/bin/env python3
"""scan_xref.py - localiza o luau_load do cliente por REFERENCIA, nao por palpite de RVA.

Metodo: a mensagem "bytecode version mismatch" (RVA 0x7419604, string ja' conferida byte a byte) e'
usada UMA vez no loader do cliente. O endereco dela e' absoluto, entao o unico jeito de referencia-la
em codigo x64 e' RIP-relativo: `lea reg,[rip+disp32]` (48 8D /r com modrm 00 r/m=101) ou
`mov reg,[rip+disp32]` (48 8B /r idem). Varremos as paginas LEGIVEIS do modulo procurando disp32 tal
que o alvo caia na string; cada candidato e' desmontado e classificado.

Sem escrita no processo: PROCESS_VM_READ|QUERY_INFORMATION.

uso: <python> roblox/tool/probes/scan_xref.py <pid> [--str-rva 0x7419604] [--max 40]
exit: 0 = >=1 referencia valida, 2 = modulo ausente, 3 = nenhuma referencia
"""
import ctypes
import ctypes.wintypes as wt
import json
import sys
import argparse

try:
    import capstone
except ImportError:
    capstone = None

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
MEM_COMMIT = 0x1000


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_ulonglong), ("AllocationBase", ctypes.c_ulonglong),
                ("AllocationProtect", wt.DWORD), ("__a1", wt.DWORD), ("RegionSize", ctypes.c_ulonglong),
                ("State", wt.DWORD), ("Protect", wt.DWORD), ("Type", wt.DWORD), ("__a2", wt.DWORD)]


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HMODULE), ("szModule", ctypes.c_wchar * 256), ("szExePath", ctypes.c_wchar * 260)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, wt.LPCVOID, wt.LPVOID, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [wt.HANDLE, wt.LPCVOID, ctypes.c_void_p, ctypes.c_size_t]


def module_base(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    if snap == wt.HANDLE(-1).value:
        return None
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(snap, ctypes.byref(me))
    found = None
    while ok:
        if me.szModule.lower() == name.lower():
            found = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize)
            break
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return found


def read(hp, va, n):
    buf = ctypes.create_string_buffer(n)
    got = ctypes.c_size_t(0)
    ok = k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, n, ctypes.byref(got))
    return buf.raw[:got.value] if ok else None


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--str-rva", type=lambda s: int(s, 0), default=0x7419604)
    ap.add_argument("--rsb1-rva", type=lambda s: int(s, 0), default=0x68CD6B4)
    ap.add_argument("--max", type=int, default=40)
    a = ap.parse_args(argv)

    mb = module_base(a.pid, a.module)
    if not mb:
        print(json.dumps({"ok": False, "error": "modulo ausente"}))
        return 2
    base, size = mb
    hp = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, a.pid)
    if not hp:
        print(json.dumps({"ok": False, "error": "openprocess", "err": ctypes.get_last_error()}))
        return 2

    targets = {"str_bytecode_mismatch": base + a.str_rva, "str_RSB1": base + a.rsb1_rva}
    hits = {k: [] for k in targets}
    scanned = 0
    bad_pages = 0
    va = base
    end = base + size
    mbi = MBI()
    CHUNK = 0x10000
    while va < end:
        if not k32.VirtualQueryEx(wt.HANDLE(hp), ctypes.c_void_p(va), ctypes.byref(mbi), ctypes.sizeof(mbi)):
            va += 0x1000
            continue
        rbase, rsize, state, prot = mbi.BaseAddress, mbi.RegionSize, mbi.State, mbi.Protect
        if state != MEM_COMMIT or (prot & 0xFF) in (0, 1):   # NOACCESS / reservado
            va = rbase + rsize
            bad_pages += 1
            continue
        off = 0
        while off < rsize:
            n = min(CHUNK, rsize - off)
            data = read(hp, rbase + off, n)
            if data is None:
                bad_pages += 1
                off += 0x1000
                continue
            scanned += len(data)
            # padroes: lea/mov r64,[rip+disp32]  ->  48/4C 8B/8D  modrm(00 r/m=101)
            for i in range(len(data) - 7):
                b0 = data[i]
                if b0 not in (0x48, 0x4C):
                    continue
                b1 = data[i + 1]
                if b1 not in (0x8B, 0x8D):
                    continue
                modrm = data[i + 2]
                if (modrm & 0xC7) != 0x05:
                    continue
                disp = int.from_bytes(data[i + 3:i + 7], "little", signed=True)
                insn_va = rbase + off + i
                tgt = insn_va + 7 + disp
                for name, tva in targets.items():
                    if tgt == tva:
                        hits[name].append({"insn_va": insn_va, "rva": insn_va - base,
                                           "reg": (modrm >> 3) & 7, "op": "lea" if b1 == 0x8D else "mov"})
            off += n
        va = rbase + rsize
    k32.CloseHandle(hp)

    out = {"ok": True, "pid": a.pid, "base": hex(base), "size": hex(size),
           "bytes_scanned": scanned, "pages_unreadable": bad_pages, "targets": {k: hex(v) for k, v in targets.items()},
           "hits": {k: v[:a.max] for k, v in hits.items()}, "hit_counts": {k: len(v) for k, v in hits.items()}}
    print(json.dumps(out, indent=1))
    return 0 if any(hits[k] for k in hits) else 3


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))