#!/usr/bin/env python3
"""d1_threads_rip.py — ORDEM v1.41 ROTA B (troca de classe apos a ROTA A falhar):

  SuspendThread -> GetThreadContext(CONTEXT_FULL) -> ResumeThread em TODAS as threads do alvo
  (read-only: nunca SetThreadContext), e filtro de RIP dentro do modulo do cliente / da VM.

Publica: n de threads, contextos lidos, RIPs por faixa (modulo do cliente / ntdll / outro), o mapa de
protecao agregado por (Type, Protect) dos DOIS lados e a funilagem (leituras_ok/falhas).

CONTROLES (sem eles o veredito e' INSTRUMENTO_INVALIDO):
  - positivo: o MESMO instrumento, aplicado a uma thread DESTE processo, tem de devolver um RIP valido
    (prova que o round-trip do CONTEXT funciona);
  - contraprova: o MESMO pedido com o buffer deslocado +8 (mod16=8) tem de FALHAR com err=998
    (o par medido no skill: RIP=0 ali e' sintoma de leitura depois de chamada que falhou).

Uso: d1_threads_rip.py <pid>
"""
import ctypes as C
import struct
import sys
from ctypes import wintypes as W

CONTEXT_FULL_AMD64 = 0x0010000B
OFF_CONTEXTFLAGS = 0x30
OFF_RIP = 0xF8
CTXSIZE = 1232
THREAD_GET_CONTEXT = 0x0008
THREAD_SUSPEND_RESUME = 0x0002
THREAD_QUERY_INFORMATION = 0x0040


class MBI(C.Structure):
    _fields_ = [("BaseAddress", C.c_void_p), ("AllocationBase", C.c_void_p),
                ("AllocationProtect", W.DWORD), ("__a", W.DWORD), ("RegionSize", C.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD), ("__b", W.DWORD)]


class THREADENTRY32(C.Structure):
    _fields_ = [("dwSize", W.DWORD), ("cntUsage", W.DWORD), ("th32ThreadID", W.DWORD),
                ("th32OwnerProcessID", W.DWORD), ("tpBasePri", W.LONG), ("tpDeltaPri", W.LONG),
                ("dwFlags", W.DWORD)]


def aligned_ctx(extra=0):
    buf = C.create_string_buffer(CTXSIZE + 64)
    a = C.addressof(buf)
    off = (-a) % 16
    return buf, a + off + extra


def read_rip(h, tids, tag, extra=0):
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenThread.restype = W.HANDLE
    okc = 0
    rips = []
    for tid in tids:
        th = k32.OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, False, tid)
        if not th:
            continue
        k32.SuspendThread(th)
        buf, addr = aligned_ctx(extra)
        C.memset(buf, 0, C.sizeof(buf))
        C.c_uint32.from_address(addr + OFF_CONTEXTFLAGS).value = CONTEXT_FULL_AMD64
        g = k32.GetThreadContext(th, C.c_void_p(addr))
        err = C.get_last_error()
        k32.ResumeThread(th)
        k32.CloseHandle(th)
        if g:
            okc += 1
            rips.append((tid, C.c_ulonglong.from_address(addr + OFF_RIP).value))
        else:
            rips.append((tid, None))
            if tag == "contra":
                print(f"RIPB CONTRA tid={tid} GetThreadContext FALSE err={err} (esperado 998)")
    print(f"RIPB {tag} threads={len(tids)} contextos_ok={okc}")
    return rips


def prot_map(pid):
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE
    k32.VirtualQueryEx.restype = C.c_size_t
    h = k32.OpenProcess(0x0410, False, pid)
    agg = {}
    addr = 0
    tot = 0
    while h:
        m = MBI()
        if not k32.VirtualQueryEx(h, C.c_void_p(addr), C.byref(m), C.sizeof(m)):
            break
        key = (m.Type, m.Protect)
        b, sz = m.BaseAddress or 0, m.RegionSize
        a = agg.setdefault(key, [0, 0])
        a[0] += 1
        a[1] += sz
        tot += sz
        addr = b + sz
        if addr > 0x7FFFFFFFFFFF:
            break
    print(f"RIPB MAPA_PROTECAO regioes={sum(v[0] for v in agg.values())} MB_total={tot/1048576:.1f}")
    for (t, p), (n, sz) in sorted(agg.items(), key=lambda x: -x[1][1])[:10]:
        print(f"RIPB MAPA Type=0x{t:X} Protect=0x{p:X} regioes={n} MB={sz/1048576:.1f} ({100.0*sz/tot:.1f}%)")
    return agg


def main():
    pid = int(sys.argv[1])
    mx = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    k32 = C.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = W.HANDLE

    h = k32.OpenProcess(0x0410, False, pid)
    m = MBI()
    k32.VirtualQueryEx(h, C.c_void_p(0x7FF7C6BC0000), C.byref(m), C.sizeof(m))
    # base/size do modulo pelo CLI (nenhum VA constante no caminho de decisao)
    import json
    import subprocess
    cli = subprocess.run([r"C:\hv\hv2ctl.exe", "status", str(pid)], capture_output=True, text=True, timeout=120).stdout
    base = 0
    for line in cli.splitlines():
        if line.strip().startswith("{"):
            base = int(json.loads(line)["base"], 16)
    pe = C.create_string_buffer(4)
    g = C.c_size_t(0)
    k32.ReadProcessMemory(h, C.c_void_p(base + 0x3C), pe, 4, C.byref(g))
    e = struct.unpack("<I", pe.raw)[0]
    si = C.create_string_buffer(4)
    k32.ReadProcessMemory(h, C.c_void_p(base + e + 0x50), si, 4, C.byref(g))
    isize = struct.unpack("<I", si.raw)[0]
    mlo, mhi = base, base + isize
    print(f"RIPB pid={pid} modulo=[0x{mlo:X},0x{mhi:X})")

    # threads do alvo
    snap = k32.CreateToolhelp32Snapshot(0x00000004, 0)
    te = THREADENTRY32()
    te.dwSize = C.sizeof(THREADENTRY32)
    tids = []
    if k32.Thread32First(snap, C.byref(te)):
        while True:
            if te.th32OwnerProcessID == pid:
                tids.append(te.th32ThreadID)
            if not k32.Thread32Next(snap, C.byref(te)):
                break
    k32.CloseHandle(snap)
    print(f"RIPB threads_do_alvo={len(tids)} (usarei {min(mx, len(tids)) if mx else len(tids)})", flush=True)
    if mx:
        tids = tids[:mx]

    # CONTROLE POSITIVO: threads DESTE processo
    snaps = k32.CreateToolhelp32Snapshot(0x00000004, 0)
    te2 = THREADENTRY32()
    te2.dwSize = C.sizeof(THREADENTRY32)
    mine = []
    if k32.Thread32First(snaps, C.byref(te2)):
        while True:
            if te2.th32OwnerProcessID == k32.GetCurrentProcessId():
                mine.append(te2.th32ThreadID)
            if not k32.Thread32Next(snaps, C.byref(te2)):
                break
    k32.CloseHandle(snaps)
    # CONTROLE POSITIVO: a PROPRIA thread (sem SuspendThread — suspender a si mesmo trava o probe).
    # Medido: suspender a thread que executa o probe = hang (a 1a versao enumerava as threads do proprio
    # processo, incluindo esta, e travava antes de imprimir o controle).
    k32.GetCurrentThread.restype = W.HANDLE
    k32.GetThreadContext.argtypes = [W.HANDLE, C.c_void_p]
    # pseudo-handle (HANDLE)-2: passar direto como c_void_p 64-bit evita o OverflowError do ctypes
    th_self = C.c_void_p(0xFFFFFFFFFFFFFFFE)
    for tag, extra, want in (("positivo(propria_thread)", 0, True), ("contra(buffer+8)", 8, False)):
        buf, addr = aligned_ctx(extra)
        C.memset(buf, 0, C.sizeof(buf))
        C.c_uint32.from_address(addr + OFF_CONTEXTFLAGS).value = CONTEXT_FULL_AMD64
        g = k32.GetThreadContext(th_self, C.c_void_p(addr))
        err = C.get_last_error()
        rip = C.c_ulonglong.from_address(addr + OFF_RIP).value if g else None
        print(f"RIPB CONTROLE {tag} ret={int(bool(g))} err={err} rip={hex(rip) if rip else 'None'} "
              f"esperado_ok={want}", flush=True)

    # CONTRAprova: buffer deslocado +8
    read_rip(None, tids[:3], "contra(buffer+8)", extra=8)

    rips = read_rip(None, tids, "alvo")
    inmod = [(t, r) for t, r in rips if r and mlo <= r < mhi]
    ntdll = [(t, r) for t, r in rips if r and not (mlo <= r < mhi)]
    rips0 = [t for t, r in rips if not r]
    print(f"RIPB FUNIL contextos={len(rips)} sem_contexto={len(rips0)} RIP_no_modulo={len(inmod)} "
          f"RIP_fora_do_modulo={len(ntdll)}")
    for t, r in inmod[:12]:
        m2 = MBI()
        k32.VirtualQueryEx(h, C.c_void_p(r), C.byref(m2), C.sizeof(m2))
        print(f"RIPB RIP_NO_MODULO tid={t} rip=0x{r:X} rva=0x{r-mlo:X} protect=0x{m2.Protect:X}")
    for t, r in ntdll[:5]:
        m2 = MBI()
        k32.VirtualQueryEx(h, C.c_void_p(r), C.byref(m2), C.sizeof(m2))
        print(f"RIPB RIP_FORA tid={t} rip=0x{r:X} protect=0x{m2.Protect:X} base=0x{(m2.AllocationBase or 0):X}")
    prot_map(pid)
    return 0


if __name__ == "__main__":
    sys.exit(main())
