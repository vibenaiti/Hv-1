#!/usr/bin/env python
# blob_export.py — extrai os bytes de um export de uma DLL no disco (RVA -> file offset pelas secoes).
import json, struct, sys

def parse(path, name):
    b = open(path, 'rb').read()
    if b[:2] != b'MZ': return {'error': 'nao_e_MZ'}
    e = struct.unpack_from('<I', b, 0x3C)[0]
    if b[e:e+4] != b'PE\x00\x00': return {'error': 'nao_e_PE'}
    nsec = struct.unpack_from('<H', b, e + 6)[0]
    optsz = struct.unpack_from('<H', b, e + 20)[0]
    magic = struct.unpack_from('<H', b, e + 24)[0]
    ddoff = 112 if magic == 0x20b else 96
    exp_rva, exp_sz = struct.unpack_from('<II', b, e + 24 + ddoff)
    sec = e + 24 + optsz
    secs = []
    for i in range(nsec):
        o = sec + 40 * i
        nm = b[o:o+8].rstrip(b'\x00').decode('latin-1')
        vs, va, rs, ra = struct.unpack_from('<IIII', b, o + 8)
        secs.append((nm, va, vs, ra, rs))
    def rva2off(rva):
        for nm, va, vs, ra, rs in secs:
            if va <= rva < va + max(vs, rs):
                return ra + (rva - va)
        return None
    ed = rva2off(exp_rva)
    nnames = struct.unpack_from('<I', b, ed + 24)[0]
    addr_names = struct.unpack_from('<I', b, ed + 32)[0]
    addr_funcs = struct.unpack_from('<I', b, ed + 28)[0]
    ords = struct.unpack_from('<I', b, ed + 36)[0]
    for i in range(nnames):
        nrva = struct.unpack_from('<I', b, rva2off(addr_names) + 4 * i)[0]
        s = b[rva2off(nrva):]
        nm = s.split(b'\x00')[0].decode('latin-1')
        if nm == name:
            oi = struct.unpack_from('<H', b, rva2off(ords) + 2 * i)[0]
            frva = struct.unpack_from('<I', b, rva2off(addr_funcs) + 4 * oi)[0]
            off = rva2off(frva)
            return {'name': nm, 'rva': frva, 'file_off': off, 'secoes': secs}
    return {'error': 'export_nao_encontrado', 'nomes': nnames}

if __name__ == '__main__':
    r = parse(sys.argv[1], sys.argv[2])
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 256
    if 'file_off' in r:
        b = open(sys.argv[1], 'rb').read()
        r['bytes'] = b[r['file_off']:r['file_off'] + n].hex()
        r['len'] = n
    print(json.dumps(r, ensure_ascii=False))