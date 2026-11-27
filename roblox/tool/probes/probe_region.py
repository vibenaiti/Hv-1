
import ctypes, ctypes.wintypes as w, sys, json
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
pid=int(sys.argv[1]); base=int(sys.argv[2],16); start=int(sys.argv[3],16); pages=int(sys.argv[4])
h=k32.OpenProcess(0x1F0FFF,False,pid)
rows=[]
for i in range(pages):
    va=start+i*0x1000; buf=ctypes.create_string_buffer(1); n=ctypes.c_size_t(0)
    ctypes.set_last_error(0)
    ok=k32.ReadProcessMemory(w.HANDLE(h), ctypes.c_void_p(va), buf, 1, ctypes.byref(n))
    rows.append({"va":hex(va),"ok":bool(ok),"read":n.value,"err":ctypes.get_last_error()})
print(json.dumps({"pid":pid,"module_base":hex(base),"range":[hex(start),hex(start+pages*0x1000)],
                  "readable_pages":sum(1 for r in rows if r["ok"]),"total_pages":pages,"pages":rows},indent=0))
