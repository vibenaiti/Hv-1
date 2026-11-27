#!/usr/bin/env python3
"""recover_client.py - Verifica (e, SO' com --launch, relanca) o cliente Roblox via Fishstrap.

DIRETIVA DE RECUPERACAO (HV-2). Mecanismo = LANCAR (nao escreve no processo do cliente).

OPT-IN DE LANCAMENTO (o ponto principal): lancar exige o flag explicito --launch.
SEM --launch o script NUNCA lanca: apenas detecta e, se nada foi pedido, sai com
exit 3, sem efeito nenhum no host:

    RECOVER_NOOP: sem --launch nada foi lancado (clientes vivos=<n>)

GUARDA DE 1 INSTANCIA: na MESMA CONTA, subir um segundo cliente DERRUBA o primeiro.
Ela so' interessa quando se VAI lancar, entao roda apenas com --launch: o script
CONTA os RobloxPlayerBeta.exe vivos por NOME e, se houver >= 1, RECUSA com exit 2:

    RECOVER_REFUSED: ja' existe cliente vivo (pid=<n> place_id=<n>) - subir outro derruba o primeiro

O unico jeito de autorizar mesmo assim e' o flag explicito --force (imprime AVISO).
--verify-only NUNCA lanca nem e' bloqueado pela guarda.

Handler de protocolo registrado:
  HKCU\\Software\\Classes\\roblox-player\\shell\\open\\command
     = "<Fishstrap.exe>" -player "%1"
logo invocamos exatamente isso:  Fishstrap.exe -player "<roblox-player:... URI>"

URI construida (formato real que o Fishstrap entrega ao RobloxPlayerBeta):
  roblox-player:1+launchmode:play+launchtime:<ms>+placelauncherurl:<url-escaped>
    placelauncherurl = https://www.roblox.com/Game/PlaceLauncher.ashx?request=<REQ>&placeId=<P>[&gameId=<G>]
      REQ = RequestGameJob (com --game-id)  |  RequestPlay / RequestGame (com --no-job)

VERIFICACAO (por NOME): acha RobloxPlayerBeta.exe via `tasklist` (a linha
"INFO: No tasks are running..." NAO e' pid), roda `<python> <aob_live.py> <pid> dm`
e exige place_id != 0 dentro do timeout.

Saida (uma linha final):
  RECOVER_OK place_id=<n> pid=<n>                          -> exit 0
  RECOVER_FAIL <motivo>                                    -> exit 1
  RECOVER_REFUSED: ja' existe cliente vivo (...) ...       -> exit 2 (so' com --launch)
  RECOVER_NOOP: sem --launch nada foi lancado (...)        -> exit 3 (sem --launch)

Exemplos:
  python recover_client.py                                                 # detecta, NAO lanca (exit 3)
  python recover_client.py --launch --place-id 137629355240872 --game-id 239c9034-0904-48a7-a707-b3c6da4db41c
  python recover_client.py --launch --place-id 137629355240872 --no-job   # RequestPlay, sem job id
  python recover_client.py --verify-only --timeout 10 --interval 5        # so' detecta, nao lanca
"""
import argparse
import csv
import io
import json
import os
import subprocess
import sys
import time
import urllib.parse

DEF_PLACE = "137629355240872"
DEF_PY = r"C:\Program Files\Blender Foundation\Blender 5.3\5.3\python\bin\python.exe"
_HERE = os.path.dirname(os.path.abspath(__file__))
DEF_PROBE = os.path.join(_HERE, "probes", "aob_live.py")
DEF_FISHSTRAP = os.path.join(os.environ.get("LOCALAPPDATA", r"C:\Users\Administrator\AppData\Local"),
                             "Fishstrap", "Fishstrap.exe")
CLIENT_IMAGE = "RobloxPlayerBeta.exe"


def build_uri(place_id, game_id, request):
    plu = "https://www.roblox.com/Game/PlaceLauncher.ashx?request=%s&placeId=%s" % (request, place_id)
    if game_id:
        plu += "&gameId=" + game_id
    return "roblox-player:1+launchmode:play+launchtime:%d+placelauncherurl:%s" % (
        int(time.time() * 1000), urllib.parse.quote(plu, safe=""))


def pids_by_name(name=CLIENT_IMAGE):
    """pids por NOME via tasklist (CSV). Sem cliente, o tasklist imprime
    'INFO: No tasks are running...' - a linha tem 1 campo, entao nao vira pid."""
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq %s" % name, "/FO", "CSV", "/NH"],
                         capture_output=True, text=True).stdout
    pids = []
    for row in csv.reader(io.StringIO(out)):
        if len(row) >= 2 and row[1].strip().isdigit():
            pids.append(int(row[1]))
    return sorted(pids)


def probe_dm(py, probe, pid, timeout=25):
    r = subprocess.run([py, probe, str(pid), "dm"], capture_output=True, text=True, timeout=timeout)
    try:
        j = json.loads(r.stdout.strip().splitlines()[-1])
    except Exception:
        return {"ok": False, "place_id": None}
    return j


def guard_live_client(a, live):
    """Guarda de 1 instancia. Retorna None se pode lancar, ou o exit code se recusou."""
    if not live:
        return None
    if a.force:
        print("[recover] AVISO: --force: %d cliente(s) vivo(s) %s; lancando mesmo assim "
              "(RISCO: derruba o primeiro)" % (len(live), live))
        return None
    pid = live[0]
    place = 0
    try:
        j = probe_dm(a.py, a.probe, pid, timeout=15)
        if j.get("ok") and j.get("place_id"):
            place = int(j["place_id"])
    except Exception:
        pass
    print("RECOVER_REFUSED: ja' existe cliente vivo (pid=%d place_id=%d) - subir outro derruba o primeiro"
          % (pid, place))
    return 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--place-id", default=DEF_PLACE)
    ap.add_argument("--game-id", default=None, help="job/gameId -> request=RequestGameJob")
    ap.add_argument("--no-job", action="store_true", help="sem gameId -> request=RequestPlay")
    ap.add_argument("--request", default="RequestPlay", help="request= quando --no-job (RequestPlay/RequestGame)")
    ap.add_argument("--timeout", type=float, default=120.0, help="segundos de janela de verificacao")
    ap.add_argument("--interval", type=float, default=5.0)
    ap.add_argument("--py", default=DEF_PY)
    ap.add_argument("--probe", default=DEF_PROBE)
    ap.add_argument("--verify-only", action="store_true",
                    help="nao lanca; so roda a verificacao no cliente ja vivo (nunca bloqueado pela guarda)")
    ap.add_argument("--launch", action="store_true",
                    help="OPT-IN: sem este flag o script NUNCA lanca (so' detecta e sai com exit 3)")
    ap.add_argument("--force", action="store_true",
                    help="autoriza lancar MESMO com cliente vivo (AVISO: derruba o primeiro na mesma conta)")
    ap.add_argument("--fishstrap", default=DEF_FISHSTRAP)
    a = ap.parse_args()

    game_id = None if a.no_job else a.game_id
    request = a.request if a.no_job else "RequestGameJob"
    uri = build_uri(a.place_id, game_id, request)

    live = pids_by_name()

    # OPT-IN DE LANCAMENTO: sem --launch o script NUNCA lanca. So' detecta e sai
    # com exit 3, sem nenhum efeito no host (nem guarda, nem fishstrap).
    if not a.verify_only and not a.launch:
        print("RECOVER_NOOP: sem --launch nada foi lancado (clientes vivos=%d)" % len(live))
        for pid in live:
            print("[recover] cliente vivo pid=%d (nada feito)" % pid)
        return 3

    # GUARDA DE 1 INSTANCIA: roda so' quando se VAI lancar (--launch). --verify-only nao lanca.
    if a.launch and not a.verify_only:
        rc = guard_live_client(a, live)
        if rc is not None:
            return rc

    if not os.path.exists(a.fishstrap):
        print("RECOVER_FAIL fishstrap_nao_encontrado %s" % a.fishstrap); return 1

    base = set(live)
    print("[recover] fishstrap=%s" % a.fishstrap)
    print("[recover] uri=%s" % uri)
    print("[recover] pids_antes=%s" % sorted(base))

    # LANCA: exatamente o que o protocol handler faz
    if a.verify_only:
        print("[recover] --verify-only: pulando lancamento")
    else:
        rc = subprocess.run([a.fishstrap, "-player", uri]).returncode
        print("[recover] launch rc=%d t=%s" % (rc, time.strftime("%H:%M:%S")))
        if rc != 0:
            print("RECOVER_FAIL launch_rc_%d" % rc); return 1

    t0 = time.time()
    n_iter = int(a.timeout / a.interval)
    considered = set()
    for i in range(1, n_iter + 1):
        time.sleep(a.interval)
        cur = set(pids_by_name())
        new = sorted(cur - base)
        considered |= cur
        hit = None
        for pid in (new or sorted(cur)):
            try:
                j = probe_dm(a.py, a.probe, pid)
            except Exception:
                continue
            if j.get("ok") and j.get("place_id"):
                hit = (pid, j["place_id"])
                break
        print("[recover] iter %d/%d t=%.0fs pids=%s new=%s -> %s"
              % (i, n_iter, time.time() - t0, sorted(cur), new, hit or "place_id 0/None"))
        if hit:
            print("RECOVER_OK place_id=%d pid=%d (t=%.0fs, iters=%d, pids_considerados=%d)"
                  % (hit[1], hit[0], time.time() - t0, i, len(considered)))
            return 0
    print("RECOVER_FAIL sem_place_id_no_timeout (%.0fs, iters=%d, pids_considerados=%d)"
          % (a.timeout, n_iter, len(considered)))
    return 1


if __name__ == "__main__":
    sys.exit(main())
