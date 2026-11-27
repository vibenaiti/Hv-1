"""po_ids.py — varredura READ-ONLY por um valor de 64 bits em regioes MEM_PRIVATE do alvo.
Uso: po_ids.py <pid> <valor_decimal> [max_hits]
Saida: um JSON por invocacao (hits com dump de 96 B em volta).
Disciplina: VirtualQueryEx regiao a regiao, leitura de no maximo 1 MiB, sem cruzar pagina ilegivel;
nunca escreve. Serve para ancorar o placeId (dado do DataModel) sem depender da deteccao de VM.
"""
import ctypes, json, sys
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wintypes.DWORD), ("PartitionId", wintypes.WORD),
                ("RegionSize", ctypes.c_size_t), ("State", wintypes.DWORD),
                ("Protect", wintypes.DWORD), ("Type", wintypes.DWORD)]

PAGE_NOACCESS = 0x01; PAGE_GUARD = 0x100
READABLE = (0x02, 0x04, 0x08, 0x20, 0x40, 0x80)
MEM_COMMIT = 0x1000; MEM_PRIVATE = 0x20000

def main():
    pid = int(sys.argv[1]); needle = int(sys.argv[2]); maxhits = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    k32.OpenProcess.restype = ctypes.c_void_p
    h = k32.OpenProcess(0x0410, False, pid)          # QUERY_INFORMATION | VM_READ
    if not h:
        print(json.dumps({"ok": False, "error": "OpenProcess err=%d" % ctypes.get_last_error()})); return 1
    pat = needle.to_bytes(8, "little")
    hits, scanned, regions, rpm_fail = [], 0, 0, 0
    addr = 0
    mbi = MBI()
    while k32.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
        base = mbi.BaseAddress or 0
        size = mbi.RegionSize or 0
        if size == 0: break
        prot_ok = (mbi.State == MEM_COMMIT and mbi.Type == MEM_PRIVATE
                   and not (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
                   and (mbi.Protect & sum(READABLE)))
        if prot_ok:
            regions += 1
            off = 0
            while off < size:
                chunk = min(0x100000, size - off)
                buf = ctypes.create_string_buffer(chunk)
                got = ctypes.c_size_t(0)
                ok = k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(base + off), buf, chunk, ctypes.byref(got))
                if ok and got.value == chunk:
                    scanned += chunk
                    data = buf.raw
                    start = 0
                    while True:
                        i = data.find(pat, start)
                        if i < 0: break
                        va = base + off + i
                        if len(hits) < maxhits:
                            before = ctypes.create_string_buffer(64); g1 = ctypes.c_size_t(0)
                            k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va - 64), before, 64, ctypes.byref(g1))
                            after = ctypes.create_string_buffer(64); g2 = ctypes.c_size_t(0)
                            k32.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), after, 64, ctypes.byref(g2))
                            hits.append({"va": va, "before_hex": before.raw[:g1.value].hex(),
                                         "after_hex": after.raw[:g2.value].hex()})
                        else:
                            hits.append({"va": va, "omitted": True})
                        start = i + 1
                else:
                    rpm_fail += 1
                off += chunk
        addr = base + size
        if addr > 0x7FFFFFFFFFFF: break
    k32.CloseHandle(ctypes.c_void_p(h))
    print(json.dumps({"ok": True, "pid": pid, "needle": str(needle), "hits_total": len(hits),
                      "scanned_bytes": scanned, "regions": regions, "rpm_failures": rpm_fail,
                      "hits": hits[:maxhits]}, indent=1))
    return 0

sys.exit(main())