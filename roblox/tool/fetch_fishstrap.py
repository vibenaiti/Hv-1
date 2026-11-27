#!/usr/bin/env python3
# fetch_fishstrap.py — baixa o instalador do Fishstrap apesar da rota instavel.
# Roda o curl por subprocess com lista de argumentos (sem aspas de shell) e alterna entre o URL direto do
# release e o endpoint da API (que redireciona para release-assets.githubusercontent.com).
#
# Uso: python fetch_fishstrap.py [--tag latest] [--out C:/hv/fishstrap-installer.exe] [--tentativas 20]
import argparse, hashlib, json, os, subprocess, sys, time, urllib.request

def curl(args, timeout=260):
    return subprocess.run(["curl.exe"] + args, capture_output=True, text=True, timeout=timeout)

def api_release(tag):
    url = f"https://api.github.com/repos/fishstrap/fishstrap/releases/{tag}"
    req = urllib.request.Request(url, headers={"accept": "application/vnd.github+json",
                                               "User-Agent": "HV-1-fetch"})
    with urllib.request.urlopen(req, timeout=20) as r:
        return json.loads(r.read().decode("utf-8", "replace"))

def baixar(url, out, header=None):
    args = ["-sSL", "-m", "240", "--connect-timeout", "8", "--retry", "2", "--retry-all-errors",
            "-A", "HV-1-fetch", "-o", out]
    if header:
        args += ["-H", header]
    args.append(url)
    r = curl(args)
    sz = os.path.getsize(out) if os.path.exists(out) else 0
    msg = (r.stderr or "").strip().splitlines()
    return sz, (msg[-1] if msg else "")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", default="latest")
    ap.add_argument("--out", default="C:/hv/fishstrap-installer.exe")
    ap.add_argument("--tentativas", type=int, default=20)
    a = ap.parse_args()
    os.makedirs(os.path.dirname(a.out), exist_ok=True)

    direct, asset_id, tamanho_esperado = None, None, None
    for t in range(1, 6):
        try:
            rel = api_release(a.tag)
            for ass in rel.get("assets", []):
                if ass.get("name", "").lower() == "fishstrap.exe":
                    direct = ass.get("browser_download_url")
                    asset_id = ass.get("id")
                    tamanho_esperado = ass.get("size")
                    break
            if direct:
                print(f"API ok: tag={rel.get('tag_name')} asset_id={asset_id} size={tamanho_esperado}")
                break
        except Exception as e:
            print(f"tentativa {t} da API falhou: {type(e).__name__}: {str(e)[:90]}")
            time.sleep(4)
    if not direct:
        print("FETCH_FAIL: API do GitHub nao respondeu (a rota oscila); ver docs/ENV_NETWORK.md")
        return 1

    for i in range(1, a.tentativas + 1):
        if os.path.exists(a.out):
            os.remove(a.out)
        if i % 2 == 1 or not asset_id:
            sz, err = baixar(direct, a.out)
        else:
            sz, err = baixar(f"https://api.github.com/repos/fishstrap/fishstrap/releases/assets/{asset_id}",
                             a.out, header="accept: application/octet-stream")
        print(f"ATTEMPT {i}: bytes={sz} {time.strftime('%H:%M:%S')} {err[:80]}")
        if sz > 10000000:
            h = hashlib.sha256(open(a.out, "rb").read()).hexdigest()
            print(f"FETCH_OK: {a.out} ({sz} bytes)")
            print(f"  sha256={h}")
            if tamanho_esperado:
                print(f"  confere_tamanho_da_API={sz == tamanho_esperado} (API={tamanho_esperado})")
            return 0
        time.sleep(3)
    print("FETCH_FAIL: tentativas esgotadas (rota para github/assets caindo)")
    print("  alternativa offline: usar o instalador em $USERPROFILE/Downloads/Fishstrap.exe (medido: 3.1.2)")
    return 1

if __name__ == "__main__":
    sys.exit(main())
