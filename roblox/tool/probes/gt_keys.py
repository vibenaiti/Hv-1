# gt_keys.py — enumera as chaves da tabela de globais (gt=*(L+0x78)) e mostra tt do valor.
# Serve para escolher, por MEDICAO, uma funcao global usavel como sonda de execucao
# (precisa ser funcao e devolver string, para dar test_output legivel).
import ctypes, struct, sys, subprocess, json
from ctypes import wintypes

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
PROC = 0x0410 | 0x0010
TBL_tt, TBL_lsize, TBL_node = 0x00, 0x05, 0x28
TV_tt, TV_SIZE, NODE = 0x0C, 0x10, 0x20
TS_len, TS_data = 0x14, 0x18

def rpm(hp, va, n):
    buf = ctypes.create_string_buffer(n); got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(hp, ctypes.c_void_p(va), buf, n, ctypes.byref(got)) or got.value != n:
        return None
    return buf.raw

def main():
    pid = int(sys.argv[1]); gt = int(sys.argv[2], 0)
    hp = k32.OpenProcess(PROC, False, pid)
    if not hp:
        print(json.dumps({"error": "OpenProcess falhou", "pid": pid, "err": ctypes.get_last_error()}))
        return 1
    hdr = rpm(hp, gt, 0x40)
    if not hdr or hdr[0] != 6:
        print(json.dumps({"error": "gt nao e' LuaTable", "gt": hex(gt),
                          "tt": (hdr[0] if hdr else None)}))
        return 1
    print("gt tt=%d lsizenode=%d node=0x%X sizearray=%d" % (
        hdr[0], hdr[5], struct.unpack_from('<Q', hdr, TBL_node)[0],
        struct.unpack_from('<i', hdr, 0x08)[0]))
    nodes = 1 << hdr[5]
    np = struct.unpack_from('<Q', hdr, TBL_node)[0]
    out = []
    blk = rpm(hp, np, nodes * NODE)
    for i in range(nodes):
        nd = blk[i * NODE:(i + 1) * NODE]
        kptr = struct.unpack_from('<Q', nd, TV_SIZE)[0]
        ktt = struct.unpack_from('<i', nd, TV_SIZE + TV_tt)[0]
        vptr = struct.unpack_from('<Q', nd, 0)[0]
        vtt = struct.unpack_from('<i', nd, TV_tt)[0]
        key = None
        if ktt == 5 and kptr:
            ln = struct.unpack('<i', rpm(hp, kptr + TS_len, 4))[0]
            if 0 < ln < 64:
                key = rpm(hp, kptr + TS_data, ln).decode('latin1', 'replace')
        if key is None and kptr:
            # chave nao-string (numero): guarda o valor cru
            key = "<tt=%d:0x%X>" % (ktt, kptr)
        if key is None:
            continue
        out.append({"key": key, "val_tt": vtt, "val": vptr,
                    "node": np + i * NODE, "key_tt": ktt})
    print(json.dumps(out, indent=0)[:6000])
    print("\nresumo: %d chaves; por tt do valor:" % len(out))
    agg = {}
    for r in out:
        agg[r["val_tt"]] = agg.get(r["val_tt"], 0) + 1
    print(sorted(agg.items()))
    print("funcoes (tt=7):", [r["key"] for r in out if r["val_tt"] == 7])
    return 0

sys.exit(main())