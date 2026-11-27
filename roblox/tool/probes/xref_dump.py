#!/usr/bin/env python3
"""xref_dump.py - analise offline de um dump do memdump.py: strings + xref RIP-relativo.

Uso:
  python xref_dump.py C:/hv/dumps/roblox_13664.bin --needle "bytecode version mismatch" \
      --needle "RSB1" [--rva 0x266A470] [--xref] [--limit 40]
"""
import argparse, json, sys
import numpy as np


def load(dump):
    with open(dump + ".map.json") as f:
        m = json.load(f)
    blob = open(dump, "rb").read()
    return m, blob


def off_to_va(m, i):
    acc = 0
    for r in m["regions"]:
        if acc + r["size"] > i:
            return r["va"] + (i - acc)
        acc += r["size"]
    return None


def find_needle(m, blob, nd, limit):
    nb = nd.encode()
    out, i = [], blob.find(nb)
    while i >= 0 and len(out) < limit:
        va = off_to_va(m, i)
        out.append({"va": va, "rva": va - m["base"] if va else None})
        i = blob.find(nb, i + 1)
    return out


def xref(m, blob, targets):
    res = {t: [] for t in targets}
    acc = 0
    for r in m["regions"]:
        seg = blob[acc:acc + r["size"]]
        acc += r["size"]
        if len(seg) < 8:
            continue
        b = np.frombuffer(seg, dtype=np.uint8)
        n = len(b) - 7
        d = np.zeros(n, dtype=np.int64)
        for k in range(4):
            d += b[k:k + n].astype(np.int64) << (8 * k)
        d[d >= (1 << 31)] -= (1 << 32)
        idx = np.arange(n, dtype=np.int64)
        resolved = d + idx + 4 + np.int64(r["va"])
        for t in targets:
            hits = np.nonzero(resolved == t)[0]
            for i in hits:
                if (int(b[i - 1]) & 0xC7) == 0x05:
                    res[t].append({"ref_va": int(r["va"] + i - 4),
                                   "ref_rva": int(r["va"] + i - 4 - m["base"]),
                                   "modrm": int(b[i - 1])})
    return res


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("--needle", action="append", default=[])
    ap.add_argument("--rva", action="append", default=[])
    ap.add_argument("--xref", action="store_true")
    ap.add_argument("--limit", type=int, default=40)
    a = ap.parse_args(argv)
    m, blob = load(a.dump)
    out = {"ok": True, "base": m["base"], "blob": len(blob), "regions": len(m["regions"])}
    targets = []
    if a.needle:
        out["strings"] = {}
        for nd in a.needle:
            hits = find_needle(m, blob, nd, a.limit)
            out["strings"][nd] = hits
            targets.extend(h["va"] for h in hits)
    for rv in a.rva:
        targets.append(m["base"] + int(rv, 16))
    if a.xref:
        out["xref"] = {hex(t): v for t, v in xref(m, blob, targets).items()}
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
