#!/usr/bin/env python3
"""disasm_live.py - desmonta uma faixa de codigo do cliente VIVO (o .text em disco esta cifrado).

Por que existe: o PE em disco tem entropia 8.0 no .text (empacotado), entao analise estatica do
arquivo nao diz nada sobre a funcao; o codigo so' existe decifrado na imagem em memoria. Este probe
le a faixa com PROCESS_VM_READ (pagina a pagina, com o codigo de erro de cada uma) e casa os alvos de
`call rel32` / `jmp rel32` com os RVAs conhecidos do cabecalho rbx_offsets_luau.h.

uso: <python> roblox/tool/probes/disasm_live.py <pid> <rva> [--len 0x200] [--out f.txt]
"""
import ctypes
import ctypes.wintypes as wt
import sys
import json
import argparse

import capstone

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
IMAGE_BASE = 0x140000000

KNOWN = {
    0x266A470: "luaD_throw", 0x266A440: "luaD_rawrunprotected", 0x26642E0: "lua_pushthread",
    0x2672AA0: "lua_newstate", 0x2670A90: "f_luaopen", 0x26A91B0: "luau_execute",
    0x2691BD0: "loadsafe(0x2691BD0)", 0x42C8020: "luaVM_load", 0x148E350: "GetLuaStateForInstance",
    0x14B1640: "lua_createtable", 0x7419400: "OpcodeLookupTable", 0x7419500: "OpcodeDecodeTable",
    0x43BAAD0: "Task_defer", 0x4379900: "ScriptContext_Resume", 0x43B00A0: "whjs_step",
    0x266A470 + 0: "luaD_throw",
}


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
    buf = ctypes.create_string_buffer(n)
    got = ctypes.c_size_t(0)
    ok = k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, n, ctypes.byref(got))
    return (buf.raw[:got.value] if ok else None), got.value, ctypes.get_last_error()


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("rva", type=lambda s: int(s, 0))
    ap.add_argument("--len", type=lambda s: int(s, 0), default=0x200)
    ap.add_argument("--out", default=None)
    a = ap.parse_args(argv)

    mb = module_base(a.pid)
    if not mb:
        print(json.dumps({"ok": False, "error": "modulo ausente"}))
        return 2
    base, size = mb
    hp = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, a.pid)
    if not hp:
        print(json.dumps({"ok": False, "error": "openprocess", "err": ctypes.get_last_error()}))
        return 2

    blob = b""
    pages = []
    off = 0
    while off < a.len:
        data, got, err = read(hp, base + a.rva + off, min(0x1000, a.len - off))
        pages.append({"rva": hex(a.rva + off), "got": got, "err": err})
        if data is None:
            blob += b"\x00" * min(0x1000, a.len - off)
        else:
            blob += data
        off += 0x1000
    k32.CloseHandle(hp)

    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    lines = []
    sym_calls = []
    for ins in md.disasm(blob, IMAGE_BASE + a.rva):
        txt = f"{ins.address - IMAGE_BASE:#08x}  {ins.mnemonic:7s} {ins.op_str}"
        if ins.mnemonic in ("call", "jmp") and ins.op_str.startswith("0x"):
            tgt = int(ins.op_str, 16) - IMAGE_BASE
            name = KNOWN.get(tgt)
            if name:
                txt += f"      ; -> {name}"
                sym_calls.append({"at_rva": ins.address - IMAGE_BASE, "target_rva": tgt, "sym": name})
            else:
                txt += f"      ; -> rva {tgt:#x}"
        lines.append(txt)
        if len(lines) > 400:
            break

    out = {"ok": True, "pid": a.pid, "base": hex(base), "rva": hex(a.rva), "len": a.len,
           "pages": pages, "symbolic_calls": sym_calls, "head32": blob[:32].hex()}
    print(json.dumps(out, indent=1))
    text = "\n".join(lines)
    if a.out:
        open(a.out, "w", encoding="utf-8").write(text + "\n")
    print("\n" + text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))