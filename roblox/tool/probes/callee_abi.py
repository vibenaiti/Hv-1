#!/usr/bin/env python3
"""callee_abi.py - censo de ABI dos callees de uma funcao do cliente VIVO.

Motivo: identificar "qual destes callees recebe (lua_State*, chunkname, data, size, env)" sem chutar.
Para cada alvo de `call rel32` dentro da faixa dada, desmonta o inicio do callee e reporta quais
registradores de argumento ele DERREFERENCIA ([rcx], [rdx], [r8], [r9]) e se le o 5o argumento
empilhado ([rsp+0x28] / [rsp+0x20+0x8]). Um leitor de bytecode le r8 (ponteiro) e r9 (tamanho); um
formatador de string le rdx/r8 como char*; um erro-report le rcx (estado).

uso: <python> callee_abi.py <pid> <rva> [--len 0x800] [--head 0x60]

LIMITE medido: o corpo de um callee costuma cair em pagina NAO legivel (guarda por pagina da
protecao do cliente). Quando `first` sai vazio e todos os `deref` sao 0, a leitura do callee FALHOU —
nao e' "funcao sem argumento". O tamanho lido da funcao-alvo aparece em `bytes` (ex.: 1072 de 1536
quando a pagina seguinte e' ilegivel).
"""
import ctypes
import ctypes.wintypes as wt
import json
import sys
import argparse

import capstone

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
IMAGE_BASE = 0x140000000
ARGREGS = ("rcx", "rdx", "r8", "r9")


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HMODULE), ("szModule", ctypes.c_wchar * 256), ("szExePath", ctypes.c_wchar * 260)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, wt.LPCVOID, wt.LPVOID, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


def module_base(pid, name="RobloxPlayerBeta.exe"):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(snap, ctypes.byref(me))
    while ok:
        if me.szModule.lower() == name.lower():
            r = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize)
            k32.CloseHandle(snap)
            return r
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return None


def read(hp, va, n):
    """Le paginas de 4 KB separadamente: ReadProcessMemory e' tudo-ou-nada entre paginas e o cliente
    tem guarda por pagina (uma faixa que cruza pagina ilegivel voltaria vazia inteira)."""
    out = b""
    off = 0
    while off < n:
        # alinha no fim da pagina corrente: uma leitura que CRUZA pagina ilegivel volta vazia inteira
        chunk = min(0x1000 - ((va + off) & 0xFFF), n - off)
        buf = ctypes.create_string_buffer(chunk)
        got = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(wt.HANDLE(hp), ctypes.c_void_p(va + off), buf, chunk, ctypes.byref(got))
        if not ok:
            break
        out += buf.raw[:got.value]
        if got.value < chunk:
            break
        off += chunk
    return out


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("rva", type=lambda s: int(s, 0))
    ap.add_argument("--len", type=lambda s: int(s, 0), default=0x800)
    ap.add_argument("--head", type=lambda s: int(s, 0), default=0x60)
    a = ap.parse_args(argv)

    mb = module_base(a.pid)
    if not mb:
        print(json.dumps({"ok": False, "error": "modulo ausente"}))
        return 2
    base, _size = mb
    hp = k32.OpenProcess(0x0410, False, a.pid)
    if not hp:
        print(json.dumps({"ok": False, "error": "openprocess", "err": ctypes.get_last_error()}))
        return 2

    blob = read(hp, base + a.rva, a.len)
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = False
    calls = {}
    for ins in md.disasm(blob, IMAGE_BASE + a.rva):
        if ins.mnemonic == "call" and ins.op_str.startswith("0x"):
            tgt = int(ins.op_str, 16)
            calls.setdefault(tgt, []).append(ins.address - IMAGE_BASE)

    out = {"ok": True, "pid": a.pid, "base": hex(base), "rva": hex(a.rva), "bytes": len(blob),
           "call_sites": len(calls), "callees": []}
    for tgt, sites in sorted(calls.items()):
        trva = tgt - IMAGE_BASE
        head = read(hp, tgt, a.head)
        deref = {r: 0 for r in ARGREGS}
        stack5 = 0
        first = []
        if head:
            for ins in md.disasm(head, tgt):
                first.append(f"{ins.mnemonic} {ins.op_str}")
                op = ins.op_str
                for r in ARGREGS:
                    if ("[" + r in op) or ("[" + r + " " in op):
                        deref[r] += 1
                if "[rsp + 0x28]" in op or "[rsp + 0x30]" in op:
                    stack5 += 1
                if len(first) >= 10:
                    break
        out["callees"].append({"rva": hex(trva), "sites": [hex(s) for s in sites],
                               "bytes_head": head[:8].hex(), "deref": deref, "stack_arg_reads": stack5,
                               "first": first})
    k32.CloseHandle(hp)
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))