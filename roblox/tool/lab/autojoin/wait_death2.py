# -*- coding: utf-8 -*-
"""wait_death2.py <pid> [timeout_s] — deteccao de morte pelo PROCESSO EM SI:
OpenProcess(SYNCHRONIZE) + WaitForSingleObject(infinito/timeout) + GetExitCodeProcess.
NAO usa tasklist (nao espera processos atrelados sumirem)."""
import ctypes, sys, time, datetime

k32 = ctypes.windll.kernel32
pid = int(sys.argv[1])
timeout = int(sys.argv[2]) if len(sys.argv) > 2 else 900

SYNCHRONIZE = 0x00100000
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000

h = k32.OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
if not h:
    print('WDS2 OPEN_FAIL pid=%d err=%d' % (pid, k32.GetLastError()), flush=True)
    sys.exit(2)

def iso():
    return datetime.datetime.now().isoformat(timespec='milliseconds')

print('WDS2 armed pid=%d at=%s' % (pid, iso()), flush=True)
t0 = time.time()
r = k32.WaitForSingleObject(h, timeout * 1000)
t1 = time.time()
if r == 0x0:  # WAIT_OBJECT_0 — processo terminou
    code = ctypes.c_ulong(0)
    k32.GetExitCodeProcess(h, ctypes.byref(code))
    print('DEATH2 pid=%d at=%s code=0x%08X alive_s=%.3f det_lat_ms=%.0f'
          % (pid, iso(), code.value & 0xFFFFFFFF, t1 - t0, (t1 - t0) * 1000), flush=True)
    sys.exit(0)
elif r == 0x102:  # WAIT_TIMEOUT
    print('WDS2 TIMEOUT pid=%d at=%s' % (pid, iso()), flush=True)
    sys.exit(1)
else:
    print('WDS2 RET=0x%X err=%d' % (r, k32.GetLastError()), flush=True)
    sys.exit(3)
