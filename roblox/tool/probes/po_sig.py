"""po_sig.py — mede as assinaturas reais na build viva (para o build_signatures.json).
Le a .text do modulo por RVA e imprime hexdump dos candidatos + a busca do perfil CallS.
Somente leitura. Uso: po_sig.py <pid> <module> <throw_rva> [window]
"""
import ctypes, struct, sys
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); mod=sys.argv[2]; throw=int(sys.argv[3],16); win=int(sys.argv[4],16) if len(sys.argv)>4 else 0x10000
h=kp.OpenProcess(0x0410,False,pid)
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h),ctypes.c_void_p(va),b,n,ctypes.byref(g)) or g.value!=n: return None
    return b.raw
# base + tamanho do modulo
import ctypes.wintypes as wt
class ME(ctypes.Structure):
    _fields_=[("dwSize",wt.DWORD),("th32ModuleID",wt.DWORD),("th32ProcessID",wt.DWORD),
              ("GlblcntUsage",wt.DWORD),("ProccntUsage",wt.DWORD),("modBaseAddr",ctypes.c_void_p),
              ("modBaseSize",wt.DWORD),("hModule",ctypes.c_void_p),("szModule",ctypes.c_char*256),
              ("szExePath",ctypes.c_char*260)]
snap=kp.CreateToolhelp32Snapshot(0x8|0x10,pid)
me=ME(); me.dwSize=ctypes.sizeof(me); base=0
if kp.Module32First(snap,ctypes.byref(me)):
    while True:
        if me.szModule.decode().lower()==mod.lower(): base=me.modBaseAddr; break
        if not kp.Module32Next(snap,ctypes.byref(me)): break
print("base=0x%X modulo=%s" % (base,mod))
def hd(rva,n=16,label=""):
    b=rd(base+rva,n)
    print("  %-22s rva=0x%X  %s" % (label,rva," ".join("%02X"%c for c in b) if b else "ILEGIVEL"))
    return b
tw=rd(base+throw-0x40,0x80)
if tw:
    print("janela em torno do throw (rva 0x%X):" % throw)
    for i in range(0,0x80,16):
        print("   %+04X  %s" % (i-0x40," ".join("%02X"%c for c in tw[i:i+16])))
hd(throw,16,"luaD_throw")
hd(throw-0x30,16,"throw-0x30 (rawrun?)")
hd(0x268C6F0,16,"pfunc 0x268C6F0")
hd(0x268D6F0,16,"pfunc 0x268D6F0 (tabela)")
# perfil CallS: mov rsi,[rdx]=48 8B 32 ; mov ebx,[rdx+8]=8B 5A 08 ; jmp rel32=E9
pats={"CallS exato (48 8B 32 8B 5A 08 E9)":b"\x48\x8B\x32\x8B\x5A\x08\xE9",
      "lea[rdx] (48 8B 32)":b"\x48\x8B\x32",
      "mov ebx,[rdx+8] (8B 5A 08)":b"\x8B\x5A\x08"}
lo=throw-win; hi=throw+win
data=rd(base+lo,hi-lo)
print("janela throw +-%dKB lida=%s" % (win//1024, len(data) if data else 0))
if data:
    for name,p in pats.items():
        hits=[]; i=0
        while True:
            i=data.find(p,i)
            if i<0: break
            hits.append(lo+i); i+=1
            if len(hits)>8: break
        print("  %-32s hits=%d %s" % (name,len(hits),[hex(x) for x in hits[:6]]))
# procura o AOB de 16 B do rawrun em toda a .text
aob=rd(base+throw-0x30,16)
if aob:
    print("AOB do candidato a rawrun:", " ".join("%02X"%c for c in aob))
    txt=rd(base+0x1000,0x66167DC)
    if txt:
        i=txt.find(aob); n=0; first=None
        while i>=0 and n<8:
            if first is None: first=i
            n+=1; i=txt.find(aob,i+1)
        print("  ocorrencias desse AOB na .text: %d (primeira rva=0x%X)" % (n,0x1000+first if first is not None else 0))