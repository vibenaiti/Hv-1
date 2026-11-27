"""po_chain.py — fecha a cadeia: classe do DM (janela larga), LocalPlayer/userId, e o TaskScheduler.
Somente leitura; 3 passadas de varredura + leituras pontuais.
Uso: po_chain.py <pid> <placeId> <userId> <module> <dm_va> <off_placeId> <job_va> [out.json]
"""
import ctypes, json, struct, sys
from ctypes import wintypes
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); place=int(sys.argv[2]); uid=int(sys.argv[3]); mod=sys.argv[4]
dm=int(sys.argv[5],16); offplace=int(sys.argv[6],16); job=int(sys.argv[7],16)
out=sys.argv[8] if len(sys.argv)>8 else "C:/hv/chain.json"
h=kp.OpenProcess(0x0410,False,pid)
class MBI(ctypes.Structure):
    _fields_=[("BaseAddress",ctypes.c_void_p),("AllocationBase",ctypes.c_void_p),
              ("AllocationProtect",wintypes.DWORD),("PartitionId",wintypes.WORD),
              ("RegionSize",ctypes.c_size_t),("State",wintypes.DWORD),
              ("Protect",wintypes.DWORD),("Type",wintypes.DWORD)]
class ME(ctypes.Structure):
    _fields_=[("dwSize",wintypes.DWORD),("th32ModuleID",wintypes.DWORD),("th32ProcessID",wintypes.DWORD),
              ("GlblcntUsage",wintypes.DWORD),("ProccntUsage",wintypes.DWORD),("modBaseAddr",ctypes.c_void_p),
              ("modBaseSize",wintypes.DWORD),("hModule",ctypes.c_void_p),("szModule",ctypes.c_char*256),
              ("szExePath",ctypes.c_char*260)]
def module_base(name):
    snap=kp.CreateToolhelp32Snapshot(0x8|0x10,pid); me=ME(); me.dwSize=ctypes.sizeof(me)
    if kp.Module32First(ctypes.c_void_p(snap),ctypes.byref(me)):
        while True:
            if me.szModule.decode(errors="replace").lower()==name.lower():
                kp.CloseHandle(ctypes.c_void_p(snap)); return me.modBaseAddr or 0, me.modBaseSize
            if not kp.Module32Next(ctypes.c_void_p(snap),ctypes.byref(me)): break
    kp.CloseHandle(ctypes.c_void_p(snap)); return 0,0
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h),ctypes.c_void_p(va),b,n,ctypes.byref(g)) or g.value!=n: return None
    return b.raw
def rq(va):
    b=rd(va,8); return struct.unpack("<Q",b)[0] if b else None
def rstr(va,maxl=64):
    b=rd(va,maxl)
    if not b: return None
    s=b.split(b"\x00")[0]
    return s.decode("ascii","replace") if 0<len(s)<=maxl else None
def plaus(p): return p is not None and 0x10000<p<0x7FFFFFFFFFFF
def regions():
    o=[]; m=MBI(); a=0
    while kp.VirtualQueryEx(ctypes.c_void_p(h),ctypes.c_void_p(a),ctypes.byref(m),ctypes.sizeof(m)):
        b,s=m.BaseAddress or 0,m.RegionSize or 0
        if s==0: break
        if m.State==0x1000 and m.Type==0x20000 and not (m.Protect&0x101) and (m.Protect&0xEE): o.append((b,s))
        a=b+s
    return o
def scan(pats,cap=64):
    hits={p:[] for p in pats}
    for base,size in regions():
        off=0
        while off<size:
            want=min(0x100000,size-off); d=rd(base+off,want)
            if d:
                for p in pats:
                    i=0
                    while len(hits[p])<cap:
                        i=d.find(p,i)
                        if i<0: break
                        hits[p].append(base+off+i); i+=1
            off+=max(1,want-8)
    return hits
def inline_name(va):
    b=rd(va,16)
    if not b: return None
    s=b.split(b"\x00")[0]
    if not s or any(c<32 or c>126 for c in s): return None
    return s.decode()
def name_of(inst):
    sp=rq(inst+0x68)
    if not plaus(sp): return None
    ln=rq(sp+0x10)
    if ln is None or not 0<ln<=64: return None
    b=rd(sp,ln) if ln<16 else rd(rq(sp) or 0,ln)
    return b.decode("utf-8","replace") if b else None
def class_of(inst):
    cd=rq(inst+0x18)
    return inline_name(cd) if plaus(cd) else None
mb,msz=module_base(mod)
res={"pid":pid,"module_base":hex(mb),"dm":hex(dm),"off_place_id":hex(offplace)}
res["place_id_mem"]=rq(dm+offplace)
res["dump64"]=rd(dm,64).hex() if rd(dm,64) else None

# ---- Teste 1: classe. Procura em 0x4000 um qword cujo alvo tenha nome inline "DataModel"
w=rd(dm,0x4000)
cls=[]
if w:
    for o in range(0,0x3FF8,8):
        q=struct.unpack_from("<Q",w,o)[0]
        if plaus(q) and inline_name(q)=="DataModel":
            cls.append(o)
res["datamodel_class_field_offsets"]=[hex(x) for x in cls[:6]]
res["teste1_classe"]=bool(cls)
print("T1 classe: offsets=%s" % res["datamodel_class_field_offsets"], flush=True)

# ---- Teste 3: Players -> LocalPlayer com userId
players=None; pidx=None; vecoff=None
if w:
    for o in range(0,0x1000,8):
        st=struct.unpack_from("<Q",w,o)[0]; en=struct.unpack_from("<Q",w,o+8)[0]
        if not (plaus(st) and plaus(en)) or en<=st or (en-st)%8: continue
        n=(en-st)//8
        if not (0<n<=8192): continue
        for i in range(min(n,2048)):
            k=rq(st+i*8)
            if plaus(k) and name_of(k)=="Players":
                players=k; vecoff=o; pidx=i; break
        if players: break
res["players"]=hex(players) if players else None
res["dm_children_vec_off"]=hex(vecoff) if vecoff is not None else None
res["players_index"]=pidx
print("T3a Players=%s vec_off=%s idx=%s" % (res["players"], res["dm_children_vec_off"], pidx), flush=True)
if players:
    wp=rd(players,0x2000); lp=None; offu=None; offpar=None; lpidx=None
    if wp:
        for o in range(0,0x1FF8,8):
            st=struct.unpack_from("<Q",wp,o)[0]; en=struct.unpack_from("<Q",wp,o+8)[0]
            if not (plaus(st) and plaus(en)) or en<=st or (en-st)%8 or (en-st)>8*8192: continue
            for i in range((en-st)//8):
                k=rq(st+i*8)
                if not plaus(k): continue
                if class_of(k)!="Player": continue
                wl=rd(k,0x2000)
                if not wl: continue
                hit=None; par=None
                for oo in range(0,0x1FF8,8):
                    q=struct.unpack_from("<Q",wl,oo)[0]
                    if hit is None and q==uid: hit=oo
                    if par is None and q==players: par=oo
                if hit is not None:
                    lp=k; offu=hit; offpar=par; lpidx=i
                    res["players_children_vec_off"]=hex(o)
                    break
            if lp: break
    res["localplayer"]=hex(lp) if lp else None
    res["localplayer_index"]=lpidx
    res["off_user_id"]=hex(offu) if offu is not None else None
    res["user_id_mem"]=rq(lp+offu) if (lp and offu is not None) else None
    res["off_parent"]=hex(offpar) if offpar is not None else None
    res["lp_dump64"]=rd(lp,64).hex() if lp and rd(lp,64) else None
    res["teste3_identidade"]=bool(lp and res["user_id_mem"]==uid)
    print("T3b LocalPlayer=%s off_user_id=%s user_id_mem=%s" % (res["localplayer"], res["off_user_id"],
          res["user_id_mem"]), flush=True)

# ---- TaskScheduler: slots do vetor de jobs -> TS -> OFF_TS_PTR no modulo
refs=scan([struct.pack("<Q",job)],cap=64)
slots=sorted(s for p,v in refs.items() for s in v)
res["job_slots"]=[hex(s) for s in slots[:8]]
print("slots do job:", res["job_slots"][:4], flush=True)
ts=None
if len(slots)>=2:
    # slots consecutivos (passo 8) => vetor contiguo; inicio = menor endereco dessa sequencia
    seq=[slots[0]]
    for s in slots[1:]:
        if s-seq[-1]==8: seq.append(s)
    arr=seq[0]
    n=len(seq)
    r2=scan([struct.pack("<Q",arr)],cap=32)
    for p,v in r2.items():
        for src in v:
            for bo in (0xC8,0xD0,0xC0,0xB8,0xE0,0x100):
                cand=src-bo
                if not plaus(cand): continue
                if rq(cand+bo)==arr and plaus(rq(cand+bo+8)) and rq(cand+bo+8)>arr:
                    names=[]
                    for i in range(min(n+4,12)):
                        j=rq(arr+i*8)
                        if plaus(j):
                            nm=rq(j+0x18)
                            if plaus(nm):
                                s=rstr(nm,48)
                                if s: names.append(s)
                    if names:
                        ts=cand; res["ts_vec_off"]=hex(bo); res["ts_job_names"]=names[:10]
                        break
            if ts: break
        if ts: break
    res["vector_start"]=hex(arr); res["vector_len_seen"]=n
if ts:
    res["task_scheduler"]=hex(ts)
    r3=scan([struct.pack("<Q",ts)],cap=32)
    for p,v in r3.items():
        for src in v:
            if mb<=src<mb+msz:
                res["off_ts_ptr"]=hex(src-mb); res["ts_ptr_va"]=hex(src)
                print("OFF_TS_PTR=0x%X em 0x%X"%(src-mb,src), flush=True)
else:
    res["ts_status"]="NAO DERIVADO"
print(json.dumps({k:res[k] for k in res if k!="dump64"}, indent=1)[:3000])
json.dump(res,open(out,"w"),indent=1); print("json:",out)