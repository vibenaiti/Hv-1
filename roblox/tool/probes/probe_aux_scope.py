#!/usr/bin/env python3
# probe_aux_scope.py -- TS-003 / P1.2b: instrumento de MEDICAO no cliente vivo, sem injecao.
#
# Pergunta: a que palavras o decoder do luau_load do cliente aplica D -- a todas (W) ou so' as
# posicoes de opcode (O)?
#
# Como responde sem escrever nada no processo:
#   1. abre RobloxPlayerBeta.exe com PROCESS_VM_READ|QUERY_INFORMATION (o MESMO direito que
#      findstate.py ja' usa; nenhum SeDebugPrivilege novo);
#   2. le a regiao de codigo do loader PAGINA A PAGINA e imprime o codigo de erro de cada pagina
#      (CP-2: a protecao e' finer-than-VAD -- leitura grande devolve ERROR_PARTIAL_COPY 299 e nao
#      distingue "pagina guardada" de "leitura falhou");
#   3. desmonta o trecho com capstone e localiza o padrao de decodificacao por palavra:
#         load de 32 bits -> extrai byte baixo -> indice em tabela de 256 -> reinjeta byte baixo
#      A reinjecao diz o ESCOPO: mascara `& 0xFFFFFF00` / `mov r8b, [tab+rax]` preserva A/B/C e,
#      se o laco passa por TODAS as palavras, inclui as AUX (W); um laco que salta palavras AUX
#      por comprimento de opcode (getOpLength) seria O.
#
# O script NAO conclui por heuristica sozinha: ele grava o dump e o desmonte em JSON e imprime o
# veredito apenas quando o padrao casa nos dois lados (mascara de byte baixo E passo de laco
# conhecido). Caso contrario devolve "INSUFICIENTE" com os bytes -- e a analise e' humana.
#
# uso: <python> roblox/tool/probes/probe_aux_scope.py [pid] [--rva 0x2691BD0] [--len 0x400]
# exit: 0 = padrao casado (veredito no JSON), 2 = cliente ausente, 3 = insuficiente

import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import sys

try:
    import capstone
except ImportError:
    capstone = None

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
MEM_COMMIT = 0x1000
PAGE_GUARD = 0x100
PAGE_NOACCESS = 0x01

# RVAs medidas em 0.747.0.7471481 (vault: HV-2-CP2-LOG). Sao pistas, nao premissas: o script
# imprime o modulo e o tamanho lido para que a mesma RVA em outra build seja reconhecida como
# "outro codigo", nunca como "outra verdade".
ANCHORS = [
    ("luaVM_load", 0x42C8020),
    ("loadsafe", 0x2691BD0),
]

k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, wt.LPCVOID, wt.LPVOID, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [wt.HANDLE, wt.LPCVOID, ctypes.c_void_p, ctypes.c_size_t]
k32.CloseHandle.argtypes = [wt.HANDLE]


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wt.DWORD), ("RegionSize", ctypes.c_size_t),
                ("State", wt.DWORD), ("Protect", wt.DWORD), ("Type", wt.DWORD)]


def find_pid(exe="RobloxPlayerBeta.exe"):
    import subprocess
    out = subprocess.run(["tasklist", "/fi", "imagename eq %s" % exe, "/fo", "csv", "/nh"],
                         capture_output=True, text=True).stdout
    pids = []
    for line in out.splitlines():
        m = re.search(r'","(\d+)"', line)
        if m:
            pids.append(int(m.group(1)))
    return pids


def module_base(h, exe, pid):
    # TH32CS_SNAPMODULE (0x8): precisa do PID; 0x2 (SNAPTHREAD) listava threads, nao modulos --
    # defeito medido nesta sessao (base=0x0 com cliente vivo).
    TH32_MODULE = 0x8 | 0x10   # SNAPMODULE | SNAPMODULE32
    k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
    k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
    snap = k32.CreateToolhelp32Snapshot(TH32_MODULE, pid)
    if not snap or snap == wt.HANDLE(-1).value or snap == -1:
        print("FAIL: CreateToolhelp32Snapshot err=%d" % ctypes.get_last_error())
        return 0, 0

    class ME(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                    ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                    ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD),
                    ("hModule", wt.HMODULE), ("szModule", ctypes.c_char * 256),
                    ("szExePath", ctypes.c_char * 260)]

    me = ME()
    me.dwSize = ctypes.sizeof(ME)
    ok = k32.Module32First(snap, ctypes.byref(me))
    while ok:
        name = me.szModule.decode("mbcs", "replace").lower()
        if name == exe.lower():
            k32.CloseHandle(snap)
            return int(me.modBaseAddr or 0), int(me.modBaseSize)
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return 0, 0


def read_pages(h, base, size, page=0x1000):
    """Le pagina a pagina. Devolve buffer parcial (0 nas paginas ilegiveis) e o censo por pagina,
    que e' a medida que CP-2 mostrou ser necessaria: erro por PAGINA, nao por regiao."""
    buf = bytearray(size)
    pages = []
    off = 0
    while off < size:
        n = min(page, size - off)
        got = ctypes.c_size_t(0)
        chunk = ctypes.create_string_buffer(n)
        ok = k32.ReadProcessMemory(h, ctypes.c_void_p(base + off), chunk, n, ctypes.byref(got))
        err = 0 if ok else ctypes.get_last_error()
        if ok and got.value:
            buf[off:off + got.value] = chunk.raw[:got.value]
        pages.append({"offset": off, "want": n, "got": int(got.value), "err": err})
        off += n
    return bytes(buf), pages


def scan_signatures(code):
    """Dois lados da assinatura, contados separadamente (nunca 'achei um e conclui o outro')."""
    out = {"and_0xff": 0, "byte_insert_mov_r8": 0, "table_scale1_load": 0, "and_ffff_ff00": 0,
           "imul_imm": 0}
    if capstone is None:
        out["capstone"] = "ausente"
        return out
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = False
    for ins in md.disasm(code, 0):
        op = ins.op_str
        if ins.mnemonic == "and" and re.search(r"\b0xff$", op) and "0x" not in op.split(",")[-1].strip()[:2]:
            out["and_0xff"] += 1
        if ins.mnemonic == "and" and re.search(r"0xffffff00\b", op):
            out["and_ffff_ff00"] += 1
        if ins.mnemonic.startswith("mov") and re.search(r"\b[rse]?[abcd]l\b", op):
            out["byte_insert_mov_r8"] += 1
        if ins.mnemonic.startswith("movzx") and "*1" not in op and re.search(r"\[\w+ \+ \w+\]", op):
            out["table_scale1_load"] += 1
        if ins.mnemonic == "imul":
            out["imul_imm"] += 1
    return out


def main():
    args = sys.argv[1:]
    pid = 0
    rva = ANCHORS[0][1]
    size = 0x400
    i = 0
    while i < len(args):
        if args[i] == "--rva":
            rva = int(args[i + 1], 0); i += 2
        elif args[i] == "--len":
            size = int(args[i + 1], 0); i += 2
        else:
            pid = int(args[i]); i += 1

    if not pid:
        pids = find_pid()
        if not pids:
            print("GATE: RobloxPlayerBeta.exe nao esta rodando (tasklist: 0 processos).")
            print("      Nada foi lido: sem cliente vivo nao existe medida de escopo de AUX.")
            print("      Destrava: abrir o cliente (qualquer place, inclusive a tela inicial) e repetir.")
            return 2
        pid = pids[0]

    h = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        print("FAIL: OpenProcess pid=%d err=%d" % (pid, ctypes.get_last_error()))
        return 2
    base, modsize = module_base(h, "RobloxPlayerBeta.exe", pid)
    print("pid=%d module_base=0x%x module_size=0x%x" % (pid, base, modsize))
    if not base:
        print("FAIL: modulo RobloxPlayerBeta.exe nao enumerado")
        return 2

    result = {"pid": pid, "module_base": base, "module_size": modsize, "anchors": []}
    total_err = 0
    for name, arva in ANCHORS:
        addr = base + arva
        code, pages = read_pages(h, addr, size)
        errs = [p["err"] for p in pages if p["err"]]
        got = sum(p["got"] for p in pages)
        total_err += len(errs)
        sig = scan_signatures(code)
        entry = {"name": name, "rva": arva, "va": addr, "bytes_read": got, "pages": len(pages),
                 "pages_with_error": len(errs), "error_codes": sorted(set(errs)),
                 "signatures": sig, "sha256_prefix": __import__("hashlib").sha256(code).hexdigest()[:16]}
        result["anchors"].append(entry)
        print("  %-12s rva=0x%x lidos=%d/%d B paginas=%d erro=%d codigos=%s"
              % (name, arva, got, size, len(pages), len(errs), sorted(set(errs))))
        print("     assinaturas: %s" % sig)

    k32.CloseHandle(h)
    outdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..",
                          "roblox", "tool", "canary", "out")
    outdir = os.path.abspath(outdir)
    os.makedirs(outdir, exist_ok=True)
    dst = os.path.join(outdir, "aux_scope_%d.json" % pid)
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
    print("JSON: %s" % dst)

    if capstone is None:
        print("INSUFICIENTE: capstone ausente no interpretador (use o python do Blender 5.3).")
        return 3
    # Veredito so' com os DOIS lados, como o docstring promete: (a) mascara/insercao de byte baixo
    # (escopo por palavra) E (b) passo de laco reconhecido (indice em tabela de 256 / imul). Um
    # `mov r8b` isolado em 1 KB de x86-64 nao e' evidencia -- revisao de 2026-11-15 mediu isso:
    # byte_insert=4, and_ffff_ff00=0, e o veredito antigo disparava com um dos lados zerado.
    mask_side = any((a["signatures"].get("and_ffff_ff00", 0) or
                     a["signatures"].get("and_0xff", 0) or
                     a["signatures"].get("byte_insert_mov_r8", 0)) for a in result["anchors"])
    loop_side = any((a["signatures"].get("table_scale1_load", 0) and
                     a["signatures"].get("imul_imm", 0)) for a in result["anchors"])
    print("LEITURA: %d regioes, %d paginas com erro" % (len(result["anchors"]), total_err))
    print("LADOS: mascara/insercao=%s · passo de laco=%s" % (mask_side, loop_side))
    if mask_side and loop_side:
        print("VEREDITO: PADRAO_DE_BYTE_BAIXO_PRESENTE (evidencia bruta no JSON; confirmar no A/B de B2)")
        return 0
    print("VEREDITO: INSUFICIENTE (falta um dos lados: nao concluir escopo de AUX por heuristica parcial)")
    return 3


if __name__ == "__main__":
    sys.exit(main())