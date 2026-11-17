"""po_aob2.py — unicidade das AOB candidatas: anda por REGIOES lendo 64 KB.
Uma leitura unica de 1 MB falha mesmo com endereco bom (medido: rva 0x1000 le 16 B, falha em 1 MB).
Uso: po_aob2.py <pid> <module>
"""
import ctypes, sys
import ctypes.wintypes as wt
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); mod=sys.argv[2]
h=kp.OpenProcess(0x0410,False,pid)
class ME(ctypes.Structure):
    _fields_=[("dwSize",wt.DWORD),("th32ModuleID",wt.DWORD),("th32ProcessID",wt.DWORD),
              ("GlblcntUsage",wt.DWORD),("ProccntUsage",wt.DWORD),("modBaseAddr",ctypes.c_void_p),
              ("modBaseSize",wt.DWORD),("hModule",ctypes.c_void_p),("szModule",ctypes.c_char*256),
              ("szExePath",ctypes.c_char*260)]
class MBI(ctypes.Structure):
    _fields_=[("BaseAddress",ctypes.c_void_p),("AllocationBase",ctypes.c_void_p),
              ("AllocationProtect",wt.DWORD),("PartitionId",wt.WORD),("RegionSize",ctypes.c_size_t),
              ("State",wt.DWORD),("Protect",wt.DWORD),("Type",wt.DWORD)]
snap=kp.CreateToolhelp32Snapshot(0x8|0x10,pid); me=ME(); me.dwSize=ctypes.sizeof(me); base=size=0
if kp.Module32First(snap,ctypes.byref(me)):
    while True:
        if me.szModule.decode().lower()==mod.lower(): base=me.modBaseAddr; size=me.modBaseSize; break
        if not kp.Module32Next(snap,ctypes.byref(me)): break
print("pid=%d modulo=%s base=0x%X size=0x%X" % (pid,mod,base,size))
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h),ctypes.c_void_p(va),b,n,ctypes.byref(g)) or g.value!=n: return None
    return b.raw
aobs={"throw_16":"4883EC58448BC2488BD1488D4C2420",
      "rawrun_12":"48894C24084883EC38488BC2",
      "fcall_11":"405355564881EC80000000"}
res={k:[] for k in aobs}
tot=0; a=base; end=base+size
while a < end:
    m=MBI()
    if not kp.VirtualQueryEx(ctypes.c_void_p(h),ctypes.c_void_p(a),ctypes.byref(m),ctypes.sizeof(m)): break
    b0=m.BaseAddress or 0; rs=m.RegionSize or 0
    if rs==0: break
    if b0+rs>end: rs=end-b0
    if m.State==0x1000 and not (m.Protect&0x101) and (m.Protect&0xEE):
        off=0
        while off<rs:
            n=min(0x10000,rs-off); d=rd(b0+off,n)
            if d:
                tot+=len(d)
                for k,hx in aobs.items():
                    p=bytes.fromhex(hx); i=0
                    while len(res[k])<=400:
                        i=d.find(p,i)
                        if i<0: break
                        res[k].append(b0+off+i-base); i+=1
            off+=n
    a=b0+rs
print("varrido: %d B (%.1f%% do modulo)" % (tot,100.0*tot/size))
for k,v in res.items(): print("%-12s hits=%-4d rvas=%s" % (k,len(v),[hex(x) for x in v[:6]]))
