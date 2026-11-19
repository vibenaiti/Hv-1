import struct, sys

# RVA observado no crash: ntdll + 0x1ADBD (rip=0x7FFDB9C0ADBD, base ntdll=0x7FFDB9BF0000)
TARGET = 0x1ADBD
p = r"C:\Windows\System32\ntdll.dll"
d = open(p, "rb").read()
lf = struct.unpack_from("<I", d, 0x3C)[0]
nsec = struct.unpack_from("<H", d, lf + 6)[0]
optsz = struct.unpack_from("<H", d, lf + 20)[0]
imgbase = struct.unpack_from("<Q", d, lf + 0x18 + 0x18)[0]
dd = lf + 0x18 + 0x70
exp_rva, exp_sz = struct.unpack_from("<II", d, dd + 0)
secs = []
sh = lf + 0x18 + optsz
for i in range(nsec):
    h = d[sh + i * 40: sh + i * 40 + 40]
    secs.append((h[:8].rstrip(b"\x00").decode("latin1"),) + struct.unpack_from("<IIII", h, 8))


def r2o(rva):
    for nm, vsz, va, rsz, ptr in secs:
        if va <= rva < va + max(vsz, rsz):
            return ptr + (rva - va), nm
    return None, None


def cstr(off):
    e = d.index(b"\x00", off)
    return d[off:e].decode("latin1")


ed, _ = r2o(exp_rva)
nfunc, nnames, aof_r, aon_r, aoo_r = struct.unpack_from("<IIIII", d, ed + 0x14)
aof, _ = r2o(aof_r); aon, _ = r2o(aon_r); aoo, _ = r2o(aoo_r)
names = []
for i in range(nnames):
    nr = struct.unpack_from("<I", d, aon + i * 4)[0]
    o, _ = r2o(nr)
    nm = cstr(o)
    ordv = struct.unpack_from("<H", d, aoo + i * 2)[0]
    if ordv < nfunc:
        fr = struct.unpack_from("<I", d, aof + ordv * 4)[0]
        names.append((fr, nm))
names.sort()

prev = None
here = []
for fr, nm in names:
    if fr <= TARGET:
        prev = (fr, nm)
    if fr <= TARGET:
        here.append((fr, nm))
print("ntdll de disco:", p, "imgbase=0x%X" % imgbase, "nfunc=%d nnames=%d" % (nfunc, nnames))
print("RVA alvo = 0x%X" % TARGET)
print("export imediatamente anterior:", ("0x%X %s" % prev) if prev else "nenhum")
after = next(((fr, nm) for fr, nm in names if fr > TARGET), None)
print("export imediatamente posterior:", ("0x%X %s" % after) if after else "nenhum")
if prev:
    off, sec = r2o(prev[0])
    print("funcao provavel: %s (secao %s)  delta_do_crash=+0x%X" % (prev[1], sec, TARGET - prev[0]))
# bytes no local exato
o, sec = r2o(TARGET)
print("bytes em 0x%X (secao %s): %s" % (TARGET, sec, " ".join("%02X" % x for x in d[o:o + 24])))
