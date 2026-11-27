import struct

# SSNs lidos do stub real (4C 8B D1 B8 <imm32>) da ntdll DO DISCO.
d = open(r"C:\Windows\System32\ntdll.dll", "rb").read()
pe = struct.unpack_from("<I", d, 0x3c)[0]
nsec = struct.unpack_from("<H", d, pe + 6)[0]
optsz = struct.unpack_from("<H", d, pe + 20)[0]
opt = pe + 24
magic = struct.unpack_from("<H", d, opt)[0]
ddoff = opt + (112 if magic == 0x20B else 96)
exp_rva = struct.unpack_from("<I", d, ddoff)[0]
secs = [struct.unpack_from("<8sIIII", d, pe + 24 + optsz + i * 40) for i in range(nsec)]


def off(rva):
    for nm, vs, va, rs, ro in secs:
        if va <= rva < va + max(vs, rs):
            return ro + (rva - va)
    return None


e = off(exp_rva)
nnames, af, an, ao = [struct.unpack_from("<I", d, e + x)[0] for x in (24, 28, 32, 36)]
fo, no, oo = off(af), off(an), off(ao)
ssn = {}
for i in range(nnames):
    nr = struct.unpack_from("<I", d, no + i * 4)[0]
    p = off(nr)
    end = d.index(b"\0", p)
    name = d[p:end].decode("ascii", "replace")
    if not name.startswith("Nt"):
        continue
    rva = struct.unpack_from("<I", d, fo + struct.unpack_from("<H", d, oo + i * 2)[0] * 4)[0]
    q = off(rva)
    if q is None:
        continue
    b = d[q:q + 8]
    if b[0] == 0x4C and b[1] == 0x8B and b[2] == 0xD1 and b[3] == 0xB8:
        ssn[name] = struct.unpack_from("<I", d, q + 4)[0]

want = [
    ("HvNtAllocateVirtualMemory", "NtAllocateVirtualMemory"),
    ("HvNtWriteVirtualMemory", "NtWriteVirtualMemory"),
    ("HvNtProtectVirtualMemory", "NtProtectVirtualMemory"),
    ("HvNtCreateThreadEx", "NtCreateThreadEx"),
    ("HvNtCreateSection", "NtCreateSection"),
    ("HvNtMapViewOfSection", "NtMapViewOfSection"),
    ("HvNtUnmapViewOfSection", "NtUnmapViewOfSection"),
    ("HvNtQueueApcThread", "NtQueueApcThread"),
    ("HvNtSuspendThread", "NtSuspendThread"),
    ("HvNtResumeThread", "NtResumeThread"),
    ("HvNtGetContextThread", "NtGetContextThread"),
    ("HvNtSetContextThread", "NtSetContextThread"),
    ("HvNtClose", "NtClose"),
    ("HvNtOpenProcess", "NtOpenProcess"),
    ("HvNtOpenThread", "NtOpenThread"),
]

lines = [
    "; hv_syscalls.asm - stubs de syscall com SSN FIXO (imm32), lidos do stub real da ntdll DO DISCO.",
    "; Gerado por C:/hv/gen_stubs.py - nao editar a mao (rode o script).",
    ".code",
    "",
]
for proc, nt in want:
    if nt not in ssn:
        print("AUSENTE:", nt)
        continue
    lines.append("%s proc" % proc)
    lines.append("    mov r10, rcx")
    lines.append("    mov eax, 0%Xh" % ssn[nt])
    lines.append("    syscall")
    lines.append("    ret")
    lines.append("%s endp" % proc)
    lines.append("")
    print("%-26s SSN=0x%03X" % (nt, ssn[nt]))
lines.append("end")
open(r"C:\Users\Administrator\work\hv-1\roblox\src\hv_syscalls.asm", "w").write("\n".join(lines) + "\n")
print("hv_syscalls.asm regravado com", len(want), "stubs")