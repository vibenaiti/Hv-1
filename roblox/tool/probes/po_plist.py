"""po_plist.py — onde vive o UserId no cliente vivo?
1. lista os vetores da janela do Players e os elementos que tem back-pointer para Players;
2. em cada um desses objetos, procura o uid em 8 bytes e em 4 bytes (low/high) numa janela maior;
3. varre a memoria toda pelo uid e diz onde ele aparece (regiao + objetos proximos).
Somente leitura. Uso: po_plist.py <pid> <players_va> <uid> [janela]
"""
import ctypes, json, struct, sys
from ctypes import wintypes
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); PL=int(sys.argv[2],16); uid=int(sys.argv[3]); win=int(sys.argv[4],16) if len(sys.argv)>4 else 0x8000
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
def rq(va):
    b=rd(va,8); return struct.unpack("<Q",b)[0] if b else None
def plaus(p): return p is not None and 0x10000<p<0x7FFFFFFFFFFF
def regions():
    o=[]; m=MBI(); a=0
    while kp.VirtualQueryEx(ctypes.c_void_p(h),ctypes.c_void_p(a),ctypes.byref(m),ctypes.sizeof(m)):
        b,s=m.BaseAddress or 0,m.RegionSize or 0
        if s==0: break
        if m.State==0x1000 and not (m.Protect&0x101) and (m.Protect&0xEE): o.append((b,s))
        a=b+s
    return o
print("janela do Players = 0x%X B em 0x%X" % (win, PL), flush=True)
d=rd(PL,win)
if not d: print("janela ilegivel"); sys.exit(1)
vecs=[]
for o in range(0,len(d)-16,8):
    st,en=struct.unpack_from("<QQ",d,o)
    if st<0x10000 or en<=st or (en-st)%8 or (en-st)>8*4096: continue
    vecs.append((o,st,(en-st)//8))
print("vetores na janela: %d -> %s" % (len(vecs), [(hex(o),n) for o,_,n in vecs[:12]]), flush=True)
cands=[]
for o,st,n in vecs:
    for i in range(min(n,512)):
        kid=rq(st+i*8)
        if not plaus(kid) or kid==PL: continue
        kb=rd(kid,0x4000)
        if not kb: continue
        off_par=None; off_uid8=None; off_uid4l=None; off_uid4h=None
        for q in range(0,len(kb)-8,8):
            v=struct.unpack_from("<Q",kb,q)[0]
            if off_par is None and v==PL: off_par=q
            if off_uid8 is None and v==uid: off_uid8=q
        u8=struct.pack("<Q",uid); u4=struct.pack("<I",uid&0xFFFFFFFF)
        p8=kb.find(u8); p4=kb.find(u4)
        if off_par is not None:
            cands.append({"obj":hex(kid),"vec_off":hex(o),"idx":i,"n":n,"parent_off":hex(off_par),
                          "uid8_off":hex(p8) if p8>=0 else None,"uid4_off":hex(p4) if p4>=0 else None})
print("objetos com back-pointer para Players: %d" % len(cands), flush=True)
for c in cands[:10]: print("   ", c, flush=True)
json.dump({"players":hex(PL),"uid":uid,"vetores":[(hex(o),n) for o,_,n in vecs],"cands":cands},
          open("C:/hv/plist.json","w"), indent=1)
# varredura global do uid
pat8=struct.pack("<Q",uid); pat4=struct.pack("<I",uid&0xFFFFFFFF)
hits8=[]; hits4=[]; tot=0
import re
for base,size in regions():
    off=0
    while off<size:
        want=min(0x100000,size-off); dd=rd(base+off,want)
        if dd:
            tot+=len(dd)
            for pat,acc in ((pat8,hits8),(pat4,hits4)):
                i=0
                while True:
                    i=dd.find(pat,i)
                    if i<0: break
                    if len(acc)<40: acc.append((base+off+i, (base+off+i)&0xFFF))
                    i+=1
        off+=max(1,want-8)
print("varridos %.1f MB | hits8=%d hits4=%d" % (tot/1e6, len(hits8), len(hits4)), flush=True)
print("primeiros hits 8B:", [hex(a) for a,_ in hits8[:8]], flush=True)
json.dump({"uid":uid,"scanned":tot,"hits8":[hex(a) for a,_ in hits8],"hits4":[hex(a) for a,_ in hits4]},
          open("C:/hv/uidscan.json","w"), indent=1)