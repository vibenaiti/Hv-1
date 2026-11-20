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


def _newest_player_log_place():
    """v1.38 D1: fonte INDEPENDENTE de memoria — o log do proprio cliente. Devolve (placeid, universeid)."""
    import glob
    import os
    import re as _re
    logdir = os.path.join(os.environ.get("LOCALAPPDATA", ""), "Roblox", "logs")
    logs = sorted(glob.glob(os.path.join(logdir, "*_Player_*_last.log")), key=os.path.getmtime, reverse=True)
    if not logs:
        return None, None
    try:
        with open(logs[0], "r", encoding="utf-8", errors="replace") as fh:
            lines = [ln for ln in fh if "GameJoinLoadTime" in ln]
    except OSError:
        return None, None
    if not lines:
        return None, None
    last = lines[-1]
    mp = _re.search(r"placeid:(\d+)", last)
    mu = _re.search(r"universeid:(\d+)", last)
    return (int(mp.group(1)) if mp else None, int(mu.group(1)) if mu else None)


def resolve_dm_anchored(h, place, game):
    """v1.38 D1: resolve o DataModel por ANCORA — placeId e gameId vem de fora, e o Workspace e' validado
    por CONTEUDO (nome "Workspace", via OFF_INST_NAME=0x68). Nao-circular: nada do esperado sai do acerto."""
    import ctypes as _C
    from ctypes import wintypes as _W

    class _MBI(_C.Structure):
        _fields_ = [("BaseAddress", _C.c_void_p), ("AllocationBase", _C.c_void_p),
                    ("AllocationProtect", _W.DWORD), ("__a", _W.DWORD), ("RegionSize", _C.c_size_t),
                    ("State", _W.DWORD), ("Protect", _W.DWORD), ("Type", _W.DWORD), ("__b", _W.DWORD)]

    k32 = _C.WinDLL("kernel32", use_last_error=True)
    k32.VirtualQueryEx.restype = _C.c_size_t
    PAGE = 4096

    def read(va, n):
        buf = _C.create_string_buffer(n)
        got = _C.c_size_t(0)
        if not k32.ReadProcessMemory(h, _C.c_void_p(va), buf, n, _C.byref(got)) or got.value < n:
            return None
        return buf.raw

    import struct as _st

    def q(va):
        b = read(va, 8)
        return _st.unpack("<Q", b)[0] if b else 0

    def name_of(inst):
        p = q(inst + 0x68)
        if not (0x10000 < p < 0x7FFFFFFFFFFF):
            return None
        b = read(p, 48)
        if not b:
            return None
        n = _st.unpack_from("<I", b, 0)[0]
        if 1 <= n <= 64 and all(32 <= c < 127 for c in b[4:4 + n] if c):
            return b[4:4 + n].decode("latin1")
        e = b.find(b"\x00")
        if 0 < e <= 64 and all(32 <= c < 127 for c in b[:e]):
            return b[:e].decode("latin1")
        return None

    addr, mbi, regs = 0, _MBI(), []
    while k32.VirtualQueryEx(h, _C.c_void_p(addr), _C.byref(mbi), _C.sizeof(mbi)):
        if (mbi.State == 0x1000 and mbi.Type == 0x20000 and mbi.RegionSize >= 0x1000
                and mbi.Protect in (0x04, 0x40, 0x08)):
            regs.append((mbi.BaseAddress or 0, mbi.RegionSize))
        addr = (mbi.BaseAddress or 0) + mbi.RegionSize
        if addr > 0x7FFFFFFFFFFF:
            break

    needle = _st.pack("<Q", place)
    for rb, rs in regs:
        off = 0
        while off < rs:
            b = read(rb + off, PAGE)
            if not b:
                off += PAGE
                continue
            j = b.find(needle)
            while j != -1:
                dm = rb + off + j - 0x1A0
                if q(dm + 0x1A0) == place and q(dm + 0x198) == game:
                    ws = q(dm + 0x168)
                    if ws and name_of(ws) == "Workspace":
                        return {"dm": dm, "workspace": ws, "workspace_name": "Workspace"}
                j = b.find(needle, j + 1)
            off += PAGE
    return None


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
        # v1.38 D1: caminho NOVO (ancorado, nao-circular). placeId+universeId vem do LOG do cliente (ou de
        # HV_PLACEID/HV_GAMEID para a contraprova); a memoria apenas CONFIRMA, com o nome do Workspace.
        import os
        place = int(os.environ["HV_PLACEID"]) if os.environ.get("HV_PLACEID") else None
        game = int(os.environ["HV_GAMEID"]) if os.environ.get("HV_GAMEID") else None
        if place is None or game is None:
            lp, lu = _newest_player_log_place()
            place = place if place is not None else lp
            game = game if game is not None else lu
        path = "chain_old"
        anchored = None
        if place and game:
            anchored = resolve_dm_anchored(h, place, game)
            if anchored:
                path = "anchored(log+studio)"
        if anchored:
            dm = anchored["dm"]
            out = {"ok": True, "path": path, "module_base": base, "datamodel": dm,
                   "place_id": place, "game_id": game, "workspace": anchored["workspace"],
                   "workspace_name": anchored["workspace_name"],
                   "regions": len(regs), "readable_bytes": sum(r[1] for r in regs)}
            print(json.dumps(out))
            return 0
        fake = read_q(h, base + OFF_FDM_PTR)
        dm = read_q(h, fake + OFF_FDM_REALDM) if fake else None
        out = {"ok": bool(dm), "path": path, "module_base": base, "fake_dm": fake, "datamodel": dm,
               "esp_lidos": {"place": place, "game": game},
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