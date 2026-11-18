#!/usr/bin/env python3
"""gen_update_origin.py — gera um origin de UPDATE para o hv-1 (bancada, nao e' o produto).

Uso:
    python gen_update_origin.py <candidato.exe> <origin_dir> [--chunk 4096] [--version X.Y] [--base exe]

Escreve, em <origin_dir>/update/:
    manifest.txt     version=, sha256=, size=, chunk=, c0=<sha>, c1=<sha>, ...
    chunk/<i>        o chunk i do candidato

O updater do hv-1 (`hv_dr --check-update --update-origin <url>`) compara o binario local com esses
hashes e baixa SO' os chunks divergentes — e' o delta. Com --base, o script reporta quantos chunks
divergem do binario atual e quantos bytes isso significa (o numero que o log do updater tambem da').
"""
import argparse
import hashlib
import os
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("candidate")
    ap.add_argument("origin")
    ap.add_argument("--chunk", type=int, default=4096)
    ap.add_argument("--version", default="1.7")
    ap.add_argument("--base", default=None)
    a = ap.parse_args()

    data = open(a.candidate, "rb").read()
    chunk = a.chunk
    nchunks = (len(data) + chunk - 1) // chunk
    updir = os.path.join(a.origin, "update")
    os.makedirs(os.path.join(updir, "chunk"), exist_ok=True)

    sha = hashlib.sha256(data).hexdigest()
    lines = ["version=%s" % a.version, "sha256=%s" % sha, "size=%d" % len(data), "chunk=%d" % chunk]
    for i in range(nchunks):
        blk = data[i * chunk:(i + 1) * chunk]
        lines.append("c%d=%s" % (i, hashlib.sha256(blk).hexdigest()))
        with open(os.path.join(updir, "chunk", str(i)), "wb") as f:
            f.write(blk)
    with open(os.path.join(updir, "manifest.txt"), "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")

    print("MANIFEST version=%s sha256=%s size=%d chunk=%d chunks=%d" % (a.version, sha, len(data), chunk, nchunks))

    if a.base and os.path.isfile(a.base):
        base = open(a.base, "rb").read()
        diff = same = 0
        dbytes = 0
        for i in range(nchunks):
            blk = data[i * chunk:(i + 1) * chunk]
            old = base[i * chunk:(i + 1) * chunk]
            if hashlib.sha256(blk).hexdigest() == hashlib.sha256(old).hexdigest():
                same += 1
            else:
                diff += 1
                dbytes += len(blk)
        print("DELTA vs %s: chunks divergentes=%d/%d bytes=%d (%.0f%% do binario)"
              % (a.base, diff, nchunks, dbytes, 100.0 * dbytes / max(len(data), 1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
