#!/usr/bin/env python3
# Le a cadeia do DataModel por fora (hv_mem read) e imprime place/game/job.
import json, subprocess, sys

PID = sys.argv[1] if len(sys.argv) > 1 else "20300"
BASE = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x7FF6A8AE0000
MEM = r"C:\hv\hv_mem.exe"

def rd(addr, n):
    out = subprocess.run([MEM, "read", PID, hex(addr), str(n)],
                         capture_output=True, text=True).stdout.strip()
    try:
        j = json.loads(out)
    except Exception:
        return None, out
    if not j.get("ok"):
        return None, j.get("error")
    return bytes.fromhex(j["hex"]), ""

def q(addr):
    b, e = rd(addr, 8)
    if b is None:
        return None
    return int.from_bytes(b, "little")

def is_ptr(v):
    return v is not None and 0x10000 <= v < 0x7FFFFFFFFFFF

fdm = q(BASE + 0x8f8e968)
print("fdm_slot_ptr =", hex(fdm) if fdm else None, "is_ptr", is_ptr(fdm))
if not is_ptr(fdm):
    sys.exit("parou: fdm nulo (client na home?)")
dm = q(fdm + 0x1f8)
print("datamodel   =", hex(dm) if dm else None, "is_ptr", is_ptr(dm))
if not is_ptr(dm):
    sys.exit("parou: dm nulo")
place = q(dm + 0x1a0)
game = q(dm + 0x198)
jobptr = q(dm + 0x108)
print("place_id    =", place)
print("game_id     =", game)
print("jobid_ptr   =", hex(jobptr) if jobptr else None)
if is_ptr(jobptr):
    # regra inline-ascii (mesma do payload): prefixo imprimivel ate o 1o nao imprimivel
    raw, _ = rd(jobptr, 64)
    if raw:
        out = bytearray()
        for c in raw:
            if c < 0x20 or c > 0x7E: break
            out.append(c)
        print("job_id      =", out.decode("ascii") if len(out) >= 8 else "?")
