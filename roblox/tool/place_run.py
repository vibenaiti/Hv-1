#!/usr/bin/env python3
"""place_run.py — `hv2ctl place-run`: entrega pelo LUGAR (servidor) OU na VM DO CLIENTE (LocalScript replicado).

Ciclo COMPLETO pelo Studio MCP (StudioMCP.exe, stdio JSON-RPC; 39 tools medidas por tools/list):
  a) get_studio_state (exige Edit) -> autorar o script com o FONTE do arquivo
       --server (default): Script em ServerScriptService   (roda no SERVIDOR do lugar)
       --client          : LocalScript em StarterPlayer.StarterPlayerScripts
                           (roda na VM DO CLIENTE quando o jogador spawna — entrega por REPLICACAO)
  b) ligar HttpService.HttpEnabled NA SESSAO (sem save_place)
  c) start_stop_play is_start=true -> esperar o efeito (poll do listener) -> is_start=false
  d) coletar: eventos do listener (nonce + is_client + user_id), console (get_console_output), Source de volta
  e) provar sha_src == sha_readback, apagar o script com --clean, e devolver JSON de UMA linha

PROVA DE ORIGEM: o payload carrega `is_client = RunService:IsClient()` e `user_id = Players.LocalPlayer.UserId`.
  --client exige is_client=true E user_id != 0 ; --server exige is_client=false
  (o Script de servidor e' o CONTROLE NEGATIVO: nunca pode trazer user_id do jogador).

Uso:
  place_run.py <script.lua> [--client|--server] [--name NOME] [--wait 20] [--clean] [--console-pattern P]
Saida: 1 linha JSON + exit 0 ok / 3 premissa (sintaxe) / 4 efeito ou origem nao provados
       (CLIENT_SCRIPT_NAO_RODOU | ORIGEM_NAO_PROVADA | EFEITO_NAO_OBSERVADO) / 5 instrumento.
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


def sha(b):
    return hashlib.sha256(b).hexdigest()


def mcp_call(tool, args, wait=25.0, init_wait=6.0):
    """uma chamada tools/call ao StudioMCP; devolve (texto, isError)."""
    p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                              "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                                         "clientInfo": {"name": "hv2ctl-place-run", "version": "1.1"}}}) + "\n")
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
    ap.add_argument("--console-grep", default="",
                    help="regex: devolve em console_hits as linhas do console que casam (limite 900 chars)")
    ap.add_argument("--out", default="C:/hv")
    ap.add_argument("--init-wait", type=float, default=6.0)
    ap.add_argument("--client", action="store_true",
                    help="LocalScript em StarterPlayer.StarterPlayerScripts (VM do CLIENTE, via replicacao)")
    ap.add_argument("--also-server", default="",
                    help="caminho de um SEGUNDO script para autorar em ServerScriptService (ex.: o relay)")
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
    prefix = "HVClient_" if a.client else "HVPlace_"
    name = a.name or (prefix + sha_src[:8])

    if a.client:
        get_parent = ('local SP = game:GetService("StarterPlayer")\n'
                      'local parent = SP and SP:FindFirstChild("StarterPlayerScripts")\n')
        cls = "LocalScript"
    else:
        get_parent = 'local parent = game:GetService("ServerScriptService")\n'
        cls = "Script"

    st, err = mcp_call("get_studio_state", {}, wait=6, init_wait=a.init_wait)
    if err or "Edit" not in st:
        print(json.dumps({"ok": False, "error": "STUDIO_NAO_EDIT", "state": st[:200]}, ensure_ascii=False))
        return 5

    lua_author = (
        get_parent +
        'if not parent then return "SEM_PARENT" end\n'
        'local old = parent:FindFirstChild("%s")\n'
        'if old then old:Destroy() end\n'
        'local okH = pcall(function() game:GetService("HttpService").HttpEnabled = true end)\n'
        'local s = Instance.new("%s")\n'
        's.Name = "%s"\n'
        's.Source = %s\n'
        's.Parent = parent\n'
        'local b = parent:FindFirstChild("%s")\n'
        'if not b then return "AUTORIA_SEM_INSTANCIA" end\n'
        'return string.format("auth name=%%s class=%%s len=%%d http_ok=%%s place=%%d parent=%%s", '
        'b.Name, b.ClassName, #b.Source, tostring(okH), game.PlaceId, parent.Name)\n'
    ) % (name, cls, name, "[==[\n" + src_txt + "\n]==]", name)
    out_a, err_a = mcp_call("execute_luau", {"code": lua_author, "datamodel_type": "Edit"},
                            wait=12, init_wait=a.init_wait)
    if err_a or "auth name=" not in out_a:
        print(json.dumps({"ok": False, "error": "AUTORIA_FALHOU", "detail": out_a[:300]}, ensure_ascii=False))
        return 5
    parent_name = out_a.split("parent=")[-1].strip()[:40] if "parent=" in out_a else "?"

    # v1.53: segundo script (o RELAY de servidor) — autorado em ServerScriptService no mesmo ciclo
    if a.also_server:
        try:
            sxt = open(a.also_server, "r", encoding="utf-8", errors="replace").read()
        except OSError:
            sxt = ""
        if sxt:
            nm2 = "HVRelay_" + sha(sxt.encode("utf-8", "replace"))[:8]
            lua2 = ('local parent = game:GetService("ServerScriptService")\n'
                    'local old = parent:FindFirstChild("%s")\n'
                    'if old then old:Destroy() end\n'
                    'local s = Instance.new("Script")\n'
                    's.Name = "%s"\n'
                    's.Source = %s\n'
                    's.Parent = parent\n'
                    'return "relay_ok name=" .. s.Name\n') % (nm2, nm2, "[==[\n" + sxt + "\n]==]")
            o2, e2r = mcp_call("execute_luau", {"code": lua2, "datamodel_type": "Edit"},
                               wait=12, init_wait=a.init_wait)
            print(json.dumps({"relay": nm2, "ok": ("relay_ok" in o2), "detail": o2[:120]}, ensure_ascii=False))

    lua_read = (get_parent +
                'local s = parent and parent:FindFirstChild("%s")\n'
                'if not s then return "SEM_SCRIPT" end\nreturn s.Source\n') % name
    out_r, err_r = mcp_call("execute_luau", {"code": lua_read, "datamodel_type": "Edit"},
                            wait=10, init_wait=a.init_wait)
    readback = out_r
    # v1.55: a propriedade Source NORMALIZA CRLF -> LF. Comparar bytes crus reprovava um script correto
    # (medido: bundle do projeto com CRLF, len_src=57199, readback=56462, diff=737 = numero de CRLF, e o
    # conteudo identico a partir do primeiro \r). Compara-se o conteudo normalizado e o numero e' publicado.
    def _lf(x):
        return x.replace("\r\n", "\n").replace("\r", "\n")

    src_cmp = _lf(src_txt).rstrip("\n")
    read_cmp = _lf(readback).rstrip("\n")
    sha_read = sha(read_cmp.encode("utf-8", "replace"))
    sha_src_cmp = sha(src_cmp.encode("utf-8", "replace"))
    same = (sha_read == sha_src_cmp)
    n_crlf_src = src_txt.count("\r\n")

    base_size = 0
    try:
        base_size = os.path.getsize(LOG)
    except OSError:
        base_size = 0
    s1, _ = mcp_call("start_stop_play", {"is_start": True}, wait=min(a.wait + 8, 30), init_wait=a.init_wait)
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
    s2, _ = mcp_call("start_stop_play", {"is_start": False}, wait=10, init_wait=a.init_wait)
    try:
        with open(LOG, "r", encoding="utf-8", errors="replace") as f:
            f.seek(base_size)
            tail2 = f.read()
        new_lines2 = [ln for ln in tail2.splitlines() if "\tPOST\t" in ln]
        if len(new_lines2) > new_events:
            new_lines, new_events = new_lines2, len(new_lines2)
    except OSError:
        pass

    evd = None
    is_client = None
    user_id = None
    nonce = ""
    if new_lines:
        try:
            evd = json.loads(new_lines[-1].split("\t")[-1])
            is_client = evd.get("is_client")
            user_id = evd.get("user_id")
            nonce = evd.get("nonce", "")
        except Exception:
            pass

    cons, _ = mcp_call("get_console_output", {}, wait=10, init_wait=a.init_wait)

    if a.clean:
        mcp_call("execute_luau",
                 {"code": (get_parent +
                           'local s = parent and parent:FindFirstChild("%s")\n'
                           'if s then s:Destroy() end\nreturn "cleaned"\n') % name,
                  "datamodel_type": "Edit"}, wait=10, init_wait=a.init_wait)

    # v1.53: o console do Studio e' CUMULATIVO (erros de rodadas anteriores ficam la'). Casar o erro com o NOME
    # deste script, senao um erro antigo derrubava um run limpo (medido: server control saiu exit 3 sem erro).
    syntax = ((name + ":") in cons and ("Expected" in cons or "expected" in cons)) \
        or ("Script Error" in cons and (name in cons)) \
        or (a.console_pattern and a.console_pattern in cons)
    origem_ok = True
    if new_events > 0:
        if a.client:
            origem_ok = (is_client is True) and isinstance(user_id, int) and user_id != 0
        else:
            origem_ok = (is_client is False)
    ok = same and new_events > 0 and not syntax and origem_ok
    if ok:
        code, errname = 0, ""
    elif syntax:
        code, errname = 3, "SYNTAX_ERROR_CONSOLE"
    elif new_events == 0 and a.client:
        code, errname = 4, "CLIENT_SCRIPT_NAO_RODOU"
    elif not origem_ok:
        code, errname = 4, "ORIGEM_NAO_PROVADA"
    else:
        code, errname = 4, "EFEITO_NAO_OBSERVADO"

    hits = ""
    if a.console_grep:
        import re as _re
        try:
            hits = " | ".join(ln for ln in cons.splitlines() if _re.search(a.console_grep, ln))[:900]
        except Exception:
            hits = ""

    res = {"ok": ok, "modo": ("client" if a.client else "server"), "name": name,
           "parent": parent_name, "sha_src": sha_src[:32], "sha_src_lf": sha_src_cmp[:32],
           "sha_readback": sha_read[:32], "same": same,
           "same_regra": "conteudo normalizado LF (Source normaliza CRLF->LF)",
           "len_src": len(src_cmp), "len_readback": len(read_cmp), "crlf_no_fonte": n_crlf_src,
           "events": new_events, "is_client": is_client, "user_id": user_id, "nonce": nonce,
           "origem_ok": origem_ok, "payload": evd, "console_head": cons[:200].replace("\n", " | "),
           "console_hits": hits, "play": (s1[:50] + "/" + s2[:50]), "wall_ms": int((time.time() - t0) * 1000),
           "script": src_path, "exit": code, "error": errname}
    print(json.dumps(res, ensure_ascii=False))
    return code


if __name__ == "__main__":
    sys.exit(main())