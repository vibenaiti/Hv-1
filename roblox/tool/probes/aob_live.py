#!/usr/bin/env python3
"""aob_live.py - leitura/varredura da memoria VIVA de um processo Windows x64.

Motivo: no cliente Roblox o .text em disco esta cifrado (entropia 8.00, secoes
`.byfron`/`tempest`), entao AOB estatica no arquivo devolve 0 sempre. A varredura
tem de ser feita na memoria do processo vivo, respeitando as regioes: o Hyperion
fragmenta a imagem em milhares de regioes PAGE_EXECUTE_READ intercaladas com
PAGE_NOACCESS, e um ReadProcessMemory grande morre com 299 (ERROR_PARTIAL_COPY).

Saida: um objeto JSON por invocacao (nada de texto solto para parsear).

Uso:
  python aob_live.py <pid> info
  python aob_live.py <pid> dm
  python aob_live.py <pid> scan --pattern "48 83 EC ?? 44 8B C2 48 8B D1" [--module X]
  python aob_live.py <pid> strings --needle "bytecode version mismatch" [--module X]

Sem dependencia externa (ctypes). Usar o python do Blender neste host:
  "C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe"
"""
import argparse
import ctypes
import ctypes.wintypes as w
import json
import struct
import sys

PROCESS_ALL = 0x1F0FFF
MEM_COMMIT = 0x1000
PAGE_NOACCESS = 0x01
PAGE_GUARD = 0x100

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = w.HANDLE
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                  ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]

TH32CS_SNAPMODULE = 0x8
TH32CS_SNAPMODULE32 = 0x10


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", w.DWORD), ("__a", w.DWORD),
                ("RegionSize", ctypes.c_size_t), ("State", w.DWORD),
                ("Protect", w.DWORD), ("Type", w.DWORD), ("__b", w.DWORD)]


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("th32ModuleID", w.DWORD), ("th32ProcessID", w.DWORD),
                ("GlblcntUsage", w.DWORD), ("ProccntUsage", w.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", w.DWORD),
                ("hModule", w.HMODULE), ("szModule", ctypes.c_char * 256),
                ("szExePath", ctypes.c_char * 260)]


k32.VirtualQueryEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.Module32First.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.Module32Next.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.CreateToolhelp32Snapshot.restype = w.HANDLE
k32.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]
k32.CloseHandle.argtypes = [w.HANDLE]


def open_proc(pid):
    h = k32.OpenProcess(PROCESS_ALL, False, pid)
    if not h:
        print(json.dumps({"ok": False, "error": "OpenProcess falhou",
                          "err": ctypes.get_last_error()}))
        sys.exit(1)
    return h


def read(h, addr, size):
    """Le exatamente `size` bytes ou devolve b'' (nunca leitura parcial silenciosa)."""
    buf = ctypes.create_string_buffer(size)
    n = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(h, ctypes.c_void_p(addr), buf, size, ctypes.byref(n)):
        if n.value:
            return buf.raw[:n.value]
        return b""
    return buf.raw[:n.value]


def read_q(h, addr):
    d = read(h, addr, 8)
    return struct.unpack("<Q", d)[0] if len(d) == 8 else None


def modules(h, pid):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    if snap in (0, -1):
        return []
    me = MODULEENTRY32()
    me.dwSize = ctypes.sizeof(MODULEENTRY32)
    out = []
    ok = k32.Module32First(snap, ctypes.byref(me))
    while ok:
        out.append({"name": me.szModule.decode("utf-8", "replace"),
                    "base": ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value,
                    "size": me.modBaseSize})
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return out


def regions(h, lo, hi):
    """Regioes comprometidas e legiveis dentro de [lo,hi)."""
    out = []
    a = lo
    while a < hi:
        m = MBI()
        if not k32.VirtualQueryEx(h, ctypes.c_void_p(a), ctypes.byref(m), ctypes.sizeof(m)):
            break
        st, sz = a, m.RegionSize
        readable = (m.State == MEM_COMMIT and not (m.Protect & PAGE_GUARD)
                    and (m.Protect & 0xFF) != PAGE_NOACCESS)
        if readable:
            out.append((st, sz, m.Protect))
        a = st + sz
    return out


def chunks(regs, cap=1 << 20):
    for st, sz, prot in regs:
        step = cap if sz > cap else sz
        a = st
        while a < st + sz:
            yield a, min(step, st + sz - a), prot
            a += step


def compile_pattern(text):
    out = []
    for tok in text.split():
        out.append(None if tok in ("??", "?") else int(tok, 16))
    if not out:
        raise SystemExit(json.dumps({"ok": False, "error": "pattern vazio"}))
    return out


def literal_prefix(pat):
    i = 0
    while i < len(pat) and pat[i] is not None:
        i += 1
    return bytes(pat[:i])


def scan(h, regs, pat, limit=64, base=0):
    pre = literal_prefix(pat)
    ln = len(pat)
    found = []
    for a, n, _ in chunks(regs):
        d = read(h, a, n)
        if not d or ln > len(d):
            continue
        pos = 0
        while len(found) < limit:
            j = d.find(pre, pos)
            if j < 0:
                break
            if j + ln <= len(d) and all(v is None or d[j + i] == v for i, v in enumerate(pat)):
                found.append({"va": a + j, "rva": a + j - base if base else None})
            pos = j + 1
    return found


def find_strings(h, regs, needle, limit=16, base=0):
    nd = needle.encode()
    out = []
    for a, n, _ in chunks(regs):
        d = read(h, a, n)
        if not d:
            continue
        pos = 0
        while len(out) < limit:
            j = d.find(nd, pos)
            if j < 0:
                break
            out.append({"va": a + j, "rva": a + j - base if base else None})
            pos = j + 1
    return out


def pick_module(mods, name):
    for m in mods:
        if name and m["name"].lower() == name.lower():
            return m
    for m in mods:
        if name and name.lower() in m["name"].lower():
            return m
    return None


# Offsets da cadeia do DataModel, por build (ver include/rbx_offsets.h)
OFF_FDM_PTR = 0x8F8E968
OFF_FDM_REALDM = 0x1F8
OFF_DM_PLACEID = 0x1A0
OFF_DM_GAMEID = 0x198
OFF_DM_WORKSPACE = 0x168


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("cmd", choices=["info", "dm", "scan", "strings"])
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--pattern")
    ap.add_argument("--needle")
    ap.add_argument("--limit", type=int, default=64)
    args = ap.parse_args(argv)

    h = open_proc(args.pid)
    mods = modules(h, args.pid)
    mod = pick_module(mods, args.module)
    if args.cmd == "info":
        if not mod:  # fail closed: processo sem o modulo pedido = processo errado
            print(json.dumps({"ok": False, "error": "modulo nao encontrado",
                              "wanted": args.module, "modules": len(mods)}))
            return 1
        out = {"ok": True, "pid": args.pid, "modules": len(mods),
               "module": mod, "names": [m["name"] for m in mods[:8]]}
        print(json.dumps(out))
        return 0

    if not mod:
        print(json.dumps({"ok": False, "error": "modulo nao encontrado", "wanted": args.module}))
        return 1
    base, size = mod["base"], mod["size"]
    regs = regions(h, base, base + size)

    if args.cmd == "dm":
        fake = read_q(h, base + OFF_FDM_PTR)
        dm = read_q(h, fake + OFF_FDM_REALDM) if fake else None
        out = {"ok": bool(dm), "module_base": base, "fake_dm": fake, "datamodel": dm,
               "regions": len(regs),
               "readable_bytes": sum(r[1] for r in regs)}
        if dm:
            out["place_id"] = read_q(h, dm + OFF_DM_PLACEID)
            out["game_id"] = read_q(h, dm + OFF_DM_GAMEID)
            out["workspace"] = read_q(h, dm + OFF_DM_WORKSPACE)
            # ScriptContext: o dump publico (imtheo) diz DataModel+0x440; no 0.747 medido = 0.
            out["script_context_at_0x440"] = read_q(h, dm + 0x440)
        print(json.dumps(out))
        return 0

    if args.cmd == "scan":
        if not args.pattern:
            raise SystemExit("--pattern obrigatorio")
        pat = compile_pattern(args.pattern)
        hits = scan(h, regs, pat, args.limit, base)
        print(json.dumps({"ok": True, "count": len(hits), "hits": hits}))
        return 0

    if args.cmd == "strings":
        if not args.needle:
            raise SystemExit("--needle obrigatorio")
        hits = find_strings(h, regs, args.needle, args.limit, base)
        print(json.dumps({"ok": True, "needle": args.needle, "count": len(hits), "hits": hits}))
        return 0
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))