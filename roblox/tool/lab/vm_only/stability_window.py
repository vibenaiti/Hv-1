#!/usr/bin/env python
"""stability_window.py (v1.68 PARTE 1.2) — N corridas in-client + janela de 5 min, sem painel.

Uso: python stability_window.py [N=5] [WINDOW_S=300] [pid]
Cada corrida: escreve script de prova em C:/hv/vm_in.lua, roda hv_load (--stage 3 --prot-after),
le C:/hv/vm-proof.log (pid/load_ret/pcall_ret/prints/protect) e confere o cliente vivo.
Ao fim: aguarda WINDOW_S e re-checa liveness + entry + dumps. Saida: C:/hv/hv2out/v168_window.log
"""
import json, os, subprocess, sys, time, datetime

N = int(sys.argv[1]) if len(sys.argv) > 1 else 5
WINDOW = int(sys.argv[2]) if len(sys.argv) > 2 else 300
PID_ARG = int(sys.argv[3]) if len(sys.argv) > 3 else 0

def sh(c):
    return subprocess.run(c, shell=True, capture_output=True, text=True)

def client_pid():
    r = sh('tasklist /fi "imagename eq RobloxPlayerBeta.exe" /fo csv /nh')
    for line in r.stdout.splitlines():
        parts = line.split('","')
        if len(parts) > 1 and parts[1].strip().isdigit():
            return int(parts[1].strip())
    return 0

def alive(pid):
    r = sh('tasklist /fi "pid eq %d" /fo csv /nh' % pid)
    return str(pid) in r.stdout

def proof():
    try:
        return open('C:/hv/vm-proof.log', encoding='utf-8', errors='replace').read()
    except Exception:
        return ''

def g(ptxt, k):
    for line in ptxt.splitlines():
        if line.startswith(k):
            return line.split('=', 1)[1].strip()
    return None

def dump_count():
    d = 'C:/hv/crash'
    try:
        return sum(1 for f in os.listdir(d) if f.startswith('exc-'))
    except Exception:
        return -1

pid = PID_ARG or client_pid()
print('pid=%d N=%d window=%ds' % (pid, N, WINDOW), flush=True)
if not pid:
    print('SEM CLIENTE'); sys.exit(2)

script = """-- v1.68 estabilidade: script de prova da VM in-client
print('HV1-V168-WIN begin')
local s = 0
for i = 1, 1000 do s = s + i end
print('sum=' .. tostring(s))
return 7
"""
os.makedirs('C:/hv/hv2out', exist_ok=True)
open('C:/hv/vm_stage.txt', 'w').write('6')
open('C:/hv/vm_in.lua', 'w', encoding='utf-8').write(script)

runs = []
dumps0 = dump_count()
for i in range(1, N + 1):
    t0 = time.time()
    r = sh('C:/hv/hv_load.exe %d C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3 --prot-after' % pid)
    time.sleep(5.4)
    ptxt = proof()
    rec = {'run': i, 'rc': r.returncode, 'pid_proof': g(ptxt, 'pid'), 'load_ret': g(ptxt, 'load_ret'),
           'pcall_ret': g(ptxt, 'pcall_ret'), 'lua_num': g(ptxt, 'lua_num'), 'prints': g(ptxt, 'prints'),
           'prot_line': next((l for l in ptxt.splitlines() if l.startswith('protect pos-load')), None),
           'alive': alive(pid), 'secs': round(time.time() - t0, 1)}
    runs.append(rec)
    print(json.dumps(rec, ensure_ascii=False), flush=True)
    if rec['rc'] != 0 or rec['pid_proof'] != str(pid) or not rec['alive']:
        print('ABORTA: falha de corrida', i, flush=True)
        break

print('janela de %ds...' % WINDOW, flush=True)
t0 = time.time()
while time.time() - t0 < WINDOW:
    time.sleep(30)
    if not alive(pid):
        print('CLIENTE MORTO NA JANELA t=%.0fs' % (time.time() - t0), flush=True)
        break

entry = sh('C:/hv/hv_mem.exe peek %d "user32.dll!PeekMessageW"' % pid).stdout.strip()
final = {'runs': runs, 'n_ok': sum(1 for x in runs if x['rc'] == 0 and x['pcall_ret'] == '0' and x['lua_num'] == '7'),
         'janela_s': WINDOW, 'alive_final': alive(pid), 'dumps_antes': dumps0, 'dumps_depois': dump_count(),
         'entry_final': entry, 'when': datetime.datetime.now().isoformat()}
print(json.dumps(final, ensure_ascii=False), flush=True)
open('C:/hv/hv2out/v168_window.log', 'w', encoding='utf-8').write(json.dumps(final, ensure_ascii=False, indent=1))
print('WROTE C:/hv/hv2out/v168_window.log', flush=True)
