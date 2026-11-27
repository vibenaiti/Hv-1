"""po_hunt5.py — assinatura decisiva: objeto que contem o placeId (valor do log) E tem um filho de
classe "Players". Isso nao depende de offset de campo herdado: o offset do placeId e' DESCOBERTO
(varrendo base = occ - k) e validado por estrutura.
Somente leitura."""
import ctypes, json, struct, sys
from ctypes import wintypes
kp = ctypes.WinDLL("kernel32", use_last_error=True)
kp.OpenProcess.restype = ctypes.c_void_p
pid=int(sys.argv[1]); place=int(sys.argv[2]); uid=int(sys.argv[3]); out=sys.argv[4]
h=kp.OpenProcess(0x0410,False,pid)
class MBI(ctypes.Structure):
    _fields_=[("BaseAddress",ctypes.c_void_p),("AllocationBase",ctypes.c_void_p),
              ("AllocationProtect",wintypes.DWORD),("PartitionId",wintypes.WORD),
              ("RegionSize",ctypes.c_size_t),("State",wintypes.DWORD),
              ("Protect",wintypes.DWORD),("Type",wintypes.DWORD)]
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h), ctypes.c_void_p(va), b, n, ctypes.byref(g)) or g.value!=n: return None
    return b.raw
def rq(va):
    b=rd(va,8); return struct.unpack("<Q",b)[0] if b else None
def plaus(p): return p is not None and 0x10000<p<0x7FFFFFFFFFFF
def regions():
    o=[]; m=MBI(); a=0
    while kp.VirtualQueryEx(ctypes.c_void_p(h), ctypes.c_void_p(a), ctypes.byref(m), ctypes.sizeof(m)):
        b,s=m.BaseAddress or 0,m.RegionSize or 0
        if s==0: break
        if m.State==0x1000 and m.Type==0x20000 and not (m.Protect&0x101) and (m.Protect&0xEE): o.append((b,s))
        a=b+s
    return o
def inline_name(va):
    b=rd(va,16)
    if not b: return None
    s=b.split(b"\x00")[0]
    if not s or any(c<32 or c>126 for c in s): return None
    return s.decode()
def cls_of(inst):
    cd=rq(inst+0x18) if plaus(inst) else None
    return inline_name(cd) if plaus(cd) else None
def children(inst):
    v=rq(inst+0x70)
    if not plaus(v): return None
    st,en=rq(v),rq(v+8)
    if not (plaus(st) and plaus(en)) or en<=st or (en-st)%8 or (en-st)>8*300000: return None
    return st,en
pat=struct.pack("<Q",place)
occ=[]
for base,size in regions():
    off=0
    while off<size and len(occ)<600:
        want=min(0x100000,size-off); d=rd(base+off,want)
        if d:
            i=0
            while len(occ)<600:
                i=d.find(pat,i)
                if i<0: break
                occ.append(base+off+i); i+=1
        off+=max(1,want-8)
print("ocorrencias do placeId: %d" % len(occ), flush=True)
res={"pid":pid,"place_log":place,"user_log":uid,"place_id_occurrences":len(occ)}
found=None; tried=0
for p in occ:
    for k in range(0,0x800,8):
        base=p-k
        if base<0x10000: continue
        ch=children(base)
        if not ch: continue
        tried+=1
        if ch[1]-ch[0] > 8*4096: continue
        kids=[rq(a) for a in range(ch[0], ch[1], 8)]
        kids=[x for x in kids if plaus(x)]
        classes=[cls_of(x) for x in kids]
        if "Players" in classes:
            found={"dm":base,"off_place_id":k,"n_children":len(kids),
                   "classes_sample":sorted(set(c for c in classes if c))[:12]}
            pl=kids[classes.index("Players")]
            found["players"]=pl
            lp=next((x for x,c in zip(kids,classes) if c=="Player"), None)
            found["localplayer"]=lp
            break
    if found: break
res["tried_bases"]=tried
if not found:
    res["error"]="NO_DM_SIGNATURE"; print("sem assinatura DM"); json.dump(res,open(out,"w"),indent=1); sys.exit(1)
res.update({k:(hex(v) if isinstance(v,int) else v) for k,v in found.items() if k not in ("classes_sample",)})
res["classes_sample"]=found["classes_sample"]
res["place_id_mem"]=rq(found["dm"]+found["off_place_id"])
res["dm_dump64"]=rd(found["dm"],64).hex() if rd(found["dm"],64) else None
res["dm_class"]=cls_of(found["dm"])
lp=found["localplayer"]
if lp:
    res["localplayer_dump64"]=rd(lp,64).hex() if rd(lp,64) else None
    res["localplayer_class"]=cls_of(lp)
    sp=rq(lp+0x68); ln=rq(sp+0x10) if plaus(sp) else None
    if ln and 0<ln<=64:
        b=rd(sp,ln) if ln<16 else rd(rq(sp) or 0,ln)
        res["localplayer_name"]=b.decode("utf-8","replace") if b else None
    w=rd(lp,0x400); offu=offpar=None
    if w:
        for o in range(0,0x3F8,8):
            q=struct.unpack_from("<Q",w,o)[0]
            if offu is None and q==uid: offu=o
            if offpar is None and q==found["players"]: offpar=o
    res["off_user_id"]=hex(offu) if offu is not None else None
    res["user_id_mem"]=rq(lp+offu) if offu is not None else None
    res["off_parent_localplayer"]=hex(offpar) if offpar is not None else None
print(json.dumps({k:res[k] for k in res if k not in ("classes_sample",)}, indent=1)[:3000])
json.dump(res,open(out,"w"),indent=1); print("json:",out)