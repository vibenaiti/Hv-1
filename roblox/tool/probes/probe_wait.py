#!/usr/bin/env python3
"""probe_wait.py - espera a janela de legibilidade das 4 ancoras de codigo do cliente.

Por que nao chamar probe_page.py em loop: cada invocacao custa ~0.4 s de interpretador e a janela
que o P1.2b precisa medir e' de dezenas de ms. Aqui o processo e' aberto UMA vez e o laco e'
interno, com periodo configuravel (default 50 ms) -- o mesmo direito de acesso que findstate.py usa
(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ), nenhuma escrita.

Saida: uma linha JSON por tick (para o log) e, ao final, um JSON com {"ok":true,"ticks":N,...}.
exit: 0 = 4/4 legiveis, 2 = modulo ausente, 4 = timeout, 5 = alvo morreu

uso: <python> roblox/tool/probes/probe_wait.py <pid> [--period-ms 50] [--timeout-ms 5000]
"""
import ctypes
import ctypes.wintypes as wt
import json
import sys
import time
import argparse

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
SYNCHRONIZE = 0x00100000
WAIT_TIMEOUT = 0x102

ANCHORS = [
    ("0x2691BD0_loadsafe", 0x2691BD0),
    ("0x26A91B0_luau_execute", 0x26A91B0),
    ("0x7419400_OpcodeLookupTable", 0x7419400),
    ("0x266A470_luaD_throw", 0x266A470),
]


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HMODULE), ("szModule", ctypes.c_wchar * 256), ("szExePath", ctypes.c_wchar * 260)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, wt.LPCVOID, wt.LPVOID, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]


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


def legible(hp, va):
    buf = ctypes.create_string_buffer(4)
    n = ctypes.c_size_t(0)
    ok = k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, 4, ctypes.byref(n))
    return bool(ok), n.value, ctypes.get_last_error(), buf.raw[:4].hex()


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--period-ms", type=int, default=50)
    ap.add_argument("--timeout-ms", type=int, default=5000)
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args(argv)

    mb = module_base(a.pid, a.module)
    if not mb:
        print(json.dumps({"ok": False, "error": "modulo ausente", "pid": a.pid}))
        return 2
    base, size = mb
    hp = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, False, a.pid)
    if not hp:
        print(json.dumps({"ok": False, "error": "openprocess", "err": ctypes.get_last_error()}))
        return 2

    t0 = time.time()
    ticks = 0
    history = []
    while True:
        ticks += 1
        st = {}
        for name, rva in ANCHORS:
            ok, n, err, head = legible(hp, base + rva)
            st[name] = {"ok": bool(ok and n == 4), "err": err, "head": head}
        good = sum(1 for v in st.values() if v["ok"])
        el = int((time.time() - t0) * 1000)
        history.append({"t_ms": el, "ok": good})
        if not a.quiet:
            print(json.dumps({"t_ms": el, "legible": good, "of": len(ANCHORS),
                              "detail": {k: v["head"] for k, v in st.items()}}), flush=True)
        if good == len(ANCHORS):
            out = {"ok": True, "pid": a.pid, "base": hex(base), "ticks": ticks,
                   "window_ms": el, "period_ms": a.period_ms, "anchors": {k: v for k, v in st.items()}}
            print(json.dumps(out))
            k32.CloseHandle(hp)
            return 0
        if el >= a.timeout_ms:
            print(json.dumps({"ok": False, "error": "timeout", "pid": a.pid, "ticks": ticks,
                              "last_legible": good, "anchors": st, "history": history[-20:]}))
            k32.CloseHandle(hp)
            return 4
        if k32.WaitForSingleObject(wt.HANDLE(hp), 0) == 0:
            print(json.dumps({"ok": False, "error": "alvo morreu", "pid": a.pid, "t_ms": el}))
            k32.CloseHandle(hp)
            return 5
        time.sleep(max(0.001, a.period_ms / 1000.0))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))