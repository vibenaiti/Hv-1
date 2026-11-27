#!/usr/bin/env python3
"""hvwalk.py - cadeia viva do cliente: TaskScheduler -> jobs -> WaitingHybridScriptsJob ->
ScriptContext, histograma de protecao das regioes do modulo, e dump de um VA.

Uso:
  python hvwalk.py <pid> --jobs [--find NAME]
  python hvwalk.py <pid> --protect
  python hvwalk.py <pid> --dump VA_HEX --n 0x2000 --out f.bin
"""
import argparse, ctypes, ctypes.wintypes as w, json, struct, sys, os

PROCESS_ALL = 0x1F0FFF
MEM_COMMIT = 0x1000
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = w.HANDLE; k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", w.DWORD), ("__a", w.DWORD), ("RegionSize", ctypes.c_size_t),
                ("State", w.DWORD), ("Protect", w.DWORD), ("Type", w.DWORD), ("__b", w.DWORD)]


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("th32ModuleID", w.DWORD), ("th32ProcessID", w.DWORD),
                ("GlblcntUsage", w.DWORD), ("ProccntUsage", w.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", w.DWORD),
                ("hModule", w.HMODULE), ("szModule", ctypes.c_char * 256), ("szExePath", ctypes.c_char * 260)]


k32.VirtualQueryEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.Module32First.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.Module32Next.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.CreateToolhelp32Snapshot.restype = w.HANDLE; k32.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]

OFF_TS_PTR = 0x8f1e408
OFF_TS_JOBS_START = 0xc8
OFF_TS_JOBS_END = 0xd0


def find_mod(pid, name):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32(); me.dwSize = ctypes.sizeof(MODULEENTRY32)
    ok = k32.Module32First(snap, ctypes.byref(me)); r = (None, None)
    while ok:
        if me.szModule.decode("utf-8", "replace").lower() == name.lower():
            r = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize); break
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap); return r


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--jobs", action="store_true")
    ap.add_argument("--find")
    ap.add_argument("--protect", action="store_true")
    ap.add_argument("--dump"); ap.add_argument("--n", default="0x2000"); ap.add_argument("--out")
    a = ap.parse_args(argv)
    h = k32.OpenProcess(PROCESS_ALL, False, a.pid)
    if not h:
        print(json.dumps({"ok": False, "err": ctypes.get_last_error()})); return 1
    base, size = find_mod(a.pid, a.module)

    def rd(addr, n):
        b = ctypes.create_string_buffer(n); got = ctypes.c_size_t(0)
        if not k32.ReadProcessMemory(h, ctypes.c_void_p(addr), b, n, ctypes.byref(got)):
            return b.raw[:got.value] if got.value else b""
        return b.raw[:got.value]

    def rq(addr):
        d = rd(addr, 8); return struct.unpack("<Q", d)[0] if len(d) == 8 else None

    def rstr(addr, n=64):
        d = rd(addr, n); return d.split(b"\x00")[0].decode("latin1", "replace")

    out = {"ok": True, "pid": a.pid, "base": base, "size": size}
    if a.protect:
        hist = {}
        a0 = base
        while a0 < base + size:
            m = MBI()
            if not k32.VirtualQueryEx(h, ctypes.c_void_p(a0), ctypes.byref(m), ctypes.sizeof(m)):
                break
            key = f"state=0x{m.State:X} prot=0x{m.Protect:X}"
            hist[key] = hist.get(key, 0) + m.RegionSize
            a0 = a0 + m.RegionSize
        out["protect_hist"] = hist
    if a.jobs:
        ts = rq(base + OFF_TS_PTR)
        out["ts"] = ts
        if ts:
            lo = rq(ts + OFF_TS_JOBS_START); hi = rq(ts + OFF_TS_JOBS_END)
            out["jobs_range"] = [lo, hi]
            jobs = []
            if lo and hi and hi > lo:
                n = (hi - lo) // 8
                for i in range(n):
                    j = rq(lo + i * 8)
                    if not j:
                        continue
                    nm = rstr(rq(j + 0x18)) if rq(j + 0x18) else "?"
                    rec = {"i": i, "job": j, "name": nm}
                    if a.find and a.find.lower() in nm.lower():
                        rec["p198"] = rq(j + 0x198); rec["p1c0"] = rq(j + 0x1C0)
                        if rec["p1c0"]:
                            rec["sc_p60"] = rq(rec["p1c0"] + 0x60)
                    jobs.append(rec)
            out["jobs"] = jobs
            out["job_count"] = len(jobs)
    if a.dump:
        va = int(a.dump, 16); n = int(a.n, 16)
        d = rd(va, n)
        out["dump_va"] = hex(va); out["dump_got"] = len(d)
        if a.out and d:
            os.makedirs(os.path.dirname(a.out), exist_ok=True)
            open(a.out, "wb").write(d); out["out"] = a.out
    print(json.dumps(out, indent=1)); return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
