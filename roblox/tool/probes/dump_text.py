#!/usr/bin/env python3
"""dump_text.py — ORDEM v1.52 D1: DUMP READ-ONLY das páginas LEGÍVEIS do módulo do cliente, por RVA.

- VirtualQueryEx: considera cada página; grava SÓ as legíveis (MEM_COMMIT e sem PAGE_NOACCESS/PAGE_GUARD).
- Lê por REGIÃO em chunks de até 1 MiB que NÃO cruzam página (a proteção é uniforme na região).
- Grava cada página na POSIÇÃO RVA dela (buraco nas ilegíveis) em `<out>` (esparso), e o mapa por página
  em `<map>`: {rva: {len, protect}}.
- Publica: paginas_ok, ilegiveis, taxa, MB gravados, ms, sha256 do dump e o CENSO DE OPCODE
  (48 89 5C 24 e 4C 8D 05) na MESMA passada, como sanidade de que leu código.
- PROVA DE INTEGRIDADE (à parte, no dump): a AOB de luaD_throw tem de aparecer 1x no MESMO RVA do hit ao vivo.

Uso: dump_text.py <pid> --out C:/hv/client-text.bin --map C:/hv/client-text.map.json [--aob HEX] [--cap-mb N]
"""
import argparse
import ctypes as C
import hashlib
import json
import struct
import subprocess
import sys
import time
from ctypes import wintypes as W

HV2CTL = r"C:\hv\hv2ctl.exe"
PAGE = 0x1000
AOB_DEFAULT = "4883EC58448BC2488BD1488D4C2420E8"
BAD_PROT = (0x01, 0x100)          # PAGE_NOACCESS, PAGE_GUARD


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--out", default="C:/hv/client-text.bin")
    ap.add_argument("--map", default="C:/hv/client-text.map.json")
    ap.add_argument("--aob", default=AOB_DEFAULT)
    ap.add_argument("--cap-mb", type=float, default=0.0)
    a = ap.parse_args()

    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, a.pid)
    if not h:
        print(json.dumps({"ok": False, "error": "OPENPROCESS", "err": C.get_last_error()}))
        return 2

    cli = subprocess.run([HV2CTL, "status", str(a.pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in cli.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = C.create_string_buffer(0x200)
    g = C.c_size_t(0)
    k32.ReadProcessMemory(h, C.c_void_p(base), pe, 0x100, C.byref(g))
    e_lfanew = struct.unpack_from("<I", pe.raw, 0x3C)[0]
    hdr = C.create_string_buffer(0x200)
    k32.ReadProcessMemory(h, C.c_void_p(base + e_lfanew), hdr, 0x200, C.byref(g))
    size_image = struct.unpack_from("<I", hdr.raw, 24 + 56)[0]
    nsec = struct.unpack_from("<H", hdr.raw, 6)[0]
    print(f"DT pid={a.pid} base=0x{base:X} SizeOfImage=0x{size_image:X} ({size_image/1048576:.1f} MB) secoes={nsec}")

    def rd(va, n):
        b = C.create_string_buffer(n)
        gg = C.c_size_t(0)
        if k32.ReadProcessMemory(h, C.c_void_p(va), b, n, C.byref(gg)) and gg.value >= n:
            return b.raw
        return None

    aob = bytes.fromhex(a.aob)
    t0 = time.time()
    out = open(a.out, "wb")
    out.truncate(size_image)                      # arquivo ESPARSO do tamanho da imagem
    pages_ok = pages_bad = 0
    bytes_written = 0
    nb = 0
    nb2 = 0                                        # censo de opcode
    aob_hits = []
    pagemap = {}
    cap = a.cap_mb * 1048576 if a.cap_mb else 0
    addr = base
    while addr < base + size_image:
        m = MBI()
        if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
            break
        rb = m.BaseAddress or addr
        rs = m.RegionSize or PAGE
        protect = m.Protect
        readable = (m.State == 0x1000) and not (protect & BAD_PROT[0]) and not (protect & 0x100)
        npages = (rs + PAGE - 1) // PAGE
        if not readable:
            pages_bad += npages
            addr = rb + rs
            continue
        off = 0
        while off < rs:
            want = min(0x100000, rs - off)
            buf = rd(rb + off, want)
            if buf is None:
                # fallback página a página
                sub = 0
                while sub < want:
                    c2 = rd(rb + off + sub, min(PAGE, want - sub))
                    if c2:
                        rva = (rb + off + sub) - base
                        out.seek(rva)
                        out.write(c2)
                        bytes_written += len(c2)
                        pages_ok += 1
                        pagemap[str(rva)] = {"len": len(c2), "protect": protect}
                        nb += c2.count(b"\x48\x89\x5C\x24")
                        nb2 += c2.count(b"\x4C\x8D\x05")
                        j = c2.find(aob)
                        while j != -1:
                            aob_hits.append(rva + j)
                            j = c2.find(aob, j + 1)
                    else:
                        pages_bad += 1
                    sub += PAGE
            else:
                rva = (rb + off) - base
                out.seek(rva)
                out.write(buf)
                bytes_written += len(buf)
                pages_ok += len(buf) // PAGE
                for k in range(0, len(buf), PAGE):
                    pagemap[str(rva + k)] = {"len": min(PAGE, len(buf) - k), "protect": protect}
                nb += buf.count(b"\x48\x89\x5C\x24")
                nb2 += buf.count(b"\x4C\x8D\x05")
                j = buf.find(aob)
                while j != -1:
                    aob_hits.append(rva + j)
                    j = buf.find(aob, j + 1)
            off += want
            if cap and bytes_written >= cap:
                break
        addr = rb + rs
        if cap and bytes_written >= cap:
            break
    out.close()
    ms = (time.time() - t0) * 1000.0

    hh = hashlib.sha256()
    with open(a.out, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            hh.update(chunk)
    sha = hh.hexdigest()
    total_pages = pages_ok + pages_bad
    res = {
        "ok": True, "pid": a.pid, "base": hex(base), "size_image": size_image,
        "paginas_ok": pages_ok, "ilegiveis": pages_bad,
        "taxa": round(pages_ok / total_pages, 3) if total_pages else 0,
        "mb_gravados": round(bytes_written / 1048576, 1), "ms": int(ms),
        "sha256": sha, "out": a.out, "map": a.map,
        "censo_opcode": {"48_89_5C_24": nb, "4C_8D_05": nb2},
        "aob": aob.hex(), "aob_hits_rva": [hex(x) for x in aob_hits[:8]], "aob_hits": len(aob_hits),
    }
    js = dict(pagemap)
    json.dump({"base": hex(base), "size_image": size_image, "pages": js}, open(a.map, "w"), indent=0)
    print(json.dumps(res, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())