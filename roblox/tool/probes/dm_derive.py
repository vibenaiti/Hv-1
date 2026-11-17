"""po_ts_hunt.py — derivacao pelo TaskScheduler (ancora de EXECUCAO, nao de string de servico).

Cadeia: string "WaitingHybridScriptsJob" -> campo nome do job (job+0x18, char*) -> objeto job ->
ponteiro para ScriptContext/FakeDataModel -> DataModel. O place_id e' o SELO final.
Somente leitura. Uso: po_ts_hunt.py <pid> <placeId> <userId> <module> [out.json]
"""
import ctypes, json, struct, sys
from ctypes import wintypes
kp = ctypes.WinDLL("kernel32", use_last_error=True); kp.OpenProcess.restype = ctypes.c_void_p
pid=int(sys.argv[1]); place=int(sys.argv[2]); uid=int(sys.argv[3]); mod=sys.argv[4]
out=sys.argv[5] if len(sys.argv)>5 else "C:/hv/ts_hunt.json"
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
    snap=kp.CreateToolhelp32Snapshot(0x8|0x10, pid)
    me=ME(); me.dwSize=ctypes.sizeof(me)
    if kp.Module32First(ctypes.c_void_p(snap), ctypes.byref(me)):
        while True:
            if me.szModule.decode(errors="replace").lower()==name.lower():
                kp.CloseHandle(ctypes.c_void_p(snap)); return me.modBaseAddr or 0, me.modBaseSize
            if not kp.Module32Next(ctypes.c_void_p(snap), ctypes.byref(me)): break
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
def scan(pats,cap=200):
    hits={p:[] for p in pats}; total=0
    for base,size in regions():
        off=0
        while off<size:
            want=min(0x100000,size-off); d=rd(base+off,want)
            if d:
                total+=len(d)
                for p in pats:
                    i=0
                    while len(hits[p])<cap:
                        i=d.find(p,i)
                        if i<0: break
                        hits[p].append(base+off+i); i+=1
            off+=max(1,want-8)
    return hits,total
mb,msz = module_base(mod)
res={"pid":pid,"module":mod,"module_base":hex(mb),"module_size":hex(msz),"place_log":place,"user_log":uid}
print("modulo %s base=0x%X size=0x%X" % (mod, mb, msz), flush=True)

# A) strings de job conhecidas (nome de job e' char* em job+0x18)
jobnames=[b"WaitingHybridScriptsJob\x00", b"ScriptContext\x00", b"CoreGui\x00", b"LuaGc\x00"]
hits,scanned=scan(jobnames,cap=64)
res["scanned_bytes"]=scanned
strs={p.decode().rstrip("\x00"): v for p,v in hits.items()}
res["job_name_strings"]={k:[hex(x) for x in v[:6]] for k,v in strs.items()}
print("strings de job:", {k:len(v) for k,v in strs.items()}, "varridos %.1f MB"%(scanned/1e6), flush=True)
if not strs.get("WaitingHybridScriptsJob"):
    json.dump(res,open(out,"w"),indent=1); print("SEM string de job"); sys.exit(1)

# B) back-pointer para a string -> campo nome do job (job = ref-0x18)
pats=[struct.pack("<Q", v) for v in strs["WaitingHybridScriptsJob"]]
refs,_=scan(pats,cap=200)
jobs=[]
for p,srcs in refs.items():
    sva=struct.unpack("<Q",p)[0]
    for src in srcs:
        for noff in (0x18,0x8,0x10,0x20,0x28,0x30):
            job=src-noff
            if not plaus(job): continue
            nm=rq(job+noff)
            if nm==sva and rstr(nm)== "WaitingHybridScriptsJob":
                jobs.append((job,noff))
res["job_candidates"]=[{"job":hex(j),"name_off":hex(o)} for j,o in jobs]
print("jobs candidatos:", res["job_candidates"][:6], flush=True)
if not jobs:
    json.dump(res,open(out,"w"),indent=1); print("SEM job"); sys.exit(1)

# C) do job: ponteiros plausiveis -> ScriptContext -> DataModel (selo = placeId)
def win_has(va,val,span=0x800):
    w=rd(va,span)
    if not w: return None
    for o in range(0,span-8,8):
        if struct.unpack_from("<Q",w,o)[0]==val: return o
    return None
best=None
for job,noff in jobs:
    w=rd(job,0x400)
    if not w: continue
    ptrs=[]
    for o in range(0,0x3F8,8):
        q=struct.unpack_from("<Q",w,o)[0]
        if plaus(q) and not (mb <= q < mb+msz): ptrs.append((o,q))
    for o,q in ptrs:
        sc=win_has(q, place)
        if sc is not None:
            best={"job":job,"job_name_off":noff,"sc_field_off":o,"sc":q,"off_place_id_in_sc":sc}
            break
        p2=rq(q+0x60)
        if plaus(p2):
            off=win_has(p2, place)
            if off is not None:
                best={"job":job,"job_name_off":noff,"sc_field_off":o,"sc":q,"dm":p2,
                      "off_place_id_in_dm":off,"via":"sc+0x60"}
                break
    if best: break
if not best:
    res["error"]="NO_DM_FROM_JOB"
    json.dump(res,open(out,"w"),indent=1); print("job encontrado, mas nenhuma cadeia chegou ao placeId"); sys.exit(1)
res.update({k:(hex(v) if isinstance(v,int) else v) for k,v in best.items()})
dm = best.get("dm")
print("cadeia: job=0x%X (%s) sc=0x%X dm=%s off_placeId=%s" %
      (best["job"], hex(best["sc_field_off"]), best["sc"], hex(dm) if dm else "-",
       hex(best.get("off_place_id_in_dm", best.get("off_place_id_in_sc")))), flush=True)
if dm:
    res["place_id_mem"]=rq(dm+best["off_place_id_in_dm"])
    res["dm_dump64"]=rd(dm,64).hex() if rd(dm,64) else None
# D) OFF_TS_PTR: array de jobs dentro do TS; acha refs para o job e sobe
refs2,_=scan([struct.pack("<Q", best["job"])],cap=200)
slots=[s for p,v in refs2.items() for s in v]
res["job_slots"]=[hex(s) for s in slots[:8]]
if slots:
    first=slots[0]
    # o vetor de jobs: {start,end} - procura quem aponta para 'first-8' (cap do vetor) ou para o vetor
    arr=None
    for s in slots:
        cand=s-8*0  # slot inicial
        arr=s
        break
    # refs para o proprio slot => estrutura que guarda o vetor
    refs3,_=scan([struct.pack("<Q", arr)],cap=100)
    candidates=[src-k for p,v in refs3.items() for src in v for k in (0xC8,0xD0,0x0,0x8,0x10)]
    ts=None
    for c in candidates:
        if not plaus(c): continue
        nm=rstr(rq(c+0x18) or 0)
        if nm: continue
        ts=c; break
    if ts:
        res["task_scheduler"]=hex(ts)
        res["ts_in_module"]=(mb <= ts < mb+msz)
        refs4,_=scan([struct.pack("<Q", ts)],cap=50)
        for p,v in refs4.items():
            for src in v:
                if mb <= src < mb+msz:
                    res["off_ts_ptr"]=hex(src-mb)
                    print("OFF_TS_PTR=0x%X (ponteiro em 0x%X)"%(src-mb,src), flush=True)
print(json.dumps({k:res[k] for k in res if k not in ("job_name_strings",)}, indent=1)[:2500])
json.dump(res,open(out,"w"),indent=1); print("json:",out)