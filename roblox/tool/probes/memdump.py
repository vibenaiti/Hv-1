#!/usr/bin/env python3
"""memdump.py - dump das regioes legiveis de um modulo (memoria viva) + mapa, e xref por RIP-relativo.

Motivo: byte-scan de "lea reg,[rip+disp32]" com padrao literal da 0 hits e mente; o instrumento
correto e resolver o disp32 (target = instr_end + disp32) para CADA posicao. Vetorizado com numpy.

Uso:
  python memdump.py <pid> --module RobloxPlayerBeta.exe --out C:/hv/dumps/roblox.bin \
      [--needle "bytecode version mismatch"]... [--xref] [--no-dump]

Saida: JSON de uma linha (nada de texto solto). Sem dependencia alem de numpy (Blender python tem).
"""
import argparse, ctypes, ctypes.wintypes as w, json, os, struct, sys
import numpy as np

PROCESS_ALL = 0x1F0FFF
MEM_COMMIT = 0x1000
PAGE_NOACCESS = 0x01
PAGE_GUARD = 0x100

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = w.HANDLE
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                  ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", w.DWORD), ("__a", w.DWORD),
                ("RegionSize", ctypes.c_size_t), ("State", w.DWORD),
                ("Protect", w.DWORD), ("Type", w.DWORD), ("__b", w.DWORD)]


k32.VirtualQueryEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t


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
TH32CS_SNAPMODULE = 0x8
TH32CS_SNAPMODULE32 = 0x10


def open_proc(pid):
    h = k32.OpenProcess(PROCESS_ALL, False, pid)
    if not h:
        print(json.dumps({"ok": False, "error": "OpenProcess", "err": ctypes.get_last_error()}), flush=True)
        sys.exit(1)
    return h


def read(h, addr, size):
    buf = ctypes.create_string_buffer(size)
    n = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(h, ctypes.c_void_p(addr), buf, size, ctypes.byref(n)):
        return buf.raw[:n.value] if n.value else b""
    return buf.raw[:n.value]


def regions(h, lo, hi):
    out, a = [], lo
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


def find_mod(h, pid, name):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    me = MODULEENTRY32(); me.dwSize = ctypes.sizeof(MODULEENTRY32)
    ok = k32.Module32First(snap, ctypes.byref(me))
    while ok:
        if me.szModule.decode("utf-8", "replace").lower() == name.lower():
            base = ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value
            k32.CloseHandle(snap)
            return base, me.modBaseSize
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return None, None


def xref_scan(data, va0, targets):
    """Retorna {target_va: [(ref_va, modrm)]} para refs RIP-relativas cujo alvo esta em targets."""
    res = {t: [] for t in targets}
    if len(data) < 8:
        return res
    b = np.frombuffer(data, dtype=np.uint8)
    n = len(b) - 7
    d = np.zeros(n, dtype=np.int64)
    for k in range(4):
        d += b[k:k + n].astype(np.int64) << (8 * k)
    d[d >= (1 << 31)] -= (1 << 32)               # disp32 assinado
    idx = np.arange(n, dtype=np.int64)
    resolved = d + idx + 4 + va0                  # va da instrucao seguinte + disp
    for t in targets:
        hits = np.nonzero(resolved == t)[0]
        for i in hits:
            modrm = int(b[i - 1])
            if (modrm & 0xC7) == 0x05:
                res[t].append((int(va0 + i - 4), modrm))
    return res


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--out", default="")
    ap.add_argument("--needle", action="append", default=[])
    ap.add_argument("--target-rva", action="append", default=[])
    ap.add_argument("--no-dump", action="store_true")
    ap.add_argument("--xref", action="store_true")
    a = ap.parse_args(argv)
    h = open_proc(a.pid)
    base, size = find_mod(h, a.pid, a.module)
    if not base:
        print(json.dumps({"ok": False, "error": "modulo", "wanted": a.module}), flush=True)
        return 1
    regs = regions(h, base, base + size)
    out = {"ok": True, "pid": a.pid, "module": a.module, "base": base, "size": size,
           "regions": len(regs), "readable_bytes": sum(r[1] for r in regs)}
    # le tudo (chunked <= 1MiB) preservando mapa
    bufs, maps = [], []
    for st, sz, prot in regs:
        off = 0; got = b""
        while off < sz:
            step = min(1 << 20, sz - off)
            d = read(h, st + off, step)
            if not d:
                break
            got += d; off += len(d)
            if len(d) < step:
                break
        if got:
            maps.append({"va": st, "size": len(got), "protect": prot})
            bufs.append(got)
    blob = b"".join(bufs)
    out["captured_bytes"] = len(blob)
    # strings
    if a.needle:
        out["strings"] = {}
        for nd in a.needle:
            nb = nd.encode()
            pos = []; i = blob.find(nb)
            while i >= 0 and len(pos) < 16:
                # mapeia offset de arquivo -> va
                acc = 0
                for m in maps:
                    if acc + m["size"] > i:
                        pos.append({"va": m["va"] + (i - acc), "rva": m["va"] + (i - acc) - base}); break
                    acc += m["size"]
                i = blob.find(nb, i + 1)
            out["strings"][nd] = pos
    # dump
    if a.out and not a.no_dump:
        os.makedirs(os.path.dirname(a.out), exist_ok=True)
        with open(a.out, "wb") as f:
            f.write(blob)
        with open(a.out + ".map.json", "w") as f:
            json.dump({"base": base, "size": size, "regions": maps}, f)
        out["dump"] = a.out
        out["dump_bytes"] = len(blob)
    # xref
    targets = []
    for rv in a.target_rva:
        targets.append(base + int(rv, 16))
    if a.needle and a.xref:
        for nd in a.needle:
            for p in out.get("strings", {}).get(nd, []):
                targets.append(p["va"])
    if targets and a.xref:
        acc = 0; allhits = {t: [] for t in targets}
        for m, buf in zip(maps, bufs):
            r = xref_scan(buf, m["va"], targets)
            for t in targets:
                allhits[t].extend(r[t])
        out["xref"] = {hex(t): allhits[t] for t in targets}
    print(json.dumps(out, indent=1), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
