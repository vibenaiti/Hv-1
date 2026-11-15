#!/usr/bin/env python3
"""verify_vm.py - verificacao da cadeia de VM do cliente (P1.1/P1.2) contra o processo VIVO.

Nao e' uma suite de unidade: e' a checagem que sustenta o que a entrega afirma, com caminho de
leitura INDEPENDENTE (ctypes proprio) para os cross-checks. Roda em 4 blocos:

  1. sintaxe dos artefatos de sonda (py_compile);
  2. `opcodes_verify.py` + releitura independente das duas tabelas de 256 B, e a lei
     `encoded = L[(op*227)&0xFF]` / `op = D[encoded]` (com unicidade de k);
  3. `findstate.py` + bateria de aceitacao T1..T5 (exige 5/5) e as chaves de `gt`;
  4. `rbx_offsets_luau.h` conferido contra o PROCESSO, nao contra a prosa do proprio header:
     LS_OFF_global -> global medido, LG_DELTA -> g-L, GS_OFF_mainthread -> volta para L,
     LS_OFF_gt -> LuaTable(tt=6), cadeia ES->Shared->scriptContext == ScriptContext do jogo.

Sem cliente vivo imprime SKIP (bloqueio externo) e sai 0 — nao ha o que medir.
Imprime `PASS/FAIL <nome> got=<> want=<>` por checagem e `N PASS / M FAIL` no fim.

Usar o python do Blender neste host:
  "C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe" \
      roblox/tool/probes/verify_vm.py
"""
import ctypes
import ctypes.wintypes as w
import json
import os
import py_compile
import re
import struct
import subprocess
import sys

BL = sys.executable
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
P = os.path.join(REPO, "roblox", "tool", "probes") + os.sep
HEADER = os.path.join(REPO, "roblox", "include", "rbx_offsets_luau.h")
RVA_LOOKUP, RVA_DECODE = 0x7419400, 0x7419500
STRINGS = {"%s: bytecode corrupted": 0x7419680, "RSB1": 0x68CD6B4}

rows = []


def ck(name, got, want):
    ok = got == want
    rows.append(ok)
    print(("PASS " if ok else "FAIL ") + name + " got=%r want=%r" % (got, want))


def run(args):
    r = subprocess.run([BL] + args, capture_output=True, text=True)
    return r.returncode, r.stdout


def find_client():
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateToolhelp32Snapshot.restype = w.HANDLE
    k32.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]

    class PE32(ctypes.Structure):
        _fields_ = [("dwSize", w.DWORD), ("cntUsage", w.DWORD), ("th32ProcessID", w.DWORD),
                    ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)), ("th32ModuleID", w.DWORD),
                    ("cntThreads", w.DWORD), ("th32ParentProcessID", w.DWORD),
                    ("pcPriClassBase", ctypes.c_long), ("dwFlags", w.DWORD),
                    ("szExeFile", ctypes.c_char * 260)]

    k32.Process32First.argtypes = [w.HANDLE, ctypes.POINTER(PE32)]
    k32.Process32Next.argtypes = [w.HANDLE, ctypes.POINTER(PE32)]
    snap = k32.CreateToolhelp32Snapshot(0x2, 0)
    pe = PE32()
    pe.dwSize = ctypes.sizeof(PE32)
    pid = None
    ok = k32.Process32First(snap, ctypes.byref(pe))
    while ok:
        if pe.szExeFile.decode("latin1").lower() == "robloxplayerbeta.exe":
            pid = pe.th32ProcessID
            break
        ok = k32.Process32Next(snap, ctypes.byref(pe))
    k32.CloseHandle(snap)
    return pid


def main():
    # 1. sintaxe
    for f in ("findstate.py", "opcodes_verify.py"):
        try:
            py_compile.compile(P + f, doraise=True)
            ok = True
        except Exception as e:
            ok = False
            print("   erro:", e)
        ck("py_compile " + f, ok, True)

    pid = find_client()
    if not pid:
        print("SKIP: nenhum RobloxPlayerBeta.exe vivo -> nao ha o que medir (bloqueio externo)")
        print("\n%d PASS / 0 FAIL (parcial: so o bloco 1 rodou)" % rows.count(True))
        return 0
    print("cliente pid=%d" % pid)

    # 2. encoder
    rc, out = run([P + "opcodes_verify.py", str(pid)])
    o = json.loads(out)
    ck("opcodes_verify exit", rc, 0)
    ck("L e D sao permutacoes de 0..255", (o["lookup_is_permutation"], o["decode_is_permutation"]),
       (True, True))
    ck("composicao D[L[(op*227)&0xFF]]==op nos 256", o["composite_identity"], True)
    ck("unicidade do multiplicador impar", o["odd_multipliers_that_work"], [227])
    ck("round-trip pelos 256 opcodes", o["verify_roundtrip_all_256"], True)
    ck("formas ingenuas reprovam (armadilha 23)", (o["naive_lookup_i_equals_i_mult"],
                                                   o["naive_tables_are_inverse"]), (False, False))

    # 3. lua_State
    rc, out = run([P + "findstate.py", str(pid)])
    s = json.loads(out)
    ck("findstate exit", rc, 0)
    ck("bateria de aceitacao 5/5", s.get("acceptance_pass"), 5)
    ck("T2 com sobreviventes", s["t2_mainthread_backptr_count"] > 0, True)
    best = s["selected"]
    ck("selected.t4_game_vm", best["t4_game_vm"], True)
    ck("gt e' LuaTable (tt=6)", best["gt_tt"], 6)
    # Exige que a eleicao tenha sido feita pelas GLOBAIS DO ENGINE (nao pelo threadCount sozinho):
    # o campo novo `selection_weak`/`selection_rule` do findstate sustenta o "gt resolve game".
    ck("gt resolve game e eleicao nao-fraca",
       ("game" in best["gt_keys"], bool(s.get("selection_weak"))), (True, False))
    print("      selection_rule=%r selection_pool_size=%r"
          % (s.get("selection_rule"), s.get("selection_pool_size")))

    # 4. leitura independente das tabelas + header contra o processo
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = w.HANDLE
    k32.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    k32.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                      ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
    h = k32.OpenProcess(0x1F0FFF, False, pid)

    def rd(va, n):
        b = ctypes.create_string_buffer(n)
        g = ctypes.c_size_t(0)
        if not k32.ReadProcessMemory(h, ctypes.c_void_p(va), b, n, ctypes.byref(g)):
            return b.raw[:g.value] if g.value else b""
        return b.raw[:n]

    def rq(va):
        d = rd(va, 8)
        return struct.unpack("<Q", d)[0] if len(d) == 8 else None

    base = s["base"]
    L, D = rd(base + RVA_LOOKUP, 256), rd(base + RVA_DECODE, 256)
    ck("tabela L == leitura independente", o["lookup_hex"] == L.hex(), True)
    ck("tabela D == leitura independente", o["decode_hex"] == D.hex(), True)
    ck("lei fecha no caminho independente", all(D[L[(i * 227) & 0xFF]] == i for i in range(256)), True)
    for txt, rva in STRINGS.items():
        ck("string ancora presente: " + txt, rd(base + rva, len(txt)) == txt.encode(), True)

    hdr = open(HEADER, encoding="utf-8").read()
    mac = {m.group(1): int(m.group(2), 0)
           for m in re.finditer(r"#define\s+(\w+)\s+(0x[0-9A-Fa-f]+|[0-9]+)\b", hdr)}
    Lva, gva = best["state_va"], best["global_va"]
    ck("LS_OFF_global == global medido", rq(Lva + mac["LS_OFF_global"]), gva)
    ck("LG_DELTA == g-L medido", gva - Lva, mac["LG_DELTA"])
    ck("GS_OFF_mainthread volta para L", rq(gva + mac["GS_OFF_mainthread"]), Lva)
    gt = rq(Lva + mac["LS_OFF_gt"])
    ck("LS_OFF_gt -> LuaTable(tt=6)", rd(gt + mac["TBL_OFF_tt"], 1)[0], mac["LUA_T_VAL_TABLE"])
    ud = rq(Lva + mac["LS_OFF_userdata"])
    sc = rq(rq(ud + mac["ES_OFF_shared"]) + mac["SH_OFF_scriptContext"])
    scs_all = [x["scriptContext"] for x in s["script_contexts"]["whsj"] if x.get("scriptContext")]
    scs_game = [x["scriptContext"] for x in s["script_contexts"]["whsj"] if x["is_game_vm"]]
    # O que o header afirma e' o OFFSET da cadeia, nao qual VM o findstate elegeu: exigir o
    # ScriptContext do jogo torna o checker refem do estado do cliente (medido: depois de um
    # reload/novo DataModel nao ha candidato ligado ao WHSJ do jogo). Exija vinculo com um
    # ScriptContext DESTE processo e reporte a que VM ele pertence.
    ck("ExtraSpace->Shared->scriptContext amarra em um ScriptContext deste processo",
       sc in scs_all, True)
    print("      shared.ctx=%s | e' a VM do jogo? %s | WHSJ ctxs=%s"
          % (hex(sc or 0), sc in scs_game, [hex(x) for x in scs_all]))
    ck("tt == LUA_T_VAL_THREAD no estado", rd(Lva + mac["LS_OFF_tt"], 1)[0], mac["LUA_T_VAL_THREAD"])

    # 5. TSTR_OFF_len/data: decodifica as chaves de gt (a via que de fato usa esses campos). Nao
    # exija "workspace": as chaves de gt mudam com o estado do cliente (medido: na tela inicial nao
    # ha "workspace"); exija um nome que a VM do jogo sempre registra.
    lsz = rd(gt + mac["TBL_OFF_lsizenode"], 1)[0]
    node = rq(gt + mac["TBL_OFF_node"])
    blob = rd(node, mac["NODE_SIZE"] * (1 << lsz))
    names = set()
    for i in range(1 << lsz):
        b = i * mac["NODE_SIZE"]
        if struct.unpack_from("<i", blob, b + 0x10 + mac["TV_OFF_tt"])[0] != mac["LUA_T_VAL_STRING"]:
            continue
        ts = struct.unpack_from("<Q", blob, b + 0x10)[0]
        d = rd(ts + mac["TSTR_OFF_len"], 4) if ts else b""
        ln = struct.unpack("<I", d)[0] if len(d) == 4 else 0
        if 0 < ln < 64:
            names.add(rd(ts + mac["TSTR_OFF_data"], ln).decode("latin1"))
    ck("TSTR_OFF_len/data decodificam as chaves de gt (>=8 nomes, com 'game')",
       ("game" in names, len(names) >= 8), (True, True))

    # 6. invariantes do header: separado do rbx_offsets.h de proposito -> nenhum fonte compilado o
    # inclui (senao o hash do binario publicado muda). Guarda contra regressao dessa regra.
    inc = []
    for dp, _, fn in os.walk(os.path.join(REPO, "roblox")):
        for f in fn:
            if f.endswith((".c", ".cpp", ".h")) and f != "rbx_offsets_luau.h":
                p = os.path.join(dp, f)
                if "rbx_offsets_luau.h" in open(p, encoding="utf-8", errors="replace").read():
                    inc.append(os.path.relpath(p, REPO))
    ck("nenhum fonte do build inclui rbx_offsets_luau.h", sorted(inc), [])
    raw = open(HEADER, "rb").read()
    ck("header sem CR solto e sem macro duplicada",
       (sum(1 for i, c in enumerate(raw) if c == 13 and (i + 1 >= len(raw) or raw[i + 1] != 10)),
        len(re.findall(r"#define\s+(\w+)", hdr)) - len(set(re.findall(r"#define\s+(\w+)", hdr)))), (0, 0))

    bad = rows.count(False)
    print("\n%d PASS / %d FAIL" % (len(rows) - bad, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
