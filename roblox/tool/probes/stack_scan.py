#!/usr/bin/env python3
"""stack_scan.py - varre a pilha capturada por um hook e procura a lua_State do Luau.

Entrada: o JSON do hv_snoop (um slot com `rsp` capturado na ENTRADA da funcao) ou um RSP explicito.
Metodo:
  1. le [rsp, rsp+len) do alvo com ReadProcessMemory (pagina a pagina);
  2. para cada qword (passo configuravel, default 16 B como pede a diretiva):
       - se cai na IMAGEM do modulo -> conta como candidato a endereco de retorno (nao e' estado);
       - senao tenta validar como lua_State com os offsets MEDIDOS nesta build:
             tt (byte em L+0x00) == 9      ("thread", calibrado por luaT_typenames)
             global = *(L+0x60);  global - L == 0x90   (assinatura de LG{lua_State;global_State})
             mainthread = *(global+0x1E0) == L        (back-pointer)
             gt = *(L+0x78) com tt == 6               (LuaTable de globais)
  3. imprime cada candidato validado; com --state, compara com a lua_State medida por findstate.py.

NAO inventa offsets: os da diretiva (l_G@0x00, mainth@0x08) estao errados para esta build --
medidos aqui: LS_OFF_global=0x60, GS_OFF_mainthread=0x1E0, LG_DELTA=0x90 (rbx_offsets_luau.h).

uso: <python> stack_scan.py <pid> --rsp 0x... [--len 0x400] [--step 16] [--state 0x...] [--json f]
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import json
import sys
import time

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
LS_OFF_tt, LS_OFF_global, LS_OFF_gt = 0x00, 0x60, 0x78
GS_OFF_mainthread = 0x1E0
LG_DELTA = 0x90


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HMODULE), ("szModule", ctypes.c_wchar * 256), ("szExePath", ctypes.c_wchar * 260)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, wt.LPCVOID, wt.LPVOID, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


def module_base(pid, name="RobloxPlayerBeta.exe"):
    snap = k32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(snap, ctypes.byref(me))
    while ok:
        if me.szModule.lower() == name.lower():
            r = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize)
            k32.CloseHandle(snap)
            return r
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return None


def read(hp, va, n):
    out = b""
    off = 0
    while off < n:
        chunk = min(0x1000 - ((va + off) & 0xFFF), n - off)
        buf = ctypes.create_string_buffer(chunk)
        got = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(wt.HANDLE(hp), ctypes.c_void_p(va + off), buf, chunk, ctypes.byref(got))
        if not ok:
            break
        out += buf.raw[:got.value]
        if got.value < chunk:
            break
        off += chunk
    return out


def q(hp, va):
    b = read(hp, va, 8)
    return int.from_bytes(b, "little") if len(b) == 8 else None


def u8(hp, va):
    b = read(hp, va, 1)
    return b[0] if b else None


def validate(hp, p):
    """Retorna (ok, dict com os testes). Nada e' assumido: cada teste falha em silencio."""
    t = {"tt": None, "global": None, "delta_ok": None, "mainthread": None, "gt_tt": None}
    tt = u8(hp, p + LS_OFF_tt)
    t["tt"] = tt
    if tt != 9:
        return False, t
    g = q(hp, p + LS_OFF_global)
    t["global"] = g
    if not g:
        return False, t
    t["delta_ok"] = (g - p == LG_DELTA)
    if not t["delta_ok"]:
        return False, t
    mt = q(hp, g + GS_OFF_mainthread)
    t["mainthread"] = mt
    if mt != p:
        return False, t
    gt = q(hp, p + LS_OFF_gt)
    gt_tt = u8(hp, gt) if gt else None
    t["gt_tt"] = gt_tt
    return (gt_tt == 6), t


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--rsp", type=lambda s: int(s, 0), required=True)
    ap.add_argument("--len", type=lambda s: int(s, 0), default=0x400)   # 1 KB, como pede a diretiva
    ap.add_argument("--step", type=int, default=16)
    ap.add_argument("--state", type=lambda s: int(s, 0), default=0)
    ap.add_argument("--json", default=None)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--game", action="store_true", help="resolver game_object_addr na tabela de globais da L (--state)")
    ap.add_argument("--json-out", default=None)
    a = ap.parse_args(argv)

    mb = module_base(a.pid, a.module)
    if not mb:
        print(json.dumps({"ok": False, "error": "modulo ausente", "module": a.module}))
        return 2
    base, size = mb
    hp = k32.OpenProcess(0x0410, False, a.pid)
    if not hp:
        print(json.dumps({"ok": False, "error": "openprocess", "err": ctypes.get_last_error()}))
        return 2

    t0 = time.time()
    buf = read(hp, a.rsp, a.len)
    n_qwords = len(buf) // 8
    ret_ptrs = []
    cands = []
    for off in range(0, n_qwords * 8, a.step):
        v = int.from_bytes(buf[off:off + 8], "little")
        if v < 0x10000:
            continue
        if base <= v < base + size:
            ret_ptrs.append({"off": off, "va": v, "rva": hex(v - base)})
            continue
        ok, tests = validate(hp, v)
        if ok:
            cands.append({"off": off, "va": v, "tests": tests})
    dt_ms = (time.time() - t0) * 1000.0

    out = {"ok": True, "pid": a.pid, "rsp": hex(a.rsp), "len": a.len, "len_read": len(buf),
           "step": a.step, "qwords": n_qwords, "ret_addr_candidates": ret_ptrs[:20],
           "ret_addr_count": len(ret_ptrs), "lua_state_candidates": cands, "scan_ms": round(dt_ms, 2),
           "offsets_used": {"LS_global": hex(LS_OFF_global), "GS_mainthread": hex(GS_OFF_mainthread),
                            "LG_DELTA": hex(LG_DELTA)},
           "matches_findstate": (any(c["va"] == a.state for c in cands) if a.state else None)}
    print("rsp=%s lidos=%d B (pedido %d) · qwords=%d · ret_addrs=%d · lua_State=%d · %.2f ms" %
          (hex(a.rsp), len(buf), a.len, n_qwords, len(ret_ptrs), len(cands), dt_ms))
    for c in cands:
        print("  LUA_STATE @0x%X (off +0x%X) tt=9 global=0x%X delta=%s mainthread_ok=%s gt_tt=%s" %
              (c["va"], c["off"], c["tests"]["global"], c["tests"]["delta_ok"],
               c["tests"]["mainthread"] == c["va"], c["tests"]["gt_tt"]))
    if a.state:
        hit = any(c["va"] == a.state for c in cands)
        print("  comparacao com findstate (0x%X): %s" % (a.state, "ENCONTRADA na pilha" if hit else "nao apareceu"))
    # game_object_addr: valor da chave "game" na LuaTable de globais da L (offsets medidos).
    # Precisa de --state (a L medida por findstate): a pilha deste hook nao carrega a VM.
    if a.game and a.state:
        try:
            import findstate as fs
            pr = fs.Proc(a.pid)
            gt = pr.rq(a.state + LS_OFF_gt)
            found, info = fs.table_lookup(pr, gt, {"game", "workspace", "Instance", "game:GetService"})
            out["global_table"] = hex(gt) if gt else None
            out["globals_found"] = found
            if "game" in found:
                out["game_object_addr"] = found["game"]["value_ptr"]
                out["game_value_tt"] = found["game"]["value_tt"]
                print("  game_object_addr = 0x%X (TObject, tt=%s)" % (
                    found["game"]["value_ptr"], found["game"]["value_tt"]))
            else:
                print("  game nao encontrado na tabela de globais (chaves: %s)" % list(found))
        except Exception as e:
            print("  --game falhou: %s" % e)

    if a.json:
        open(a.json, "w", encoding="utf-8").write(json.dumps(out, indent=1))
        print("  json=%s" % a.json)
    k32.CloseHandle(hp)
    return 0 if cands else 3


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))