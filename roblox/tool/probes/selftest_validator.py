"""selftest_validator.py - controle POSITIVO do validador de lua_State do stack_scan.py.

Monta uma "pilha" falsa na NOSSA memoria contendo um qword = lua_State real (medido por findstate),
e roda o stack_scan contra ela. Se o validador estiver correto, ele TEM de encontrar exatamente esse
candidato; sem isso, um "0 candidatos" no cliente nao distingue ausencia de bug.

uso: python selftest_validator.py <pid_do_cliente>  (o pid so' serve de fonte do L real)
"""
import ctypes, subprocess, sys, json
import ctypes.wintypes as wt

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

sys.path.insert(0, r"C:\Users\Administrator\work\hv-1\roblox\tool\probes")
import stack_scan as ss

PY = sys.executable
CLIENT = int(sys.argv[1])

# 1) L real, medido pelo findstate no cliente
out = subprocess.run([PY, r"C:\Users\Administrator\work\hv-1\roblox\tool\probes\findstate.py", str(CLIENT)],
                     capture_output=True, text=True).stdout
d = json.loads(out)
sv = [s for s in d["survivors"] if s.get("t4_game_vm")] or d["survivors"]
L = sv[0]["state_va"]
print("L real (findstate) = 0x%X" % L)

# 2) "pilha" falsa alocada NO ALVO (o validador le o ponteiro dentro do processo escaneado)
k32.OpenProcess.restype = wt.HANDLE
h = k32.OpenProcess(0x1F0FFF, False, CLIENT)
k32.VirtualAllocEx.restype = ctypes.c_void_p
addr = k32.VirtualAllocEx(wt.HANDLE(h), None, 0x1000, 0x3000, 0x04)   # COMMIT|RESERVE, READWRITE
buf = (ctypes.c_ulonglong * 32)()
for i in range(32):
    buf[i] = 0xDEADBEEF00000000 + i
buf[2] = L          # offset +0x10
buf[6] = L          # offset +0x30 (alinhado ao passo 16)
written = ctypes.c_size_t(0)
ok = k32.WriteProcessMemory(wt.HANDLE(h), ctypes.c_void_p(addr), ctypes.byref(buf), 256, ctypes.byref(written))
print("pilha falsa alocada em 0x%X no ALVO (wpm=%s, %d B, L em +0x10 e +0x30)" % (addr, ok, written.value))

# 3) roda o stack_scan contra o ALVO
r = subprocess.run([PY, r"C:\Users\Administrator\work\hv-1\roblox\tool\probes\stack_scan.py", str(CLIENT),
                    "--rsp", hex(addr), "--len", "0x100", "--step", "16", "--state", hex(L)],
                   capture_output=True, text=True)
print(r.stdout.strip())
cands = r.stdout.count("LUA_STATE")
ok = (cands >= 2) and ("ENCONTRADA" in r.stdout)
print("SELFTEST=%s (candidatos=%d)" % ("PASS" if ok else "FAIL", cands))
sys.exit(0 if ok else 1)