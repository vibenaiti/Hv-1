#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""kill_client.py — mata o cliente do jogador + satelites do PLAYER e ESPERA a extincao real.

Contexto medido (dono, 25/11): o processo "Roblox Game Client" (= Description do RobloxPlayerBeta.exe,
path Fishstrap) fica rodando 20-30 s depois de morrer/matado, ate o crash handler fechar; so' DEPOIS
permite abrir outra instancia (senao o Fishstrap gera warning Yes/No) e enquanto ele existe qualquer
checagem de "cliente vivo" da' FALSO POSITIVO.

Este script:
  1. enumera: RobloxPlayerBeta.exe (qualquer) + RobloxCrashHandler.exe SOMENTE com path *Fishstrap*
     (o CrashHandler do Studio mora em C:\\Program Files\\Roblox\\... e NUNCA e' tocado);
  2. taskkill /F em cada um;
  3. espera a extincao REAL de cada pid (OpenProcess+WaitForSingleObject, como wait_death2) ate --timeout;
  4. veredito exit 0 (tudo extinto) / 1 (sobrou algo) + tempos por pid.

Uso: python kill_client.py [--timeout 60]
"""
import argparse, ctypes, json, subprocess, sys, time

k32 = ctypes.windll.kernel32
SYNCHRONIZE = 0x00100000
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


def enum():
    ps = ("[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
          "Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'RobloxPlayerBeta.exe' -or "
          "($_.Name -eq 'RobloxCrashHandler.exe' -and $_.ExecutablePath -like '*Fishstrap*') } | "
          "Select-Object ProcessId,Name,ParentProcessId,ExecutablePath | ConvertTo-Json -Compress -Depth 2")
    r = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, text=True,
                       encoding='utf-8', errors='replace', timeout=60)
    try:
        d = json.loads(r.stdout)
    except Exception:
        return []
    if isinstance(d, dict):
        d = [d]
    return d or []


def wait_pid(pid, timeout):
    h = k32.OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not h:
        return 0.0, True  # ja' morto / inacessivel = tratado como extinto
    t0 = time.time()
    r = k32.WaitForSingleObject(h, int(timeout * 1000))
    dt = time.time() - t0
    k32.CloseHandle(h)
    return dt, (r == 0x0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--timeout', type=int, default=60)
    a = ap.parse_args()

    alvos = enum()
    if not alvos:
        print('KILL_CLIENT: nada a matar (0 player, 0 crash-handler do player)')
        return 0
    print('KILL_CLIENT alvos=%d:' % len(alvos))
    for p in alvos:
        print('  %s pid=%s ppid=%s %s' % (p['Name'], p['ProcessId'], p.get('ParentProcessId'), p.get('ExecutablePath')))

    t0 = time.time()
    for p in alvos:
        pid = int(p['ProcessId'])
        subprocess.run(['taskkill', '/F', '/PID', str(pid)], capture_output=True, text=True)

    ok_all = True
    for p in alvos:
        pid = int(p['ProcessId'])
        dt, ok = wait_pid(pid, a.timeout)
        print('  pid=%d extinto=%s em %.1fs' % (pid, ok, dt))
        ok_all = ok_all and ok

    total = time.time() - t0
    print('KILL_CLIENT fim: tudo_extinto=%s wall=%.1fs' % (ok_all, total))
    return 0 if ok_all else 1


if __name__ == '__main__':
    sys.exit(main())
