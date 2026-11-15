
import ctypes, ctypes.wintypes as w, sys, json, struct
k32 = ctypes.WinDLL("kernel32", use_last_error=True)

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize",w.DWORD),("th32ModuleID",w.DWORD),("th32ProcessID",w.DWORD),
                ("GlblcntUsage",w.DWORD),("ProccntUsage",w.DWORD),("modBaseAddr",ctypes.POINTER(ctypes.c_byte)),
                ("modBaseSize",w.DWORD),("hModule",w.HMODULE),("szModule",ctypes.c_wchar*256),("szExePath",ctypes.c_wchar*260)]

class MEMORY_BASIC_INFORMATION64(ctypes.Structure):
    _fields_ = [("BaseAddress",ctypes.c_ulonglong),("AllocationBase",ctypes.c_ulonglong),
                ("AllocationProtect",w.DWORD),("__alignment1",w.DWORD),("RegionSize",ctypes.c_ulonglong),
                ("State",w.DWORD),("Protect",w.DWORD),("Type",w.DWORD),("__alignment2",w.DWORD)]

def module_base(pid, name):
    TH32CS_SNAPMODULE=0x8; TH32CS_SNAPMODULE32=0x10
    k32.CreateToolhelp32Snapshot.restype = w.HANDLE
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32, pid)
    if snap == w.HANDLE(-1).value: return None
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(snap, ctypes.byref(me)); found=None
    while ok:
        if me.szModule.lower() == name.lower():
            found = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize); break
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap); return found

def q(pid, va):
    h = k32.OpenProcess(0x1F0FFF, False, pid)
    if not h: return {"error_open": ctypes.get_last_error()}
    mbi = MEMORY_BASIC_INFORMATION64()
    r = k32.VirtualQueryEx(w.HANDLE(h), ctypes.c_void_p(va), ctypes.byref(mbi), ctypes.sizeof(mbi))
    out = {"queried": bool(r)}
    if r:
        out.update({"region_base":hex(mbi.BaseAddress),"region_size":hex(mbi.RegionSize),
                    "state":{0x1000:"MEM_COMMIT",0x10000:"MEM_FREE",0x2000:"MEM_RESERVE"}.get(mbi.State,hex(mbi.State)),
                    "protect":{0:"PAGE_NOACCESS",1:"PAGE_READONLY",2:"PAGE_READWRITE",4:"PAGE_READWRITE(4)",8:"PAGE_WRITECOPY",0x10:"PAGE_EXECUTE",0x20:"PAGE_EXECUTE_READ",0x40:"PAGE_EXECUTE_READWRITE",0x80:"PAGE_EXECUTE_WRITECOPY"}.get(mbi.Protect & 0xFF, hex(mbi.Protect)),
                    "type":{0x20000:"MEM_PRIVATE",0x1000000:"MEM_IMAGE",0x40000:"MEM_MAPPED"}.get(mbi.Type,hex(mbi.Type))})
    buf = ctypes.create_string_buffer(4); n = ctypes.c_size_t(0)
    ctypes.set_last_error(0)
    okr = k32.ReadProcessMemory(w.HANDLE(h), ctypes.c_void_p(va), buf, 4, ctypes.byref(n))
    err = ctypes.get_last_error()
    out.update({"rpm_ok":bool(okr),"read":n.value,"err":err,
                "err_name":{998:"ERROR_NOACCESS",299:"ERROR_PARTIAL_COPY",5:"ERROR_ACCESS_DENIED",87:"ERROR_INVALID_PARAMETER"}.get(err,"none" if okr else hex(err)),
                "first4":buf.raw[:4].hex() if okr else ""})
    k32.CloseHandle(h); return out

pid = int(sys.argv[1])
mb = module_base(pid,"RobloxPlayerBeta.exe")
if not mb: print(json.dumps({"fatal":"module not found in pid"})); sys.exit(2)
base,size = mb
rv = {"0x148E350_GetLuaStateForInstance":0x148E350,"0x2691BD0_loadsafe":0x2691BD0,
      "0x42C8020_luaVM_load":0x42C8020,"0x26A91B0_luau_execute_CONTROL+":0x26A91B0,
      "0x7419400_OpcodeLookupTable_CONTROL+":0x7419400,"0x266A470_luaD_throw_CONTROL+":0x266A470}
res = {"pid":pid,"base":hex(base),"size":hex(size),"probes":{}}
for k,v in rv.items():
    d = q(pid, base+v); d["va"]=hex(base+v); d["rva"]=hex(v); res["probes"][k]=d
print(json.dumps(res, indent=1))
