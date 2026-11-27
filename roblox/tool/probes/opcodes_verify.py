#!/usr/bin/env python3
"""opcodes_verify.py - deriva e PROVA a lei de encoding de opcode Luau do cliente (read-only).

Build alvo: version-4ea8e85481e34f46 (canal 0.747.0.7471481).

O que ele prova, e como:
  L = bytes[256] em RVA 0x7419400   (OpcodeLookupTable)
  D = bytes[256] em RVA 0x7419500   (OpcodeDecodeTable = L + 0x100)
  1. as duas sao permutacoes de 0..255;
  2. `D[L[(op*227) & 0xFF]] == op` para TODO op em 0..255  -> enc/dec sao inversos;
  3. varredura de TODOS os multiplicadores impares k (1..255) mostra que k=227 e' o UNICO que
     satisfaz (2). Isso e' o que separa "achei uma formula" de "esta e' a formula".

Lei resultante:
  encoded = L[(opcode * 227) & 0xFF]      # encode: bytecode nosso -> bytecode que o cliente executa
  opcode  = D[encoded]                    # decode: bytecode do cliente -> opcode real do Luau

Por que existia a duvida: testar `L[i] == (i*227)&0xFF` ou `D[L[i]] == i` da' FALSO nas duas (a
multiplicacao esta' no INDICE de L, nao no valor). Quem procurar a lei so por essas duas formas
conclui erradamente que `op*227` nao vale nesta build. Foi o que aconteceu em 2026-11-15 na v3.5.0.

Saida: um objeto JSON por invocacao.

  python opcodes_verify.py <pid> [--module RobloxPlayerBeta.exe] [--emit-c] > out.json
"""
import argparse
import ctypes
import ctypes.wintypes as w
import json
import sys

RVA_LOOKUP = 0x7419400
RVA_DECODE = 0x7419500
MULT = 227

PROCESS_ALL = 0x1F0FFF
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = w.HANDLE
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                  ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("th32ModuleID", w.DWORD), ("th32ProcessID", w.DWORD),
                ("GlblcntUsage", w.DWORD), ("ProccntUsage", w.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", w.DWORD),
                ("hModule", w.HMODULE), ("szModule", ctypes.c_char * 256),
                ("szExePath", ctypes.c_char * 260)]


k32.Module32First.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.Module32Next.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.CreateToolhelp32Snapshot.restype = w.HANDLE
k32.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]
k32.CloseHandle.argtypes = [w.HANDLE]


def find_module(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32()
    me.dwSize = ctypes.sizeof(MODULEENTRY32)
    ok = k32.Module32First(snap, ctypes.byref(me))
    base = size = None
    while ok:
        if me.szModule.decode("utf-8", "replace").lower() == name.lower():
            base = ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value
            size = me.modBaseSize
            break
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return base, size


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--emit-c", action="store_true")
    a = ap.parse_args(argv)
    h = k32.OpenProcess(PROCESS_ALL, False, a.pid)
    if not h:
        print(json.dumps({"ok": False, "error": "OpenProcess", "err": ctypes.get_last_error()}))
        return 1
    base, size = find_module(a.pid, a.module)
    if not base:
        print(json.dumps({"ok": False, "error": "modulo", "wanted": a.module}))
        return 1

    def rd(va, n):
        buf = ctypes.create_string_buffer(n)
        got = ctypes.c_size_t(0)
        if not k32.ReadProcessMemory(h, ctypes.c_void_p(va), buf, n, ctypes.byref(got)):
            return buf.raw[:got.value] if got.value else b""
        return buf.raw[:n]

    L = rd(base + RVA_LOOKUP, 256)
    D = rd(base + RVA_DECODE, 256)
    out = {"ok": len(L) == 256 and len(D) == 256, "pid": a.pid, "module": a.module,
           "base_hex": hex(base), "lookup_rva": hex(RVA_LOOKUP), "decode_rva": hex(RVA_DECODE),
           "mult": MULT}
    if not out["ok"]:
        out["error"] = "janelas de 256 bytes ilegiveis neste processo"
        print(json.dumps(out, indent=1))
        return 2

    out["lookup_is_permutation"] = sorted(L) == list(range(256))
    out["decode_is_permutation"] = sorted(D) == list(range(256))
    out["decode_of_lookup_is_identity"] = all(D[L[i]] == i for i in range(256))
    out["composite_identity"] = all(D[L[(i * MULT) & 0xFF]] == i for i in range(256))
    out["composite_first8"] = [D[L[(i * MULT) & 0xFF]] for i in range(8)]
    out["naive_lookup_i_equals_i_mult"] = all(L[i] == (i * MULT) & 0xFF for i in range(256))
    out["naive_tables_are_inverse"] = all(D[L[i]] == i for i in range(256))
    ks = [k for k in range(1, 256, 2) if all(D[L[(i * k) & 0xFF]] == i for i in range(256))]
    out["odd_multipliers_that_work"] = ks
    out["law_unique"] = ks == [MULT]
    out["lookup_hex"] = L.hex()
    out["decode_hex"] = D.hex()
    out["verify_roundtrip_all_256"] = all(D[L[(op * MULT) & 0xFF]] == op for op in range(256))
    if a.emit_c:
        out["c"] = ("static const unsigned char kOpLookup[256] = {%s};\n"
                    "static const unsigned char kOpDecode[256] = {%s};\n"
                    "#define RBX_ENCODE_OP(op) kOpLookup[((op) * 227) & 0xFF]\n"
                    "#define RBX_DECODE_OP(b)  kOpDecode[(b)]\n"
                    % (",".join(str(x) for x in L), ",".join(str(x) for x in D)))
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
