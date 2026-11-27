"""po_uidwho.py — quem e' o objeto que carrega o UserId?
Para cada hit do uid na memoria: le a vizinhanca, procura o back-pointer para Players
(+-0x1000) e imprime os qwords em volta. Somente leitura.
Uso: po_uidwho.py <pid> <players_va> <uid>
"""
import ctypes, json, struct, sys
from ctypes import wintypes
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); PL=int(sys.argv[2],16); uid=int(sys.argv[3])
h=kp.OpenProcess(0x0410,False,pid)
class MBI(ctypes.Structure):
    _fields_=[("BaseAddress",ctypes.c_void_p),("AllocationBase",ctypes.c_void_p),
              ("AllocationProtect",wintypes.DWORD),("PartitionId",wintypes.WORD),
              ("RegionSize",ctypes.c_size_t),("State",wintypes.DWORD),
              ("Protect",wintypes.DWORD),("Type",wintypes.DWORD)]
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h),ctypes.c_void_p(va),b,n,ctypes.byref(g)) or g.value!=n: return None
    return b.raw
def regions():
    o=[]; m=MBI(); a=0
    while kp.VirtualQueryEx(ctypes.c_void_p(h),ctypes.c_void_p(a),ctypes.byref(m),ctypes.sizeof(m)):
        b,s=m.BaseAddress or 0,m.RegionSize or 0
        if s==0: break
        if m.State==0x1000 and not (m.Protect&0x101) and (m.Protect&0xEE): o.append((b,s))
        a=b+s
    return o
pat=struct.pack("<Q",uid); hits=[]
tot=0
for base,size in regions():
    off=0
    while off<size:
        want=min(0x100000,size-off); d=rd(base+off,want)
        if d:
            tot+=len(d); i=0
            while True:
                i=d.find(pat,i)
                if i<0: break
                hits.append(base+off+i); i+=1
        off+=max(1,want-8)
print("varridos %.1f MB -> %d hits de %d" % (tot/1e6,len(hits),uid), flush=True)
res=[]
for H in hits:
    lo=H-0x1000
    w=rd(lo,0x2000+8)
    if not w: continue
    offs=[q for q in range(0,len(w)-8,8) if struct.unpack_from("<Q",w,q)[0]==PL]
    # nome de classe/instancia (std::string em +0x68) relativo ao inicio desconhecido: testa bases proximas
    name=""
    for base_guess in (H-0x1CE0, H-0x4A0, H-0x48, H-0x40, H-0x30):
        if base_guess<0x10000: continue
        nm=rd(base_guess+0x68,0x28)
        if not nm: continue
        sp=struct.unpack_from("<Q",nm,0)[0]
        if 0x10000<sp<0x7FFFFFFFFFFF:
            ln=rd(sp+0x10,8)
            if ln and 0<struct.unpack("<Q",ln)[0]<32:
                L=struct.unpack("<Q",ln)[0]
                buf=rd(sp,0x20 if L<16 else 8)
                if buf:
                    if L<16: name=buf[:L].decode("latin1","replace")
                    else:
                        sp2=struct.unpack("<Q",buf,0)[0]
                        b2=rd(sp2,0x20)
                        if b2: name=b2[:L].decode("latin1","replace")
                if name: break
    res.append({"hit":hex(H),"parent_offs":[hex(q) for q in offs[:4]],"nome":name})
    print("   hit 0x%X  parent_deltas=%s  nome=\"%s\"" % (H, [hex(q-0x1000) for q in offs[:4]], name), flush=True)
json.dump({"uid":uid,"players":hex(PL),"n":len(res),"hits":res}, open("C:/hv/uidwho.json","w"), indent=1)
print("com parent:", sum(1 for r in res if r["parent_offs"]))