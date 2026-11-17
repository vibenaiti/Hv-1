"""po_field.py — o LocalPlayer pode estar em CAMPO DIRETO (nao so' em vetor).
Varre TODOS os qwords plausiveis da janela do Players, le cada objeto candidato e procura o uid
(8 bytes e 4 bytes) e o back-pointer para o Players. Somente leitura.
Uso: po_field.py <pid> <players_va> <uid> [janela]
"""
import ctypes, struct, sys, json
from ctypes import wintypes
kp=ctypes.WinDLL("kernel32",use_last_error=True); kp.OpenProcess.restype=ctypes.c_void_p
pid=int(sys.argv[1]); PL=int(sys.argv[2],16); uid=int(sys.argv[3]); win=int(sys.argv[4],16) if len(sys.argv)>4 else 0x8000
h=kp.OpenProcess(0x0410,False,pid)
def rd(va,n):
    b=ctypes.create_string_buffer(n); g=ctypes.c_size_t(0)
    if not kp.ReadProcessMemory(ctypes.c_void_p(h),ctypes.c_void_p(va),b,n,ctypes.byref(g)) or g.value!=n: return None
    return b.raw
d=rd(PL,win)
print("janela 0x%X B em 0x%X" % (win,PL), flush=True)
ptr=[q for q in range(0,len(d)-8,8) if 0x10000 < struct.unpack_from("<Q",d,q)[0] < 0x7FFFFFFFFFFF]
uniq={}
for q in ptr:
    v=struct.unpack_from("<Q",d,q)[0]
    uniq.setdefault(v,[]).append(q)
print("ponteiros plausiveis na janela: %d (%d unicos)" % (len(ptr),len(uniq)), flush=True)
u8=struct.pack("<Q",uid); u4=struct.pack("<I",uid&0xFFFFFFFF)
found=[]
for i,(v,qs) in enumerate(uniq.items()):
    if i>=3000: break
    kb=rd(v,0x2000)
    if not kb: continue
    p8=kb.find(u8); p4=kb.find(u4)
    if p8<0 and p4<0: continue
    par=[o for o in range(0,len(kb)-8,8) if struct.unpack_from("<Q",kb,o)[0]==PL]
    found.append({"obj":hex(v),"campos_que_apontam": [hex(x) for x in qs[:3]],
                  "uid8_off":hex(p8) if p8>=0 else None,"uid4_off":hex(p4) if p4>=0 else None,
                  "parent_off":[hex(o) for o in par[:3]]})
    print("   obj 0x%X  campo(s)=%s  uid8=%s uid4=%s parent=%s" % (v,[hex(x) for x in qs[:3]],
          hex(p8) if p8>=0 else None, hex(p4) if p4>=0 else None, [hex(o) for o in par[:3]]), flush=True)
    if len(found)>=12: break
print("objetos com o uid:", len(found), flush=True)
json.dump({"players":hex(PL),"uid":uid,"janela":win,"achados":found}, open("C:/hv/field.json","w"), indent=1)