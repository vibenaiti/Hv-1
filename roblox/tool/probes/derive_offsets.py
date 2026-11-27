#!/usr/bin/env python3
"""derive_offsets.py — ORDEM v1.49 D1: DERIVADOR DE OFFSETS POR USO.

Fluxo (o mesmo para o meu binario e para o cliente):
  1. AOB de CONTEUDO de luaD_throw (16 B, inclui o call interno). Exige hit UNICO; 0 ou >1 -> publica a
     contagem e SAI com exit 3 (instrumento invalido, nunca "0 candidatos").
  2. Varre a .text por E8 rel32 que resolvem para luaD_throw -> CHAMADORAS. Conta e publica as RVAs.
  3. Em cada chamadora, decodifica acessos [reg + disp8/disp32] (REX 48/4C/49/4D + 8B/89/8D/3B/39, mod=01/10,
     rm!=100) e classifica os offsets por FREQUENCIA e por CONTEXTO (antes/depois de um call).
  4. Imprime a tabela candidata (offset -> contagem) e, com --gabarito, diz quais dos 6 offsets medidos pelo
     offsetof aparecem e em que posicao.

Uso:
  derive_offsets.py --file <exe>            (meu binario, gabarito)
  derive_offsets.py --pid <pid>             (cliente vivo, read-only; pagina a pagina)
  [--aob 4883EC58...]                       (default = a AOB medida do meu luaD_throw)
  [--gabarito 0x18,0x58,0x10,0x14,0x0C,0x20]
"""
import ctypes as C
import struct
import sys
from collections import Counter
from ctypes import wintypes as W

AOB_DEFAULT = bytes.fromhex("4883EC58448BC2488BD1488D4C2420E8")
GAB_DEFAULT = "0x18,0x58,0x10,0x14,0x14,0x0C,0x20"
PAGE = 0x1000
LO, HI = 0x10000, 0x7FFFFFFFFFFF


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


def load_file(path):
    data = open(path, "rb").read()
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    machine = struct.unpack_from("<H", data, e_lfanew + 4)[0]
    nsec = struct.unpack_from("<H", data, e_lfanew + 6)[0]
    opt = e_lfanew + 24
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    size_code = struct.unpack_from("<I", data, opt + 4)[0]
    sec = []
    p = opt + struct.unpack_from("<H", data, e_lfanew + 20)[0]
    for i in range(nsec):
        name = data[p:p + 8].rstrip(b"\0").decode("latin1")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, p + 8)
        chars = struct.unpack_from("<I", data, p + 36)[0]
        sec.append((name, vaddr, max(vsize, rsize), raddr, rsize, chars))
        p += 40
    return data, image_base, sec, size_code


def main():
    if "--raw" in sys.argv:
        # dump cru por RVA (dump_text.py): base 0, blob = arquivo inteiro (buraco = zeros)
        path = sys.argv[sys.argv.index("--file") + 1]
        blob = open(path, "rb").read()
        base_va = 0
        print(f"DER RAW file={path} bytes={len(blob)} (base 0: RVAs diretas)")
    elif "--file" in sys.argv:
        path = sys.argv[sys.argv.index("--file") + 1]
        data, image_base, secs, size_code = load_file(path)
        print(f"DER file={path} image_base=0x{image_base:X} secoes={[(s[0], s[1], s[2]) for s in secs]}")
        text = None
        for name, va, vs, ra, rs, ch in secs:
            if 0x20000000 & ch:            # IMAGE_SCN_MEM_EXECUTE
                text = (va, vs, ra, rs, name)
                break
        if not text:
            print("DER SEM_SECAO_EXECUTAVEL")
            return 3
        tva, tvs, tra, trs, tname = text
        print(f"DER .text secao={tname} va=0x{tva:X} vsize=0x{tvs:X} raw=0x{trs:X}")
        blob = data[tra:tra + trs]
        base_va = image_base + tva
        read = len(blob)
    else:
        pid = int(sys.argv[sys.argv.index("--pid") + 1])
        k32 = C.WinDLL("kernel32", use_last_error=True)
        k32.OpenProcess.restype = W.HANDLE
        k32.VirtualQueryEx.restype = C.c_size_t
        h = k32.OpenProcess(0x0410, False, pid)
        pe = C.create_string_buffer(0x40)
        g = C.c_size_t(0)
        # base do modulo pelo PE do processo (usa o primeiro modulo: o CLI valida)
        import json
        import subprocess
        cli = subprocess.run([r"C:\hv\hv2ctl.exe", "status", str(pid)], capture_output=True, text=True,
                             timeout=120).stdout
        base = 0
        for line in cli.splitlines():
            if line.strip().startswith("{"):
                base = int(json.loads(line)["base"], 16)
        k32.ReadProcessMemory(h, C.c_void_p(base), pe, 0x40, C.byref(g))
        e_lfanew = struct.unpack_from("<I", pe.raw, 0x3C)[0]
        hdr = C.create_string_buffer(0x200)
        k32.ReadProcessMemory(h, C.c_void_p(base + e_lfanew), hdr, 0x200, C.byref(g))
        nsec = struct.unpack_from("<H", hdr.raw, 6)[0]
        opt = 24
        size_code = struct.unpack_from("<I", hdr.raw, opt + 4)[0]
        print(f"DER pid={pid} base=0x{base:X} e_lfanew=0x{e_lfanew:X} secs={nsec} SizeOfCode=0x{size_code:X}")

        def rd(va, n):
            b = C.create_string_buffer(n)
            gg = C.c_size_t(0)
            return b.raw if k32.ReadProcessMemory(h, C.c_void_p(va), b, n, C.byref(gg)) and gg.value >= n else None

        # regioes executaveis, pagina a pagina
        regs, addr, ok, bad, byt = [], 0, 0, 0, 0
        while True:
            m = MBI()
            if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
                break
            b = m.BaseAddress or 0
            if m.State == 0x1000 and (m.Protect in (0x10, 0x20, 0x40, 0x80)):
                regs.append((b, m.RegionSize))
            addr = b + m.RegionSize
            if addr > HI:
                break
        chunks = []
        for rb, rs in regs:
            off = 0
            while off < rs:
                want = min(0x40000, rs - off)
                buf = rd(rb + off, want)
                if buf is None:
                    sub = 0
                    while sub < want:
                        c2 = rd(rb + off + sub, min(PAGE, want - sub))
                        if c2:
                            ok += 1
                            byt += len(c2)
                            chunks.append((rb + off + sub, c2))
                        else:
                            bad += 1
                        sub += PAGE
                else:
                    ok += 1
                    byt += len(buf)
                    chunks.append((rb + off, buf))
                off += want
        blob = None
        base_va = base
        print(f"DER paginas_ok={ok} ilegiveis={bad} taxa={ok/(ok+bad) if ok+bad else 0:.3f} bytes={byt}")
        # concatena so' as regioes executaveis (o AOB e a varredura usam o blob por regiao)
        data = b"".join(c for _, c in chunks)
        print(f"DER regioes_exec={len(regs)} bytes_exec={len(data)}")

    aob = AOB_DEFAULT
    if "--aob" in sys.argv:
        aob = bytes.fromhex(sys.argv[sys.argv.index("--aob") + 1])
    if "--file" in sys.argv or "--raw" in sys.argv:
        hits = [i for i in range(len(blob)) if blob.startswith(aob, i)]
        hits_va = [base_va + i for i in hits]
    else:
        hits_va = []
        for start, buf in chunks:
            j = buf.find(aob)
            while j != -1:
                hits_va.append(start + j)
                j = buf.find(aob, j + 1)
        hits = hits_va
    print(f"DER AOB={aob.hex()} hits={len(hits_va)} {[hex(x) for x in hits_va[:4]]}")
    if len(hits_va) != 1:
        print(f"DER VERDICT AOB_NAO_UNICA hits={len(hits_va)} (instrumento invalido: 0 ou >1 nao certifica)")
        return 3
    throw_va = hits_va[0]
    print(f"DER luaD_throw va=0x{throw_va:X}")

    # chamadoras: E8 rel32 -> throw
    callers = []
    if "--file" in sys.argv or "--raw" in sys.argv:
        for i in range(len(blob) - 5):
            if blob[i] == 0xE8:
                rel = struct.unpack_from("<i", blob, i + 1)[0]
                tgt = base_va + i + 5 + rel
                if tgt == throw_va:
                    callers.append(base_va + i)
    else:
        for start, buf in chunks:
            for i in range(len(buf) - 5):
                if buf[i] == 0xE8:
                    rel = struct.unpack_from("<i", buf, i + 1)[0]
                    tgt = start + i + 5 + rel
                    if tgt == throw_va:
                        callers.append(start + i)
    print(f"DER chamadoras_de_luaD_throw={len(callers)} {[hex(x) for x in callers[:6]]}")

    # acessos [reg+disp] nas chamadoras (janela de +-0x200 bytes em volta de cada call)
    offs = Counter()
    ctx = Counter()
    total = 0
    per_caller = []          # lista de (caller_va, set(offsets), {off: hex16})
    COOC = [0x58, 0x78, 0x80, 0x68, 0x10, 0x14, 0x18, 0x20]
    sites = {}
    for cva in callers:
        this_set = set()
        if "--file" in sys.argv or "--raw" in sys.argv:
            lo = max(0, cva - base_va - 0x200)
            hi = min(len(blob), cva - base_va + 0x200)
            window = blob[lo:hi]
        else:
            window = None
            for start, buf in chunks:
                if start <= cva - 0x200 and cva + 0x200 <= start + len(buf):
                    window = buf[cva - 0x200 - start: cva + 0x200 - start]
                    break
            if window is None:
                continue
            pass
        for i in range(len(window) - 8):
            # DUAS formas: com REX (48/4C/49/4D + op) e SEM REX (op direto) -- a segunda e' a que faltava:
            # `mov eax,[rcx+0x14]` (len u32 do TString) nao tem prefixo REX e era invisivel ao decodificador.
            if window[i] in (0x48, 0x4C, 0x49, 0x4D):
                op = window[i + 1]
                mo = i + 2
            else:
                op = window[i]
                mo = i + 1
            if op not in (0x8B, 0x89, 0x8D, 0x3B, 0x39):
                continue
            if mo + 1 >= len(window):
                continue
            modrm = window[mo]
            mod = modrm >> 6
            rm = modrm & 7
            if rm == 4:
                continue                     # SIB: nao tratado (declarado)
            if mod == 1:
                disp = struct.unpack_from("<b", window, mo + 1)[0]
            elif mod == 2:
                disp = struct.unpack_from("<i", window, mo + 1)[0]
            else:
                continue
            total += 1
            off_v = disp & 0xFFFFFFFF
            offs[off_v] += 1
            ctx[off_v] += 1
            if off_v in COOC:
                site_hex = window[max(0, i - 2):i + 10].hex()
                sites.setdefault(off_v, []).append((cva, site_hex))
                this_set.add(off_v)
        if this_set:
            per_caller.append((cva, this_set))
    print(f"DER acessos_lidos={total} offsets_distintos={len(offs)}")

    # TABELA DE CO-OCORRENCIA (por chamadora, nao por contagem global)
    print("DER CO-OCORRENCIA (chamadoras em que os dois offsets aparecem na MESMA funcao):")
    cooc = {}
    for i in range(len(COOC)):
        for j in range(i + 1, len(COOC)):
            a2, b2 = COOC[i], COOC[j]
            n = sum(1 for _, st in per_caller if a2 in st and b2 in st)
            cooc[(a2, b2)] = n
    for a2 in COOC:
        n = sum(1 for _, st in per_caller if a2 in st)
        best = sorted(((k, v) for k, v in cooc.items() if a2 in k), key=lambda x: -x[1])[:3]
        print(f"   +0x{a2:X}: chamadoras={n} | co-ocorrencias_top={[(hex(k[0])+'+'+hex(k[1]), v) for k, v in best]}")
    for off_v in sorted(sites, key=lambda o: -len(sites[o]))[:6]:
        print(f"   SITIOS +0x{off_v:X} ({len(sites[off_v])}): "
              + " ".join(f"caller=0x{c:X}:{h}" for c, h in sites[off_v][:4]))
    print("DER TABELA (offset -> contagem, top 24):")
    for off, n in offs.most_common(24):
        print(f"   +0x{off:X}\t{n}")

    # gabarito
    gab = [int(x, 16) for x in (sys.argv[sys.argv.index("--gabarito") + 1].split(",")
                                if "--gabarito" in sys.argv else GAB_DEFAULT.split(","))]
    acertos = 0
    print("DER GABARITO (offset medido pelo offsetof -> aparece? rank):")
    order = [o for o, _ in offs.most_common()]
    for g in gab:
        if g in offs:
            acertos += 1
            print(f"   +0x{g:X}\tACHOU\tcontagem={offs[g]}\trank={order.index(g) + 1}")
        else:
            print(f"   +0x{g:X}\tNAO_APARECEU")
    print(f"DER GABARITO acertos={acertos}/{len(gab)} (criterio: >=4/6)")
    print(f"DER VERDICT {'OK' if acertos >= 4 else 'DERIVADOR_ERRADO'} | AOB_hits=1 chamadoras={len(callers)} "
          f"acessos={total}")
    return 0 if acertos >= 4 else 4


if __name__ == "__main__":
    sys.exit(main())