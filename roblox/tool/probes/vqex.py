#!/usr/bin/env python
"""vqex.py — enumeracao de REGIOES de memoria via VirtualQueryEx (read-only) para o hv_surface.

Por que um probe e nao o hv2ctl: o hv2ctl expoe `protmap` AGREGADO (state/type/protect -> MB e count),
sem base/size por regiao. O MCP continua wrapper fino: a medicao crua fica aqui (ctypes), e o modulo
surface.js so' normaliza e classifica.

Uso: vqex.py <pid> [--max-regions N] [--filter all|commit|rwx|writable|exec]
Saida: UMA linha JSON (contrato do probe):
  {ok, pid, regions_total, regions:[{base,size,state,protect,type}], filtered_n, writable_executable:[...],
   counts:{state:{}, type:{}, protect:{}}, heap:{regions, committed_bytes, method}, max_regions, truncated}

Read-only: so' OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ) + VirtualQueryEx. Nenhuma escrita.
"""
import ctypes
import ctypes.wintypes as wt
import json
import sys

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
MEM_COMMIT = 0x1000
MEM_RESERVE = 0x2000
MEM_FREE = 0x10000
PAGE_NOACCESS = 0x01
PAGE_RWX = 0x40
PAGE_EXECUTE = 0x10
PAGE_EXECUTE_READ = 0x20
PAGE_EXECUTE_READWRITE = 0x40
PAGE_EXECUTE_WRITECOPY = 0x80
PAGE_READWRITE = 0x04
PAGE_WRITECOPY = 0x08
MEM_PRIVATE = 0x20000
MEM_MAPPED = 0x40000
MEM_IMAGE = 0x1000000

STATE = {MEM_COMMIT: "commit", MEM_RESERVE: "reserve", MEM_FREE: "free"}
TYPE = {MEM_PRIVATE: "private", MEM_MAPPED: "mapped", MEM_IMAGE: "image"}
PROT = {
    0x00: "?", 0x01: "na", 0x02: "r", 0x04: "rw", 0x08: "wc",
    0x10: "x", 0x20: "rx", 0x40: "rwx", 0x80: "wcx",
}


class MBI(ctypes.Structure):
    _fields_ = [
        ("BaseAddress", ctypes.c_void_p),
        ("AllocationBase", ctypes.c_void_p),
        ("AllocationProtect", wt.DWORD),
        ("__alignment1", wt.DWORD),
        ("RegionSize", ctypes.c_size_t),
        ("State", wt.DWORD),
        ("Protect", wt.DWORD),
        ("Type", wt.DWORD),
        ("__alignment2", wt.DWORD),
    ]


class MODULEINFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p), ("SizeOfImage", wt.DWORD), ("EntryPoint", ctypes.c_void_p)]


LIST_MODULES_ALL = 0x03
psapi = ctypes.WinDLL("psapi", use_last_error=True)


def modules_of(h):
    """Lista COMPLETA de modulos carregados (EnumProcessModulesEx + GetModuleInformation)."""
    try:
        arr = (ctypes.c_void_p * 2048)()
        needed = wt.DWORD(0)
        if not psapi.EnumProcessModulesEx(h, ctypes.byref(arr), ctypes.sizeof(arr), ctypes.byref(needed), LIST_MODULES_ALL):
            return {"ok": False, "error": "EnumProcessModulesEx falhou (err=%d)" % ctypes.get_last_error(), "modules": []}
        n = int(needed.value // ctypes.sizeof(ctypes.c_void_p))
        out = []
        for i in range(min(n, 2048)):
            base = arr[i]
            mi = MODULEINFO()
            if not psapi.GetModuleInformation(h, ctypes.c_void_p(base), ctypes.byref(mi), ctypes.sizeof(mi)):
                continue
            nm = ctypes.create_unicode_buffer(260)
            psapi.GetModuleBaseNameW(h, ctypes.c_void_p(base), nm, 260)
            full = ctypes.create_unicode_buffer(1024)
            path_ok = psapi.GetModuleFileNameExW(h, ctypes.c_void_p(base), full, 1024)
            out.append({"name": nm.value, "base": "0x%X" % int(base), "size": int(mi.SizeOfImage),
                        "path": full.value if path_ok else None})
        return {"ok": True, "modules": out, "n": len(out), "n_total": n, "n_returned": len(out),
                "truncated": n > 2048}
    except Exception as exc:  # noqa: BLE001
        return {"ok": False, "error": str(exc)[:160], "modules": []}


def main():
    if len(sys.argv) < 2:
        print(json.dumps({"ok": False, "error": "uso: vqex.py <pid> [--max-regions N] [--filter ...]"}))
        return 2
    try:
        pid = int(sys.argv[1])
    except ValueError:
        print(json.dumps({"ok": False, "error": "pid invalido"}))
        return 2
    max_regions = 400
    filt = "all"
    no_regions = "--no-regions" in sys.argv
    for i, a in enumerate(sys.argv):
        if a == "--max-regions" and i + 1 < len(sys.argv):
            max_regions = max(1, min(20000, int(sys.argv[i + 1])))
        if a == "--filter" and i + 1 < len(sys.argv):
            filt = sys.argv[i + 1]

    h = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        err = ctypes.get_last_error()
        print(json.dumps({"ok": False, "pid": pid, "error": "OpenProcess falhou (err=%d)" % err}))
        return 3
    try:
        regions = []
        addr = 0
        mods = modules_of(h)
        max_addr = (1 << 47)  # espaco de usuario x64; o loop para no primeiro VirtualQueryEx que falhar
        counts = {"state": {}, "type": {}, "protect": {}}
        heap_regions = 0
        heap_bytes = 0
        while (not no_regions) and addr < max_addr:
            mbi = MBI()
            got = k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi))
            if not got:
                break
            base = int(mbi.BaseAddress or 0)
            size = int(mbi.RegionSize or 0)
            st = STATE.get(mbi.State, "0x%x" % mbi.State)
            ty = TYPE.get(mbi.Type, "0x%x" % mbi.Type)
            pr = PROT.get(mbi.Protect & 0xFF, "0x%x" % mbi.Protect)
            counts["state"][st] = counts["state"].get(st, 0) + 1
            counts["type"][ty] = counts["type"].get(ty, 0) + 1
            counts["protect"][pr] = counts["protect"].get(pr, 0) + 1
            if mbi.State == MEM_COMMIT:
                # proxy de heap: private + commit + leitura/escrita (o HeapWalk exigiria suspender threads)
                if ty == "private" and (mbi.Protect & 0xFF) in (PAGE_READWRITE, PAGE_WRITECOPY, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_WRITECOPY):
                    heap_regions += 1
                    heap_bytes += size
                regions.append({"base": "0x%X" % base, "size": size, "state": st, "protect": pr, "type": ty})
            if size <= 0:
                break
            addr = base + size
            if addr <= base:
                break
    finally:
        k32.CloseHandle(h)

    rwx = [r for r in regions if "w" in r["protect"] and "x" in r["protect"]]
    if filt == "commit":
        sel = regions
    elif filt == "rwx":
        sel = rwx
    elif filt == "exec":
        sel = [r for r in regions if "x" in r["protect"]]
    elif filt == "writable":
        sel = [r for r in regions if "w" in r["protect"]]
    else:
        sel = regions
    sel = sorted(sel, key=lambda r: -r["size"])
    out = {
        "ok": True,
        "pid": pid,
        "regions_total": len(regions),
        "regions_commit_bytes": sum(r["size"] for r in regions),
        "filter": filt,
        "filtered_n": len(sel),
        "truncated": len(sel) > max_regions,
        "max_regions": max_regions,
        "regions": sel[:max_regions],
        "writable_executable": rwx[:200],
        "modules": mods.get("modules", []),
        "modules_n": mods.get("n", 0),
        "modules_total": mods.get("n_total", None),
        "modules_returned": mods.get("n_returned", None),
        "modules_truncated": mods.get("truncated", None),
        "modules_basis": "measured" if mods.get("ok") else "unavailable",
        "modules_error": mods.get("error"),
        "regions_skipped": no_regions,
        "counts": counts,
        "heap": {
            "regions": heap_regions,
            "committed_bytes": heap_bytes,
            "method": "private+commit+rw (proxy; HeapWalk exigiria suspender as threads do alvo)",
        },
    }
    print(json.dumps(out))
    return 0


if __name__ == "__main__":
    sys.exit(main())