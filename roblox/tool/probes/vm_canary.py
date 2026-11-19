#!/usr/bin/env python3
"""vm_canary.py — canario de ANCORA da VM Luau (v1.32 D3, hipotese (a): troca de ponteiro numa
tabela gravavel do lua_State).

A hipotese (a) exige, como PRIMEIRA condicao, que exista uma ancora observavel do lua_State:
um modulo carregado que exponha simbolos lua_*, ou um export do proprio executavel. Este probe mede
exatamente isso e FALHA DE FORMA NOMEADA quando nao ha' ancora — nada de "parece que funcionou".

Uso:
  python vm_canary.py --pid <pid>            # alvo real (cliente)
  python vm_canary.py --file <caminho.exe>   # mede exports de um PE (usado como CONTROLE)
Sai 0 somente se encontrar ancora; 3 se nao; 2 em erro de uso.
"""
import argparse
import json
import os
import re
import subprocess
import sys

MSVC = r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207"
DUMPBIN = os.path.join(MSVC, "bin", "Hostx64", "x64", "dumpbin.exe")
INJ = r"C:\hv\injector_apc.exe"
LUA_RE = re.compile(r"^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(lua[A-Za-z0-9_]*|luau_[A-Za-z0-9_]*)", re.I)


def exports_with_lua(path):
    if not os.path.exists(path):
        return [], "arquivo ausente"
    try:
        out = subprocess.run([DUMPBIN, "/exports", path], capture_output=True, text=True, timeout=180).stdout
    except Exception as e:                                     # noqa: BLE001
        return [], f"dumpbin falhou: {e}"
    hits = [m.group(1) for line in out.splitlines() for m in [LUA_RE.match(line)] if m]
    return hits, None


def modules_of(pid):
    out = subprocess.run([INJ, "--pid", str(pid), "--mode", "scan"], capture_output=True, text=True, timeout=180).stdout
    mods = []
    for line in out.splitlines():
        m = re.search(r"V123 MODULE (\S+) base=0x([0-9A-F]+) size=0x([0-9A-F]+)", line)
        if m:
            mods.append({"name": m.group(1), "base": int(m.group(2), 16), "size": int(m.group(3), 16)})
    return mods


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int)
    ap.add_argument("--file")
    a = ap.parse_args()
    if not a.pid and not a.file:
        print("VM_CANARY ERRO: passe --pid ou --file")
        return 2

    if a.file:                                                  # CONTROLE: PE isolado
        hits, err = exports_with_lua(a.file)
        if err:
            print(f"VM_CANARY FAIL file={a.file} motivo={err}")
            return 3
        print(f"VM_CANARY file={a.file} exports_lua={len(hits)} {' '.join(hits[:4])}")
        print("VM_CANARY VERDICT " + ("ANCORA_OK (controle positivo)" if hits else "SEM_ANCORA"))
        return 0 if hits else 3

    mods = modules_of(a.pid)
    lua_mods = [m for m in mods if "lua" in m["name"].lower()]
    print(f"VM_CANARY pid={a.pid} modulos={len(mods)} modulos_com_lua_no_nome={len(lua_mods)}")
    # modulo principal: o maior .exe carregado (a VM Luau do cliente e' estatica dentro dele)
    exes = [m for m in mods if m["name"].lower().endswith(".exe")]
    main_mod = max(exes, key=lambda m: m["size"]) if exes else None
    if main_mod:
        print(f"VM_CANARY pid={a.pid} modulo_principal={main_mod['name']} base=0x{main_mod['base']:X} "
              f"size=0x{main_mod['size']:X} ({main_mod['size'] / (1 << 20):.1f} MB)")
    anchor = bool(lua_mods)
    print(f"VM_CANARY pid={a.pid} ancora_exportada={int(anchor)} "
          f"(criterio: modulo carregado com nome lua*)")
    if anchor:
        print("VM_CANARY VERDICT ANCORA_OK — hipotese (a) testavel, seguir para a troca de ponteiro")
        return 0
    print("VM_CANARY VERDICT SEM_ANCORA — hipotese (a) NAO testavel: nao ha' modulo lua carregado; "
          "o lua_State teria de ser localizado por assinatura dentro do modulo principal (sem simbolos)")
    return 3


if __name__ == "__main__":
    sys.exit(main())