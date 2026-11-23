#!/usr/bin/env python
"""sweep_corpus.py — varre o corpus de scripts externos pela VM Luau nocrt DENTRO do cliente.

Uso: python sweep_corpus.py [--pid N] [--dll C:/hv/vm-only.dll] [--sleep 5.4] [--out arquivo.json]

Por script: escreve vm_stage.txt=6, copia p/ C:/hv/vm_in.lua, roda hv_load --stage 3 --prot-after,
espera, le C:/hv/vm-proof.log (pid/load_ret/pcall_ret/prints) e classifica PROOF-PRESENCE-FIRST:
RUNS / PCALL_ERR / MORTO / INJECT_FALHOU (ausencia de proof = INJECT_FALHOU, nunca "looped")."""
import argparse, json, os, shutil, subprocess, sys, time, datetime
from collections import Counter

def sh(c):
    return subprocess.run(c, shell=True, capture_output=True, text=True)

def client_pid(fixed=None):
    if fixed:
        return fixed
    r = sh('tasklist /fi "imagename eq RobloxPlayerBeta.exe" /fo csv /nh')
    for line in r.stdout.splitlines():
        parts = line.split('","')
        if len(parts) > 1 and parts[1].strip().isdigit():
            return int(parts[1].strip())
    return 0

def alive(pid):
    r = sh('tasklist /fi "pid eq %d" /fo csv /nh' % pid)
    return ('"%d"' % pid) in r.stdout or (str(pid) in r.stdout)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pid', type=int, default=0)
    ap.add_argument('--dll', default='C:/hv/vm-only.dll')
    ap.add_argument('--hook', default='user32.dll!PeekMessageW')
    ap.add_argument('--sleep', type=float, default=5.4)
    ap.add_argument('--out', default='C:/hv/corpus/results_nocrt_v168.json')
    ap.add_argument('--list', default='')
    a = ap.parse_args()
    pid = client_pid(a.pid or None)
    if not pid:
        print('SEM CLIENTE'); return 2
    if a.list:
        scripts = [l.strip() for l in open(a.list, encoding='utf-8') if l.strip()]
    else:
        scripts = [l.split(None, 1)[1].strip() for l in open('C:/hv/corpus/list.txt', encoding='utf-8') if l.strip()]
        scripts += ['req_pai.lua', 'c1_prod.lua']   # mesmo conjunto do fix16 (21)
    proof = 'C:/hv/vm-proof.log'
    res = []
    for name in scripts:
        src = 'C:/hv/corpus/' + name
        if not os.path.exists(src):
            res.append({'name': name, 'verdict': 'AUSENTE'}); continue
        open('C:/hv/vm_stage.txt', 'w').write('6')
        shutil.copyfile(src, 'C:/hv/vm_in.lua')
        t0 = time.time()
        r = sh('C:/hv/hv_load.exe %d %s "%s" --stage 3 --prot-after' % (pid, a.dll, a.hook))
        if r.returncode != 0 and 'RIP-relativo' in (r.stdout or ''):
            # v1.69: entrada envenenada por um run anterior sem auto-cura -> devolve o original e retenta 1x
            sh('C:/hv/hv_mem.exe write %d 0x7FFEBE90A150 48895C240848896C2410488974241857 --confirm' % pid)
            r = sh('C:/hv/hv_load.exe %d %s "%s" --stage 3 --prot-after' % (pid, a.dll, a.hook))
        time.sleep(a.sleep)
        try:
            ptxt = open(proof, encoding='utf-8', errors='replace').read()
        except Exception:
            ptxt = ''
        def g(k):
            for line in ptxt.splitlines():
                if line.startswith(k):
                    return line.split('=', 1)[1]
            return None
        p_pid = (g('pid') or '').strip()
        load_ret = g('load_ret'); pcall_ret = g('pcall_ret'); prints = g('prints'); err = g('pcall_err')
        if r.returncode != 0 or p_pid != str(pid) or load_ret is None or pcall_ret is None:
            verdict = 'INJECT_FALHOU'
        elif pcall_ret.strip() != '0':
            verdict = 'PCALL_ERR'
        elif not alive(pid):
            verdict = 'MORTO'
        else:
            verdict = 'RUNS'
        res.append({'name': name, 'bytes': os.path.getsize(src), 'verdict': verdict,
                    'load_ret': load_ret, 'pcall_ret': pcall_ret, 'prints': prints,
                    'err': (err or '').strip()[:160], 'secs': round(time.time() - t0, 1),
                    'alive': alive(pid)})
        print('%-40s %-12s %s' % (name, verdict, (err or '').strip()[:90]), flush=True)
        if not alive(pid):
            print('CLIENTE MORTO — abortando sweep'); break
    out = {'when': datetime.datetime.now().isoformat(), 'pid': pid, 'dll': a.dll,
           'n': len(res), 'por_verdict': dict(Counter(x['verdict'] for x in res)), 'results': res}
    json.dump(out, open(a.out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print('WROTE', a.out, out['por_verdict'])
    return 0

if __name__ == '__main__':
    sys.exit(main())
