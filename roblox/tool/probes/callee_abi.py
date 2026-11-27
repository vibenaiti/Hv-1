#!/usr/bin/env python3
"""callee_abi.py - censo de ABI dos callees de uma funcao do cliente VIVO.

Motivo: identificar "qual destes callees recebe (lua_State*, chunkname, data, size, env)" sem chutar.
Para cada alvo de `call rel32` dentro da faixa dada, desmonta o inicio do callee e reporta quais
registradores de argumento ele DERREFERENCIA ([rcx], [rdx], [r8], [r9]) e se le o 5o argumento
empilhado ([rsp+0x28] / [rsp+0x20+0x8]). Um leitor de bytecode le r8 (ponteiro) e r9 (tamanho); um
formatador de string le rdx/r8 como char*; um erro-report le rcx (estado).

uso: <python> callee_abi.py <pid> <rva> [--len 0x800] [--head 0x60]

COMO LER O HEXDUMP (x64, home space de 32 B na entrada; 1o argumento = RCX):
    48 89 4C 24 08   mov [rsp+0x08],rcx   -> arg1 usado/guardado (lua_State, se for loader)
    48 89 54 24 10   mov [rsp+0x10],rdx   -> arg2
    4C 89 44 24 18   mov [rsp+0x18],r8    -> arg3
    4C 89 4C 24 20   mov [rsp+0x20],r9    -> arg4
    41 0F B6 00      movzx eax,[r8]       -> DERREFERENCIA arg3: arg3 e' ponteiro real
    85 D2            test edx,edx         -> arg2 e' escalar (int), NAO ponteiro
    48 83 EC xx      sub rsp,xx           -> nenhum argumento tocado no inicio
    40 53 / 53 55 56 57                  -> pushes de nao-volateis (funcao grande/seria)
    48 8B C4         mov rax,rsp          -> prologo de varargs
    4C 8D 15 xx      lea r10,[rip+xx]     -> referencia a dado global
Um leitor de bytecode tem `home_r8` E deref de r8 (arg3 = buffer). Um formatador de string tambem le
[r8] -- o hexdump reduz o espaco de candidatos, nao decide sozinho.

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

# marcas de prologo reconhecidas por PADRAO de bytes (nao por heuristica de desmonte)
MARKS = [
    ("home_rcx", bytes.fromhex("48894c2408")),
    ("home_rdx", bytes.fromhex("4889542410")),
    ("home_r8", bytes.fromhex("4c89442418")),
    ("home_r9", bytes.fromhex("4c894c2420")),
    ("sub_rsp_imm8", bytes.fromhex("4883ec")),
    ("push_rbx", bytes.fromhex("4053")),
    ("push_rbp_rsi_rdi", bytes.fromhex("53555657")),
    ("push_r12_r15", bytes.fromhex("4154415541564157")),
    ("mov_rax_rsp", bytes.fromhex("488bc4")),
    ("lea_r10_rip", bytes.fromhex("4c8d15")),
    ("movzx_eax_r8", bytes.fromhex("410fb600")),
    ("test_edx", bytes.fromhex("85d2")),
]


def hexdump(b):
    return " ".join("%02X" % x for x in b)


def ascii_of(b):
    return "".join(chr(x) if 32 <= x < 127 else "." for x in b)


def marks_of(b):
    return [name for name, pat in MARKS if pat in b]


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
        tva = base + trva          # VA REAL no processo (tgt e' endereco de desmonte, nao VA)
        head = read(hp, tva, a.head)
        h16 = head[:16]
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
        out["callees"].append({"rva": hex(trva), "va": hex(tva), "sites": [hex(s) for s in sites],
                               "read_bytes": len(head),
                               "head16": hexdump(h16), "ascii16": ascii_of(h16),
                               "marks": marks_of(h16),
                               "deref": deref, "stack_arg_reads": stack5,
                               "first": first})
    k32.CloseHandle(hp)

    # saida legivel: o hexdump primeiro, porque e' ele que decide o candidato
    print("pid=%d base=%s rva=%s lidos=%d B · call_sites=%d" % (a.pid, hex(base), hex(a.rva), len(blob), len(calls)))
    for c in out["callees"]:
        print("\n  callee %s (va %s) chamado de %s" % (c["rva"], c["va"], ", ".join(c["sites"])))
        print("    head16 : %s" % (c["head16"] or "<ILEGIVEL>"))
        print("    ascii  : %s" % (c["ascii16"] or "-"))
        print("    marcas : %s" % (", ".join(c["marks"]) or "-"))
        print("    deref  : rcx=%d rdx=%d r8=%d r9=%d · stack5=%d" %
              (c["deref"]["rcx"], c["deref"]["rdx"], c["deref"]["r8"], c["deref"]["r9"], c["stack_arg_reads"]))
        if c["first"]:
            print("    inicio : %s" % (" ; ".join(c["first"][:3])))
    print("\nJSON:")
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))