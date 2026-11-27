"""po_aob.py — unicidade das AOB candidatas na .text da build viva (guarda contra falso positivo).
Uso: po_aob.py <pid> <module>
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
TEXT=0x1000; TSZ=0x66167DC
aobs={
 "throw_16":  "4883EC58448BC2488BD1488D4C2420",
 "rawrun_12": "48894C2408" + "4883EC38488BC2",
 "fcall_11":  "405355564881EC80000000",
 "fcall_mov_rsi_rdx": "488B32",
}
res={k:[] for k in aobs}
tot=0; off=0; CH=0x100000
while off < TSZ:
    n=min(CH,TSZ-off); d=rd(base+TEXT+off,n)
    if d:
        tot+=len(d)
        for k,hx in aobs.items():
            if len(res[k])>200: continue
            p=bytes.fromhex(hx); i=0
            while True:
                i=d.find(p,i)
                if i<0: break
                if len(res[k])<=200: res[k].append(TEXT+off+i)
                i+=1
    off+=n
print("text varrido: %d B de %d (%.1f%%)" % (tot,TSZ,100.0*tot/TSZ))
for k,v in res.items():
    print("%-20s hits=%d %s" % (k,len(v),[hex(x) for x in v[:6]]))
