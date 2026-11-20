#!/usr/bin/env python3
"""place_run.py — ORDEM v1.48 E1: `hv2ctl place-run` como PRODUTO.

Ciclo COMPLETO pelo Studio MCP (StudioMCP.exe, stdio JSON-RPC; 39 tools medidas por tools/list):
  a) get_studio_state (exige Edit) -> autorar/atualizar Script em ServerScriptService com o FONTE do arquivo
  b) ligar HttpService.HttpEnabled NA SESSAO (sem save_place)
  c) start_stop_play is_start=true -> esperar o efeito (poll do listener) -> is_start=false
  d) coletar: eventos do listener local (nonce), saida do console (get_console_output), Source lido de volta
  e) provar sha_src == sha_readback, apagar o Script com --clean, e devolver JSON de UMA linha

Nao mexe em hv2ctl.exe (arquivo do outro escritor): a ferramenta entra como `hv2ctl-place-run` (este script +
o .bat ao lado). Negative case: script com erro de sintaxe NAO pode devolver ok — sai exit 3 nomeado.

Uso:
  place_run.py <script.lua> [--name NOME] [--wait 20] [--clean] [--console-pattern P] [--out DIR]
Saida: 1 linha JSON + exit 0 (ok) / 3 (premissa: sintaxe/erro no console) / 4 (efeito nao observado) / 5 (instrumento).
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time

EXE = r"C:\Program Files\Roblox\Versions\version-8d7a1009c17e4ff8\StudioMCP.exe"
LOG = r"C:/hv/e1_events.log"
PLACE_FALLBACK = 0


def sha(b):
    return hashlib.sha256(b).hexdigest()


def mcp_call(tool, args, wait=25.0, init_wait=6.0):
    """uma chamada tools/call ao StudioMCP; devolve (texto, isError)."""
    p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                              "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                         "clientInfo": {"name": "hv2ctl-place-run", "version": "1.0"}}}) + "\n")
    p.stdin.flush()
    time.sleep(init_wait)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                              "params": {"name": tool, "arguments": args}}) + "\n")
    p.stdin.flush()
    time.sleep(wait)
    p.stdin.close()
    try:
        out, _ = p.communicate(timeout=20)
    except Exception:
        p.kill()
        out = ""
    for line in (out or "").splitlines():
        if '"id":2' in line:
            try:
                d = json.loads(line)
                res = d.get("result", {})
                txt = "".join(c.get("text", "") for c in res.get("content", []) if isinstance(c, dict))
                return txt, bool(res.get("isError"))
            except Exception:
                return line[:400], True
    return "", True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("script")
    ap.add_argument("--name", default="")
    ap.add_argument("--wait", type=float, default=20.0)
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--console-pattern", default="")
    ap.add_argument("--out", default="C:/hv")
    ap.add_argument("--init-wait", type=float, default=6.0)
    a = ap.parse_args()

    t0 = time.time()
    src_path = a.script
    if not os.path.isfile(src_path):
        print(json.dumps({"ok": False, "error": "SCRIPT_NAO_ENCONTRADO", "path": src_path}))
        return 5
    with open(src_path, "rb") as f:
        src = f.read()
    src_txt = src.decode("utf-8", "replace")
    sha_src = sha(src)
    name = a.name or ("HVPlace_" + sha_src[:8])

    # (a) estado do Studio
    st, err = mcp_call("get_studio_state", {}, wait=6, init_wait=a.init_wait)
    if err or "Edit" not in st:
        print(json.dumps({"ok": False, "error": "STUDIO_NAO_EDIT", "state": st[:200]}, ensure_ascii=False))
        return 5

    # (b)+(a) autorar o Script + HttpEnabled
    lua_author = (
        'local SSS = game:GetService("ServerScriptService")\n'
        'local old = SSS:FindFirstChild("%s")\n'
        'if old then old:Destroy() end\n'
        'local okH, errH = pcall(function() game:GetService("HttpService").HttpEnabled = true end)\n'
        'local s = Instance.new("Script")\n'
        's.Name = "%s"\n'
        's.Source = %s\n'
        's.Parent = SSS\n'
        'local b = SSS:FindFirstChild("%s")\n'
        'return string.format("auth name=%%s class=%%s len=%%d http_ok=%%s place=%%d", b.Name, b.ClassName, #b.Source, tostring(okH), game.PlaceId)\n'
    ) % (name, name, "[==[\n" + src_txt + "\n]==]", name)
    out_a, err_a = mcp_call("execute_luau", {"code": lua_author, "datamodel_type": "Edit"},
                            wait=12, init_wait=a.init_wait)
    if err_a or "auth name=" not in out_a:
        print(json.dumps({"ok": False, "error": "AUTORIA_FALHOU", "detail": out_a[:300]}, ensure_ascii=False))
        return 5

    # (d.1) Source lido de volta + sha
    lua_read = ('local s = game:GetService("ServerScriptService"):FindFirstChild("%s")\n'
                'if not s then return "SEM_SCRIPT" end\nreturn s.Source\n') % name
    out_r, err_r = mcp_call("execute_luau", {"code": lua_read, "datamodel_type": "Edit"},
                            wait=10, init_wait=a.init_wait)
    readback = out_r
    sha_read = sha(readback.rstrip("\r\n").encode("utf-8", "replace"))
    sha_src_cmp = sha(src_txt.rstrip("\r\n").encode("utf-8", "replace"))
    same = (sha_read == sha_src_cmp)

    # (c) play -> esperar efeito -> stop
    # baseline por OFFSET de bytes: a contagem por linha dava off-by-one quando um evento caia entre a
    # leitura e o play. Conta so' o que foi escrito DEPOIS deste ponto.
    base_size = 0
    try:
        base_size = os.path.getsize(LOG)
    except OSError:
        base_size = 0
    s1, e1 = mcp_call("start_stop_play", {"is_start": True}, wait=min(a.wait + 8, 30), init_wait=a.init_wait)
    deadline = time.time() + a.wait
    new_events = 0
    new_lines = []
    while time.time() < deadline:
        try:
            with open(LOG, "r", encoding="utf-8", errors="replace") as f:
                f.seek(base_size)
                tail = f.read()
            new_lines = [ln for ln in tail.splitlines() if "\tPOST\t" in ln]
            new_events = len(new_lines)
        except OSError:
            new_events = 0
        if new_events > 0:
            break
        time.sleep(1.0)
    s2, e2 = mcp_call("start_stop_play", {"is_start": False}, wait=10, init_wait=a.init_wait)
    # v1.51: o evento pode chegar DEPOIS do deadline (o script B faz GET+POST: duas idas ao listener).
    # Re-le a cauda apos o stop; sem isso a corrida produzia events=0 com o efeito existindo.
    try:
        with open(LOG, "r", encoding="utf-8", errors="replace") as f:
            f.seek(base_size)
            tail2 = f.read()
        new_lines2 = [ln for ln in tail2.splitlines() if "\tPOST\t" in ln]
        if len(new_lines2) > new_events:
            new_lines = new_lines2
            new_events = len(new_lines2)
    except OSError:
        pass

    # (d.2) console
    cons, err_c = mcp_call("get_console_output", {}, wait=10, init_wait=a.init_wait)

    # (e) limpeza opcional
    if a.clean:
        mcp_call("execute_luau",
                 {"code": ('local s = game:GetService("ServerScriptService"):FindFirstChild("%s")\n'
                           'if s then s:Destroy() end\nreturn "cleaned"\n') % name,
                  "datamodel_type": "Edit"}, wait=15, init_wait=a.init_wait)

    # classificacao
    syntax = ("Script Error" in cons or "syntax" in cons.lower() or "expected" in cons.lower()
              or (a.console_pattern and a.console_pattern in cons))
    ok = same and new_events > 0 and not syntax
    code = 0 if ok else (3 if syntax else 4)
    res = {"ok": ok, "name": name, "sha_src": sha_src[:32], "sha_readback": sha_read[:32],
           "same": same, "events": new_events, "console_head": cons[:240].replace("\n", " | "),
           "play": (s1[:60] + "/" + s2[:60]), "wall_ms": int((time.time() - t0) * 1000),
           "script": src_path, "exit": code, "error": ("" if ok else ("SYNTAX_ERROR_CONSOLE" if syntax else "EFEITO_NAO_OBSERVADO"))}
    print(json.dumps(res, ensure_ascii=False))
    return code


if __name__ == "__main__":
    sys.exit(main())