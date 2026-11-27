#!/usr/bin/env python3
"""d1_ts_jobs.py — D1 v1.40: enumeracao de jobs do TaskScheduler (read-only) e o vinculo do WHSJ.

Cadeia (medida no skill, re-medida aqui):
  TS = *(base+OFF_TS_PTR) ; lista de jobs em TS+0xC8 (vetor {start,end} em TS+0xC8/..)
  cada job tem nome em *(job+0x18) (char*)
  WaitingHybridScriptsJob do JOGO: *(job+0x198) = FakeDataModel, *(job+0x1C0) = ScriptContext,
  e *(sc+0x60) == DataModel (o do jogo). O do MENU nao fecha essa ultima igualdade.

Uso: d1_ts_jobs.py <pid> [--max 40] [--dump]
"""
import ctypes as C
import json
import struct
import subprocess
import sys
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
OFF_TS_PTR = 0x8F1E408
OFF_TS_JOBS_START = 0xC8
OFF_TS_JOBS_END = 0xD0
OFF_JOB_NAME = 0x18
OFF_JOB_FDM = 0x198
OFF_JOB_SC = 0x1C0
OFF_SC_DM = 0x60
LO, HI = 0x10000, 0x7FFFFFFFFFFF


def main():
    pid = int(sys.argv[1])
    mx = 40
    if "--max" in sys.argv:
        mx = int(sys.argv[sys.argv.index("--max") + 1])
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    h = k32.OpenProcess(0x0410, False, pid)
    if not h:
        print(f"TS FAIL OpenProcess err={C.get_last_error()}")
        return 2
    st = {"ok": 0, "fail": 0, "bytes": 0}

    def rd(va, n):
        bb = C.create_string_buffer(n)
        g = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), bb, n, C.byref(g)) and g.value >= n:
            st["ok"] += 1
            st["bytes"] += n
            return bb.raw
        st["fail"] += 1
        return None

    def q(va):
        b = rd(va, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    def cstr(va, n=64):
        b = rd(va, n)
        if not b:
            return None
        e = b.find(b"\0")
        return b[:e].decode("latin1") if e > 0 else None

    cli = subprocess.run([HV2CTL, "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in cli.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    # DataModel real, por instrumento independente (aob_live)
    dm = 0
    py = r"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
    ao = subprocess.run([py, "roblox/tool/probes/aob_live.py", str(pid), "dm"],
                        capture_output=True, text=True, timeout=300).stdout
    for line in ao.splitlines():
        line = line.strip()
        if line.startswith("{"):
            dm = json.loads(line).get("datamodel", 0)
    print(f"TS pid={pid} base=0x{base:X} dm(aob_live)=0x{dm:X}")

    TS = q(base + OFF_TS_PTR)
    print(f"TS *(base+0x{OFF_TS_PTR:X}) = 0x{TS:X} ptr_plausivel={LO < TS < HI}")
    if not (LO < TS < HI):
        print("TS VERDICT SEM_TS")
        return 3
    s = q(TS + OFF_TS_JOBS_START)
    e = q(TS + OFF_TS_JOBS_END)
    print(f"TS lista jobs s=0x{s:X} e=0x{e:X} n={((e - s) // 8) if (LO < s < HI and e > s) else 0}")
    if not (LO < s < HI and e > s and (e - s) // 8 < 4096):
        # segunda forma: TS+0xC8 guarda o INICIO do vetor (start/end inline)
        s2, e2 = q(TS + OFF_TS_JOBS_START), q(TS + OFF_TS_JOBS_END)
        print(f"TS forma alternativa start/end inline: s=0x{s2:X} e=0x{e2:X}")
        print("TS VERDICT LISTA_NAO_FECHOU")
        return 3

    n = (e - s) // 8
    names = {}
    whsj = []
    for i in range(min(n, 4096)):
        job = q(s + i * 8)
        if not (LO < job < HI):
            continue
        nm = cstr(q(job + OFF_JOB_NAME))
        if nm is None:
            continue
        names[nm] = names.get(nm, 0) + 1
        if nm == "WaitingHybridScriptsJob":
            fdm = q(job + OFF_JOB_FDM)
            sc = q(job + OFF_JOB_SC)
            dm_sc = q(sc + OFF_SC_DM) if (LO < sc < HI) else 0
            whsj.append((i, job, fdm, sc, dm_sc))
            print(f"TS WHSJ idx={i} job=0x{job:X} fdm(0x198)=0x{fdm:X} sc(0x1C0)=0x{sc:X} "
                  f"sc+0x60=0x{dm_sc:X} == dm? {dm_sc == dm}")
    print(f"TS jobs_nomeados={len(names)} WaitingHybridScriptsJob={len(whsj)}")
    print("TS nomes: " + ", ".join(f"{k}x{v}" for k, v in sorted(names.items(), key=lambda x: -x[1])[:18]))
    if "--dump" in sys.argv:
        for i, job, fdm, sc, dm_sc in whsj:
            blob = rd(job, 0x200)
            if blob:
                for k in range(0, 0x200, 16):
                    print(f"   job+0x{k:03X}: {blob[k:k+16].hex()}")
    print(f"TS leituras_ok={st['ok']} falhas={st['fail']} bytes={st['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
