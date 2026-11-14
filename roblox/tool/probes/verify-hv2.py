#!/usr/bin/env python3
"""Verificacao ad-hoc (nao e suite): prova o comportamento alterado nesta sessao.

Cobre:
 1. mo-client.cpp compila (build-probe.bat) e o binario reproduz o hash do release.
 2. read_inline_ascii existe no fonte e e usado no job_id (o buraco que gerava "?").
 3. g_scripts e incrementado no walk (o contador que era morto).
 4. Captura de crash grava exc-<pid>-<tick> com dump_ok/dump_err (instrumentacao nova).
 5. Payload roda estavel em alvo de controle (spinw) sem gravar crash.
 6. dmchain.py: caminho de erro em pid inexistente, sem traceback.
"""
import hashlib, json, os, re, subprocess, sys, time, glob

ROOT = r"C:\Users\Administrator\work\hv-1"
HV = r"C:\hv"
FAIL = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (" -- " + detail if detail else ""))
    if not ok:
        FAIL.append(name)


def sh(cmd, timeout=600, cwd=ROOT):
    return subprocess.run(cmd, shell=True, capture_output=True, text=True,
                          timeout=timeout, cwd=cwd)


def qwords(pid, addr, n=8):
    r = sh(f'"C:/hv/hv_mem.exe" read {pid} {"0x%X" % addr} {n}', cwd=HV)
    j = json.loads(r.stdout)
    return int.from_bytes(bytes.fromhex(j["hex"]), "little") if j.get("ok") else None


def main():
    # ---- 1. build + hash
    b = sh(r'cmd.exe /c "roblox\build\build-probe.bat"')
    out = b.stdout + b.stderr
    ok_build = "BUILD-OK C:\\hv\\mo-client.dll" in out and "error C" not in out
    check("build limpo (mo-client.dll)", ok_build, f"exit={b.returncode}")

    h = hashlib.sha256(open(os.path.join(HV, "mo-client.dll"), "rb").read()).hexdigest()
    want = "a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3"  # /Brepro: build reproduzivel
    check("binario identico ao do release", h == want, h[:16])

    # ---- 2/3. presenca e uso dos patches no fonte
    src = open(os.path.join(ROOT, r"roblox\src\mo-client.cpp"), encoding="utf-8").read()
    check("read_inline_ascii definido", "static int read_inline_ascii(" in src)
    check("read_inline_ascii usado no job_id",
          re.search(r"read_inline_ascii\(jp,", src) is not None)
    check("g_scripts incrementado no walk", "if (is_exec_class(cls)) g_scripts++;" in src)
    vsrc = open(os.path.join(ROOT, r"roblox\tool\probes\victim.cpp"), encoding="utf-8").read()
    check("victim tem modo spinw-crash", "spinw-crash" in vsrc)

    # ---- 4. captura de crash exercitada
    for pidfile in glob.glob(os.path.join(HV, "crash", "exc-*")):
        try:
            os.remove(pidfile)
        except OSError:
            pass
    sh('powershell -NoProfile -Command "Get-Process victim -ErrorAction SilentlyContinue | Stop-Process -Force"', cwd=HV)
    subprocess.Popen([os.path.join(HV, "victim.exe"), "spinw-crash"], cwd=HV,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    pid = int(sh('powershell -NoProfile -Command "(Get-Process victim).Id"', cwd=HV).stdout.strip())
    inj = sh(f'"C:/hv/hv_load.exe" {pid} C:/hv/mo-client.dll "user32.dll!PeekMessageW" --stage 3', cwd=HV)
    time.sleep(6)
    recs = [p for p in glob.glob(os.path.join(HV, "crash", f"exc-{pid}-*"))]
    ok_rec = len(recs) == 1
    body = open(recs[0], encoding="utf-8").read() if ok_rec else ""
    j = {}
    try:
        j = json.loads(body.strip())
    except Exception:
        pass
    check("registro de crash gravado", ok_rec, recs[0] if ok_rec else "sem arquivo")
    check("codigo da AV", j.get("code") == "0xC0000005", str(j.get("code")))
    # nao fixar o RVA do victim (muda a cada edit do fonte): validar a consistencia do registro
    try:
        off_ok = int(j["address"], 16) == int(j["module_base"], 16) + int(j["module_offset"], 16)
    except Exception:
        off_ok = False
    check("offset consistente com base+endereco", off_ok and int(j.get("module_offset", "0x0"), 16) > 0,
          f'{j.get("module")} + {j.get("module_offset")} -> {j.get("address")}')
    check("campos dump_ok/dump_err presentes", "dump_ok" in j and "dump_err" in j,
          f"dump_ok={j.get('dump_ok')} dump_err={j.get('dump_err')}")

    # ---- 5. payload estavel em alvo de controle
    for p in glob.glob(os.path.join(HV, "crash", "exc-*")):
        try:
            os.remove(p)
        except OSError:
            pass
    subprocess.Popen([os.path.join(HV, "victim.exe"), "spinw"], cwd=HV,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    pid2 = int(sh('powershell -NoProfile -Command "(Get-Process victim).Id"', cwd=HV).stdout.strip())
    sh(f'"C:/hv/hv_load.exe" {pid2} C:/hv/mo-client.dll "user32.dll!PeekMessageW" --stage 3', cwd=HV)
    t0 = time.time()
    ticks_a = ticks_b = 0
    while time.time() - t0 < 30:
        time.sleep(1)
        txt = open(os.path.join(HV, "inject-proof.log"), encoding="utf-8", errors="replace").read()
        m = re.search(r"^ticks=(\d+)", txt, re.M)
        if m:
            if ticks_a == 0:
                ticks_a = int(m.group(1))
            ticks_b = int(m.group(1))
    alive = sh('powershell -NoProfile -Command "if (Get-Process -Id %d -ErrorAction SilentlyContinue) {\\"1\\"} else {\\"0\\"}"' % pid2, cwd=HV).stdout.strip() == "1"
    proof5 = open(os.path.join(HV, "inject-proof.log"), encoding="utf-8", errors="replace").read()
    check("alvo de controle vivo apos 30 s", alive)
    # o desarme automatico (>= 4 s) congela os ticks de propósito: o alvo e' prova completa + desarme
    check("ticks rodaram", ticks_a > 0, f"{ticks_a} -> {ticks_b}")
    check("payload se desarmou", "abs-jmp-desarmado" in proof5)
    check("sem crash no alvo de controle", not glob.glob(os.path.join(HV, "crash", f"exc-{pid2}-*")))
    sh('powershell -NoProfile -Command "Get-Process victim -ErrorAction SilentlyContinue | Stop-Process -Force"', cwd=HV)

    # ---- 6. dmchain.py: erro limpo em pid inexistente
    r = sh(f'"C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe" C:/hv/dmchain.py 999999 0x7FF6A8AE0000', cwd=HV)
    check("dmchain.py sem traceback em pid morto", "Traceback" not in (r.stdout + r.stderr))

    # ---- 7. hv2ctl fala o canal user-mode (driver-free) e le o DataModel
    b2 = sh(r'cmd.exe /c "roblox\build\build-hv2ctl.bat"')
    check("build hv2ctl", "BUILD-OK C:\\hv\\hv2ctl.exe" in (b2.stdout + b2.stderr))
    r2 = sh(r'"C:/hv/hv2ctl.exe" probe', cwd=HV)
    try:
        j2 = json.loads(r2.stdout.strip().splitlines()[-1])
    except Exception:
        j2 = {}
    if "nao encontrado" in str(j2.get("error", "")):
        print("SKIP hv2ctl probe -- nenhum RobloxPlayerBeta.exe vivo (precisa do dono entrar no jogo)")
    else:
        check("hv2ctl probe ok (canal UM)", j2.get("ok") is True, str(j2.get("error", ""))[:80])
        check("hv2ctl le place_id", isinstance(j2.get("place_id"), int) and j2.get("place_id", 0) > 0,
              str(j2.get("place_id")))

    # ---- 8. desarme automatico: o entry volta ao prologo original sem reinjecao
    subprocess.Popen([os.path.join(HV, "victim.exe"), "spinw"], cwd=HV,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    pid3 = int(sh('powershell -NoProfile -Command "(Get-Process victim).Id"', cwd=HV).stdout.strip())
    sh(f'"C:/hv/hv_load.exe" {pid3} C:/hv/mo-client.dll "user32.dll!PeekMessageW" --stage 3', cwd=HV)
    armed = sh(f'"C:/hv/hv_mem.exe" peek {pid3} "user32.dll!PeekMessageW"', cwd=HV).stdout
    check("entry armado logo apos injetar", "FF25000000" in armed.upper(), armed.strip()[:60])
    time.sleep(6)
    disarmed = sh(f'"C:/hv/hv_mem.exe" peek {pid3} "user32.dll!PeekMessageW"', cwd=HV).stdout
    proof3 = open(os.path.join(HV, "inject-proof.log"), encoding="utf-8", errors="replace").read()
    check("entry devolvido ao original (desarme)",
          "48895C240848896C2410488974241857" in disarmed.upper(), disarmed.strip()[:60])
    check("proof registra abs-jmp-desarmado", "abs-jmp-desarmado" in proof3)
    alive3 = sh('powershell -NoProfile -Command "if (Get-Process -Id %d -ErrorAction SilentlyContinue) {\"1\"} else {\"0\"}"' % pid3, cwd=HV).stdout.strip()
    check("alvo vivo depois do desarme", alive3 == "1")
    sh('powershell -NoProfile -Command "Get-Process victim -ErrorAction SilentlyContinue | Stop-Process -Force"', cwd=HV)

    # ---- 9. dump por fora: hv_watch --dump escreve MDMP valido (in-process da 0 byte)
    # Ordem importa: o depurador tem de estar anexado ANTES do crash (victim crasha 2,5 s apos nascer),
    # senao DebugActiveProcess chega tarde e nao ha dump (medido: falhava 1x a cada 2 sessoes).
    import glob as _g
    sh('powershell -NoProfile -Command "Get-Process victim -ErrorAction SilentlyContinue | Stop-Process -Force"', cwd=HV)
    for p in _g.glob(os.path.join(HV, "crash", "dm-*.dmp")):
        os.remove(p)
    ev_path = os.path.join(HV, "crash", "events.jsonl")
    dumps_before = 0
    if os.path.exists(ev_path):
        dumps_before = sum(1 for l in open(ev_path, encoding="utf-8") if '"event":"dump"' in l)
    subprocess.Popen([os.path.join(HV, "victim.exe"), "spinw-crash", "9000"], cwd=HV,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.5)
    pid4 = int(sh('powershell -NoProfile -Command "(Get-Process victim).Id"', cwd=HV).stdout.strip())
    w = subprocess.Popen([os.path.join(HV, "hv_watch.exe"), str(pid4), "--stall-sec", "0",
                          "--dump", "--max-sec", "20"], cwd=HV, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    time.sleep(1.0)
    sh(f'"C:/hv/hv_load.exe" {pid4} C:/hv/mo-client.dll "user32.dll!PeekMessageW" --stage 3', cwd=HV)
    wout, _ = w.communicate(timeout=40)
    dmps = _g.glob(os.path.join(HV, "crash", "dm-*.dmp"))
    size = os.path.getsize(dmps[0]) if dmps else 0
    magic = open(dmps[0], "rb").read(4) if dmps else b""
    check("hv_watch --dump gera MDMP", magic == b"MDMP" and size > 4096, f"{size} bytes")
    dumps_after = sum(1 for l in open(ev_path, encoding="utf-8") if '"event":"dump"' in l)
    check("evento de dump novo registrado", dumps_after == dumps_before + 1, f"{dumps_before} -> {dumps_after}")
    sh('powershell -NoProfile -Command "Get-Process victim -ErrorAction SilentlyContinue | Stop-Process -Force"', cwd=HV)

    print("\nRESULTADO:", "OK" if not FAIL else "FALHAS: " + ", ".join(FAIL))
    return 0 if not FAIL else 1


if __name__ == "__main__":
    sys.exit(main())