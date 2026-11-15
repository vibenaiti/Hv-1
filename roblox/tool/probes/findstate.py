#!/usr/bin/env python3
"""findstate.py - encontra e VALIDA o lua_State do cliente Roblox (out-of-process, read-only).

Build alvo declarada: version-4ea8e85481e34f46 (canal 0.747.0.7471481).
Fonte dos RVAs: dump por-build (codexvsberserkerxylo/offsets, versions/version-4ea8e85481e34f46)
para a MESMA hash; reconferido por medicao propria (--anchors) antes de usar.

Por que existe: o projeto do dono (e o ESP do corpus) para em `Instance.new` porque a nossa VM nao e'
a do cliente. Achar o `lua_State` do cliente e' o marco P1.1. Um filtro so (tt == LUA_TTHREAD) ja
promoveu 17 falsos positivos (vetores contendo o ponteiro), entao aqui a aceitacao exige 3 testes
INDEPENDENTES sobre o MESMO ponteiro e imprime quantos candidatos sobreviveram a cada um:

  T1  o byte de tipo do objeto e' o valor que a propria VM chama de "thread" -- calibrado lendo
      luaT_typenames do processo (nao vem de constante chutada);
  T2  back-pointer: *(*(L+0x60) + 0x1E0) == L   (global_State.mainthread aponta de volta para L);
  T3  conteudo conhecido: *(L+0x78) (a tabela de globais gt) e' uma LuaTable (tt==LUA_TTABLE) que
      resolve nomes conhecidos ("game", "workspace", "Instance", "task", ...) para valor nao-nil.

Testes estruturais adicionais (nao substituem T1..T3, mas provam que os offsets estao certos):
  T4  *(L+0x10) e' o RobloxExtraSpace; ExtraSpace+0x18 -> shared_ptr<Shared>; Shared+0x8 e' o
      ScriptContext que sai do WaitingHybridScriptsJob (job+0x1C0) -> localiza QUAL VM e' a do jogo;
  T5  delta global - L == sizeof(lua_State) arredondado (=0x90) -- a assinatura de LG{lua_State;
      global_State} alocado por lua_newstate; um falso positivo nao reproduz isso.

Escopo padrao: memoria MEM_PRIVATE (heap). Medido nesta build: o heap do Lua NAO esta dentro da
imagem do modulo -- varrer so a imagem devolve 0 candidatos legitimos.

Saida: um objeto JSON por invocacao (nada de texto solto).

Uso:
  python findstate.py <pid>                 # bateria completa + extraspaces (identity/caps)
  python findstate.py <pid> --anchors       # so reconfere as ancoras RVA desta build
  python findstate.py <pid> --tt-names      # tabela luaT_typenames do processo
  python findstate.py <pid> --scope all     # inclui MEM_IMAGE/MEM_MAPPED (mais lento)

Usar o python do Blender neste host (nao ha python3 real no PATH):
  "C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe"
"""
import argparse
import ctypes
import ctypes.wintypes as w
import json
import struct
import sys
import time

import numpy as np

PROCESS_ALL = 0x1F0FFF
MEM_COMMIT = 0x1000
MEM_IMAGE = 0x1000000
MEM_MAPPED = 0x40000
MEM_PRIVATE = 0x20000
PAGE_NOACCESS = 0x01
PAGE_GUARD = 0x100

# --- RVAs desta build (version-4ea8e85481e34f46 / 0.747.0.7471481) ---------------------------
RVA = {
    "luaT_typenames": 0x69919E0,
    "luaT_eventname": 0x6991A50,
    "luaO_nilobject": 0x69919C8,
    "luaD_throw": 0x266A470,
    "luaD_rawrunprotected": 0x266A440,
    "lua_pushthread": 0x26642E0,
    "loadsafe": 0x2691BD0,
    "luaVM_load": 0x42C8020,
    "lua_newstate": 0x2672AA0,
    "luau_execute": 0x26A91B0,
    "Task_defer": 0x43BAAD0,
    "Task_spawn": 0x43BAFB0,
    "whjs_step": 0x43B00A0,
    "ScriptContext_Resume": 0x4379900,
    "GetLuaStateForInstance": 0x148E350,
    "OpcodeLookupTable": 0x7419400,
    "OpcodeDecodeTable": 0x7419500,
}
STR_AT = {"bytecode version mismatch": 0x7419604, "RSB1": 0x68CD6B4}
# cadeia do DataModel (identidade do processo: com ela se escolhe o WHSJ do jogo)
OFF_FDM_PTR = 0x8F8E968
OFF_FDM_REALDM = 0x1F8
OFF_TS_PTR = 0x8F1E408
OFF_TS_JOBS_START = 0xC8
OFF_TS_JOBS_END = 0xD0
# --- structs (deslocamentos medidos nesta build) ---------------------------------------------
LS = {"tt": 0x00, "memcat": 0x01, "marked": 0x02, "userdata": 0x10, "global": 0x60, "gt": 0x78}
ES = {"next": 0x00, "_container": 0x08, "prev": 0x10, "shared": 0x18,
      "scriptContext": 0x28, "identity_type": 0x48, "identity_assetid": 0x50, "capabilities": 0x98}
GS = {"mainthread": 0x1E0}
TB = {"tt": 0x00, "lsizenode": 0x05, "sizearray": 0x08, "node": 0x28}
TS = {"len": 0x14, "data": 0x18}
SH = {"scriptContext": 0x08, "scriptVmState": 0x10, "engineContext": 0x18, "threadCount": 0x30}
TV_TT = 0x0C
NODE = 0x20
LUA_TSTRING = 5
LUA_TTABLE = 6
LG_DELTA_EXPECTED = 0x90

WANT_GLOBALS = ["game", "workspace", "Instance", "task", "script", "Enum",
                "CFrame", "Vector3", "Color3", "require", "typeof", "print"]

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = w.HANDLE
k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                  ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", w.DWORD), ("__a", w.DWORD),
                ("RegionSize", ctypes.c_size_t), ("State", w.DWORD),
                ("Protect", w.DWORD), ("Type", w.DWORD), ("__b", w.DWORD)]


class MODULEENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("th32ModuleID", w.DWORD), ("th32ProcessID", w.DWORD),
                ("GlblcntUsage", w.DWORD), ("ProccntUsage", w.DWORD),
                ("modBaseAddr", ctypes.POINTER(ctypes.c_byte)), ("modBaseSize", w.DWORD),
                ("hModule", w.HMODULE), ("szModule", ctypes.c_char * 256),
                ("szExePath", ctypes.c_char * 260)]


k32.Module32First.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.Module32Next.argtypes = [w.HANDLE, ctypes.POINTER(MODULEENTRY32)]
k32.VirtualQueryEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
k32.CreateToolhelp32Snapshot.restype = w.HANDLE
k32.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]
k32.CloseHandle.argtypes = [w.HANDLE]
TH32CS_SNAPMODULE = 0x8
TH32CS_SNAPMODULE32 = 0x10

TYPE_NAME = {MEM_PRIVATE: "private", MEM_IMAGE: "image", MEM_MAPPED: "mapped", 0: "free"}


class Proc:
    def __init__(self, pid):
        self.pid = pid
        self.h = k32.OpenProcess(PROCESS_ALL, False, pid)
        if not self.h:
            raise SystemExit(json.dumps({"ok": False, "error": "OpenProcess",
                                         "err": ctypes.get_last_error()}))
        self.reads = 0
        self.failures = 0

    def rd(self, va, size):
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(self.h, ctypes.c_void_p(va), buf, size, ctypes.byref(got))
        self.reads += 1
        if not ok:
            self.failures += 1
            return buf.raw[:got.value] if got.value else b""
        return buf.raw[:got.value]

    def rq(self, va):
        d = self.rd(va, 8)
        return struct.unpack("<Q", d)[0] if len(d) == 8 else None

    def r32(self, va):
        d = self.rd(va, 4)
        return struct.unpack("<I", d)[0] if len(d) == 4 else None

    def rd1(self, va):
        d = self.rd(va, 1)
        return d[0] if d else None

    def cstr(self, va, n=64):
        d = self.rd(va, n)
        if not d:
            return None
        return d.split(b"\x00")[0].decode("latin1", "replace")


def find_module(p, name):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, p.pid)
    me = MODULEENTRY32()
    me.dwSize = ctypes.sizeof(MODULEENTRY32)
    ok = k32.Module32First(snap, ctypes.byref(me))
    res = (None, None)
    while ok:
        if me.szModule.decode("utf-8", "replace").lower() == name.lower():
            res = (ctypes.cast(me.modBaseAddr, ctypes.c_void_p).value, me.modBaseSize)
            break
        ok = k32.Module32Next(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return res


def walk_regions(p, lo=0x10000, hi=0x7FFFFFFFFFFF):
    """Anda o espaco de endereco inteiro com VirtualQueryEx e devolve as regioes legiveis."""
    out, a = [], lo
    while a < hi:
        m = MBI()
        if not k32.VirtualQueryEx(p.h, ctypes.c_void_p(a), ctypes.byref(m), ctypes.sizeof(m)):
            break
        sz = m.RegionSize or 0x1000
        if (m.State == MEM_COMMIT and not (m.Protect & PAGE_GUARD)
                and (m.Protect & 0xFF) != PAGE_NOACCESS):
            out.append({"va": a, "size": sz, "protect": m.Protect, "type": m.Type,
                        "kind": TYPE_NAME.get(m.Type, "other")})
        a += sz
    return out


def stream_regions(p, regs, fn, chunk=4 << 20):
    """Le cada regiao em pedacos e chama fn(va_do_pedaco, bytes). Devolve bytes lidos."""
    total = 0
    for r in regs:
        off = 0
        while off < r["size"]:
            step = min(chunk, r["size"] - off)
            d = p.rd(r["va"] + off, step)
            if not d:
                break
            total += len(d)
            fn(r["va"] + off, d)
            off += len(d)
            if len(d) < step:
                break
    return total


def tt_names(p, base):
    """luaT_typenames nesta build e' uma tabela de `const char*` (nao TString*)."""
    n = (RVA["luaT_eventname"] - RVA["luaT_typenames"]) // 8
    out = {}
    for i in range(n):
        ptr = p.rq(base + RVA["luaT_typenames"] + i * 8)
        out[i] = p.cstr(ptr, 32) if ptr else None
    return out


def tstring(p, ts):
    if not ts:
        return None
    ln = p.r32(ts + TS["len"])
    if not ln or ln > 64:
        return None
    d = p.rd(ts + TS["data"], ln)
    return d.decode("latin1", "replace") if len(d) == ln else None


def table_lookup(p, tbl, want, cap=65536):
    """Chaves string da parte hash de uma LuaTable: {nome: {value_tt, value_ptr}}."""
    lsz = p.rd1(tbl + TB["lsizenode"])
    node = p.rq(tbl + TB["node"])
    info = {"tt": p.rd1(tbl + TB["tt"]), "lsizenode": lsz, "node": node}
    if lsz is None or not node or lsz > 24:
        return {}, info
    n = min(1 << lsz, cap)
    buf = p.rd(node, NODE * n)
    if len(buf) < NODE * n:
        return {}, info
    found = {}
    for i in range(n):
        b = i * NODE
        ktt = struct.unpack_from("<i", buf, b + 0x10 + TV_TT)[0]
        if ktt != LUA_TSTRING:
            continue
        kp = struct.unpack_from("<Q", buf, b + 0x10)[0]
        s = tstring(p, kp)
        if s in want:
            found[s] = {"value_tt": struct.unpack_from("<i", buf, b + TV_TT)[0],
                        "value_ptr": struct.unpack_from("<Q", buf, b)[0]}
    info["nodes_scanned"] = n
    return found, info


def jobs(p, base):
    ts = p.rq(base + OFF_TS_PTR)
    if not ts:
        return []
    lo, hi = p.rq(ts + OFF_TS_JOBS_START), p.rq(ts + OFF_TS_JOBS_END)
    out = []
    if not lo or not hi or hi <= lo:
        return out
    for i in range(min((hi - lo) // 8, 512)):
        j = p.rq(lo + i * 8)
        if not j:
            continue
        out.append({"i": i, "job": j, "name": p.cstr(p.rq(j + 0x18) or 0) or "?"})
    return out


def script_contexts(p, base):
    """WaitingHybridScriptsJob -> job+0x1C0 = ScriptContext (cujo +0x60 e' o DataModel)."""
    fake = p.rq(base + OFF_FDM_PTR)
    dm = p.rq(fake + OFF_FDM_REALDM) if fake else None
    out = {"datamodel": dm, "whsj": []}
    for j in jobs(p, base):
        if "WaitingHybridScript" not in j["name"]:
            continue
        sc = p.rq(j["job"] + 0x1C0)
        out["whsj"].append({"job": j["job"], "scriptContext": sc,
                            "sc_plus60": p.rq(sc + 0x60) if sc else None,
                            "p198_fakedm": p.rq(j["job"] + 0x198),
                            "is_game_vm": bool(sc) and p.rq(sc + 0x60) == dm})
    return out


def extraspace_of(p, state_va):
    ud = p.rq(state_va + LS["userdata"])
    if not ud:
        return None, None
    shared = p.rq(ud + ES["shared"])
    rec = {"extraspace_va": ud,
           "scriptContext": p.rq(ud + ES["scriptContext"]),
           "identity_type": p.r32(ud + ES["identity_type"]),
           "identity_assetid": p.rq(ud + ES["identity_assetid"]),
           "capabilities": p.rq(ud + ES["capabilities"]),
           "next": p.rq(ud + ES["next"]), "prev": p.rq(ud + ES["prev"]),
           "container": p.rq(ud + ES["_container"]), "shared": shared}
    if shared:
        rec["shared_scriptContext"] = p.rq(shared + SH["scriptContext"])
        rec["shared_scriptVmState"] = p.rq(shared + SH["scriptVmState"])
        rec["shared_engineContext"] = p.rq(shared + SH["engineContext"])
        rec["shared_threadCount"] = p.r32(shared + SH["threadCount"])
    return rec, shared


def extraspace_ring(p, es_va, limit=64):
    """Anda a lista intrusiva (_container) a partir de um ExtraSpace: identidades dos irmaos."""
    cont = p.rq(es_va + ES["_container"])
    if not cont:
        return {"container": None, "members": []}
    head = p.rq(cont + 0x8)
    members, seen, cur = [], set(), head
    while cur and cur not in seen and len(members) < limit:
        seen.add(cur)
        members.append({
            "extraspace_va": cur,
            "identity_type": p.r32(cur + ES["identity_type"]),
            "identity_assetid": p.rq(cur + ES["identity_assetid"]),
            "capabilities": p.rq(cur + ES["capabilities"]),
            "scriptContext": p.rq(cur + ES["scriptContext"]),
            "next": p.rq(cur + ES["next"]),
        })
        cur = p.rq(cur + ES["next"])
    return {"container": cont, "count_field": p.rq(cont), "members": members}


def anchors(p, base):
    res = {}
    for name, rva in RVA.items():
        head = p.rd(base + rva, 24)
        res[name] = {"rva": hex(rva), "va": hex(base + rva),
                     "readable": len(head) == 24, "head16": head[:16].hex()}
    for s, rva in STR_AT.items():
        nb = s.encode()
        d = p.rd(base + rva, len(nb))
        res["str:" + s] = {"rva": hex(rva), "bytes_at_rva": d.decode("latin1", "replace"),
                           "match": d == nb}
    res["opcode_tables"] = {
        "OpcodeLookupTable_256": p.rd(base + RVA["OpcodeLookupTable"], 256).hex(),
        "OpcodeDecodeTable_256": p.rd(base + RVA["OpcodeDecodeTable"], 256).hex(),
    }
    return res


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("pid", type=int)
    ap.add_argument("--module", default="RobloxPlayerBeta.exe")
    ap.add_argument("--scope", choices=["private", "image", "all"], default="private")
    ap.add_argument("--anchors", action="store_true")
    ap.add_argument("--tt-names", action="store_true")
    ap.add_argument("--no-es", action="store_true")
    a = ap.parse_args(argv)

    p = Proc(a.pid)
    base, size = find_module(p, a.module)
    if not base:
        print(json.dumps({"ok": False, "error": "modulo", "wanted": a.module}))
        return 1
    out = {"ok": True, "pid": a.pid, "module": a.module, "base": base, "base_hex": hex(base),
           "size": size, "build_hash_expected": "version-4ea8e85481e34f46",
           "channel_expected": "0.747.0.7471481"}

    if a.anchors:
        out["anchors"] = anchors(p, base)
        out["anchors_cross_check"] = {
            "luaD_throw_bytes_match_aob_2024": out["anchors"]["luaD_throw"]["head16"].startswith(
                "4883ec58448bc2488bd1488d4c2420"),
        }
        print(json.dumps(out, indent=1))
        return 0

    names = tt_names(p, base)
    out["tt_names"] = {str(i): n for i, n in names.items()}
    thread_tt = [i for i, n in names.items() if n == "thread"]
    out["thread_tt"] = thread_tt
    if a.tt_names:
        print(json.dumps(out, indent=1))
        return 0
    if not thread_tt:
        out["error"] = "luaT_typenames nao decodificou: sem valor para 'thread'"
        print(json.dumps(out, indent=1))
        return 2
    tt = thread_tt[0]

    allregs = walk_regions(p)
    scope = [r for r in allregs if a.scope == "all" or r["kind"] == a.scope]
    out["address_space"] = {
        "regions_readable": len(allregs),
        "bytes_by_kind": {k: sum(r["size"] for r in allregs if r["kind"] == k)
                          for k in ("private", "image", "mapped", "other")},
        "scope": a.scope, "scope_regions": len(scope),
        "scope_bytes": sum(r["size"] for r in scope),
    }

    # ---- T1: candidatos pelo byte de tipo, com o par (memcat, marked) tambem pequeno ----------
    hist, c1 = {}, []
    def pass1(va0, d):
        n = len(d) // 8 * 8
        b = np.frombuffer(d[:n], dtype=np.uint8)
        v = b[0::8]
        cnt = np.bincount(v, minlength=16)[:16]
        for t, c in enumerate(cnt):
            if c:
                hist[t] = hist.get(t, 0) + int(c)
        sel = np.nonzero(v == tt)[0]
        for i in sel:
            o = int(i) * 8
            if b[o + LS["memcat"]] < 32 and b[o + LS["marked"]] < 32:
                c1.append(va0 + o)
    t0 = time.time()
    scanned = stream_regions(p, scope, pass1)
    out["scan"] = {"seconds": round(time.time() - t0, 2), "bytes_scanned": scanned,
                   "read_calls": p.reads}
    out["tt_histogram_top"] = sorted(hist.items(), key=lambda kv: -kv[1])[:8]
    out["tt_candidates_count"] = len(c1)

    # ---- T2: global->mainthread == L ---------------------------------------------------------
    surv2 = []
    for L in c1:
        g = p.rq(L + LS["global"])
        if not g or g < 0x10000:
            continue
        if p.rq(g + GS["mainthread"]) != L:
            continue
        surv2.append({"state_va": L, "global_va": g})
    out["t2_mainthread_backptr_count"] = len(surv2)

    # ---- T3 + estruturais --------------------------------------------------------------------
    scinfo = script_contexts(p, base)
    scs = [s["scriptContext"] for s in scinfo["whsj"] if s.get("scriptContext")]
    out["script_contexts"] = scinfo
    survivors = []
    for s in surv2:
        L, g = s["state_va"], s["global_va"]
        gt = p.rq(L + LS["gt"])
        keys, info = ({}, {}) if not gt else table_lookup(p, gt, WANT_GLOBALS)
        rec = dict(s, gt_va=gt, gt_tt=info.get("tt"), gt_lsizenode=info.get("lsizenode"),
                   gt_nodes_scanned=info.get("nodes_scanned"), gt_keys=sorted(keys),
                   lg_delta=g - L, lg_delta_ok=(g - L == LG_DELTA_EXPECTED))
        if keys:
            es, shared = extraspace_of(p, L)
            rec["extraspace"] = es
            rec["shared_threadCount"] = (es or {}).get("shared_threadCount")
            rec["gt_key_count"] = len(keys)
            rec["t4_game_vm"] = bool(es) and es.get("shared_scriptContext") in scs
            rec["t4_shared_scriptContext"] = (es or {}).get("shared_scriptContext")
            survivors.append(rec)
    out["t3_gt_has_known_global_count"] = len(survivors)
    out["survivors"] = survivors

    # ---- eleicao: exige as GLOBAIS DO ENGINE no gt, e so' entre esses o MAIOR threadCount --------
    # Correcao (medida no cliente vivo): a eleicao antiga era `t4_game_vm` + maior shared.threadCount.
    # Medido: os 4 sobreviventes sao TODOS t4=True e o de maior threadCount carregava um `gt` SEM
    # `game` (a VM do jogo registra game/Instance/workspace/task; a de maior churn nao). Eleger pelo
    # threadCount sozinho escolhia uma VM, nao a do jogo -- e foi o que fez `gt resolve game` e o
    # check do TSTR reprovarem. O criterio que identifica a VM do jogo e' o CONTEUDO do gt.
    def _keys(s):
        return set(s.get("gt_keys") or [])

    def _thr(s):
        return (s.get("extraspace") or {}).get("shared_threadCount") or s.get("shared_threadCount") or 0

    has_game = [s for s in survivors if "game" in _keys(s)]
    engine = [s for s in has_game if _keys(s) & {"workspace", "Instance", "task"}]
    pool = engine or has_game
    selection_weak = not has_game
    if pool:
        best = max(pool, key=_thr)
        rule = ("gt contem 'game'" + (" + um de workspace/Instance/task" if engine else "")
                + "; entre esses, MAIOR shared.threadCount")
    elif survivors:
        # nao eleger no escuro: NENHUM candidato tem 'game' -> reporte fraco e diga a regra usada
        best = max(survivors, key=lambda s: (len(_keys(s)), _thr(s)))
        rule = "NENHUM gt com 'game': fallback pelo MAIOR numero de chaves em gt (tie-break threadCount)"
    else:
        best = None
        rule = "sem sobreviventes"
    out["selection_rule"] = rule
    out["selection_weak"] = selection_weak
    out["selection_pool_size"] = len(pool)
    out["selected"] = best

    if best and not a.no_es:
        out["extraspace_ring"] = extraspace_ring(p, best["extraspace"]["extraspace_va"])

    if best:
        out["acceptance"] = [
            {"test": "T1 byte de tipo == valor de 'thread' em luaT_typenames",
             "pass": True, "detail": "tt=%d nome=%r" % (tt, names.get(tt))},
            {"test": "T2 *(*(L+0x60)+0x1E0) == L (global_State.mainthread)",
             "pass": True, "detail": "state=%#x global=%#x" % (best["state_va"], best["global_va"])},
            {"test": "T3 *(L+0x78) e' LuaTable(tt=6) com nomes conhecidos",
             "pass": bool(best["gt_keys"]),
             "detail": "gt_tt=%s chaves=%s" % (best["gt_tt"], ",".join(best["gt_keys"]))},
            {"test": "T4 ExtraSpace->Shared->scriptContext == ScriptContext do WHSJ do jogo",
             "pass": bool(best.get("t4_game_vm")),
             "detail": "shared.ctx=%s WHSJ.ctx=%s" % (hex(best.get("t4_shared_scriptContext") or 0),
                                                      [hex(x) for x in scs])},
            {"test": "T5 global - L == 0x90 (assinatura de LG{lua_State;global_State})",
             "pass": bool(best["lg_delta_ok"]), "detail": "delta=%#x" % best["lg_delta"]},
        ]
        out["acceptance_pass"] = sum(1 for t in out["acceptance"] if t["pass"])
    else:
        out["acceptance"], out["acceptance_pass"] = [], 0
    out["rpm_reads"], out["rpm_failures"] = p.reads, p.failures
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
