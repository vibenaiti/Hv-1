#!/usr/bin/env python
"""sweep_corpus.py (v1.70) — varre o corpus de scripts externos pela VM Luau nocrt DENTRO do cliente.

Uso: python sweep_corpus.py [--pid N] [--dll C:/hv/vm-only.dll] [--sleep 5.4] [--out arquivo.json]
                            [--batch 8] [--retries 2] [--resume] [--list arquivo]

v1.70 PARTE 2.2 (morte em sequencia):
- LOTES <= 8 injecoes: ao fim de cada lote, liveness + assentamento (--batch; teto duro 8).
- RETRY automatico: injecao que falha (INJECT_FALHOU, incl. proof ausente/velha) e' retentada ate
  --retries vezes; o resultado carrega "attempts".
- PROOF FRESCA: vm-proof.log e' deletado ANTES de cada injecao e o run_id do proof tem de casar o
  RUN_ID impresso pelo hv_load — leitura velha (ausencia de proof) vira INJECT_FALHOU, nunca RUNS.
- RESUMO por script: RUNS / PCALL_ERR / MORTO / INJECT_FALHOU / AUSENTE / NAO_MEDIDO (+ "attempts").
- --resume: reaproveita verdicts FINAIS ja' gravados no --out (pos-morte do cliente), medindo so' o
  que falta.
- Killer individual conhecido (storage-hunters-open-world) vai para o FIM: uma morte dele nao
  invalida as outras 20 medidas.
"""
import argparse, json, os, shutil, subprocess, sys, time, datetime
from collections import Counter

HV = 'C:/hv'
HV_LOAD = 'C:/hv/hv_load.exe'
PROOF = 'C:/hv/vm-proof.log'
FINAIS = {'RUNS', 'PCALL_ERR', 'CLIENT_KILLER', 'AUSENTE'}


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
    return str(pid) in r.stdout


def g(ptxt, k):
    for line in ptxt.splitlines():
        if line.startswith(k):
            return line.split('=', 1)[1]
    return None


def one_injection(pid, dll, hook, src, sleep_s):
    """Uma injecao. Devolve (verdict, registro)."""
    open(HV + '/vm_stage.txt', 'w').write('6')
    shutil.copyfile(src, HV + '/vm_in.lua')
    try:
        os.remove(PROOF)          # freshness: sem proof velho
    except OSError:
        pass
    t0 = time.time()
    r = sh('%s %d %s "%s" --stage 3 --prot-after' % (HV_LOAD, pid, dll, hook))
    out = r.stdout or ''
    run_id = None
    for line in out.splitlines():
        if 'RUN_ID=' in line:
            try:
                run_id = line.split('RUN_ID=')[1].split()[0]
            except Exception:
                run_id = None
    time.sleep(sleep_s)
    try:
        ptxt = open(PROOF, encoding='utf-8', errors='replace').read()
    except Exception:
        ptxt = ''
    p_pid = (g(ptxt, 'pid') or '').strip()
    load_ret = g(ptxt, 'load_ret')
    pcall_ret = g(ptxt, 'pcall_ret')
    prints = g(ptxt, 'prints')
    p_run_id = (g(ptxt, 'run_id') or '').strip() if ptxt else None
    vm_closed = '1' if 'vm_closed=1' in ptxt else '0'
    err = g(ptxt, 'pcall_err')
    rec = {'load_ret': load_ret, 'pcall_ret': pcall_ret, 'prints': prints,
           'err': (err or '').strip()[:160], 'vm_closed': vm_closed,
           'run_id': p_run_id, 'run_id_loader': run_id, 'secs': round(time.time() - t0, 1)}
    if not alive(pid):
        return 'MORTO', rec
    if r.returncode != 0 or p_pid != str(pid) or load_ret is None or pcall_ret is None:
        return 'INJECT_FALHOU', rec
    if run_id is not None and p_run_id != run_id:
        # proof de OUTRA injecao (velho) — nunca classificar como RUNS com ele
        return 'INJECT_FALHOU', rec
    if pcall_ret.strip() != '0':
        return 'PCALL_ERR', rec
    return 'RUNS', rec


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pid', type=int, default=0)
    ap.add_argument('--dll', default='C:/hv/vm-only.dll')
    ap.add_argument('--hook', default='user32.dll!PeekMessageW')
    ap.add_argument('--sleep', type=float, default=5.4)
    ap.add_argument('--out', default='C:/hv/corpus/results_nocrt_v170.json')
    ap.add_argument('--list', default='')
    ap.add_argument('--batch', type=int, default=8)
    ap.add_argument('--retries', type=int, default=2)
    ap.add_argument('--settle', type=float, default=2.0)
    ap.add_argument('--resume', action='store_true')
    ap.add_argument('--last', default='storage-hunters-open-world.lua',
                    help='nomes (virgula) forcados para o FIM da fila (killer individual conhecido)')
    a = ap.parse_args()
    batch = min(a.batch, 8)          # teto duro: lotes <= 8

    pid = client_pid(a.pid or None)
    if not pid:
        print('SEM CLIENTE'); return 2
    if a.list:
        scripts = [l.strip() for l in open(a.list, encoding='utf-8') if l.strip()]
    else:
        scripts = [l.split(None, 1)[1].strip() for l in open(HV + '/corpus/list.txt', encoding='utf-8') if l.strip()]
        scripts += ['req_pai.lua', 'c1_prod.lua']   # mesmo conjunto do fix16 (21)
    last = [x.strip() for x in a.last.split(',') if x.strip()]
    scripts = [s for s in scripts if s not in last] + [s for s in scripts if s in last]

    done = {}
    if a.resume and os.path.exists(a.out):
        try:
            prev = json.load(open(a.out, encoding='utf-8'))
            for r in prev.get('results', []):
                if r.get('verdict') in FINAIS:
                    done[r['name']] = r
            print('RESUME: %d scripts com verdict final' % len(done))
        except Exception as e:
            print('RESUME ignorado (%s)' % e)

    dll_sha = (sh('certutil -hashfile %s SHA256' % a.dll).stdout.splitlines()[1].strip().replace(' ', '')
               if os.path.exists(a.dll) else '?')
    res = []
    i = 0
    for name in scripts:
        i += 1
        if name in done:
            res.append(done[name])
            print('%-40s %-12s (resume)' % (name, done[name]['verdict']), flush=True)
            continue
        src = HV + '/corpus/' + name
        if not os.path.exists(src):
            res.append({'name': name, 'verdict': 'AUSENTE'})
            continue
        attempts, verdict, rec = 0, None, {}
        while attempts <= a.retries:
            attempts += 1
            verdict, rec = one_injection(pid, a.dll, a.hook, src, a.sleep)
            if verdict in ('RUNS', 'PCALL_ERR', 'MORTO'):
                break
            print('  retry %d/%d %s (%s)' % (attempts, a.retries, name, verdict), flush=True)
            time.sleep(1.0 + attempts)
        row = {'name': name, 'bytes': os.path.getsize(src), 'verdict': verdict,
               'attempts': attempts, **rec, 'alive': alive(pid)}
        res.append(row)
        print('%-40s %-12s a=%d %s' % (name, verdict, attempts, (rec.get('err') or '')[:90]), flush=True)
        if verdict == 'MORTO':
            print('CLIENTE MORTO na injecao #%d (%s) — abortando; rode com --resume apos reentrar' % (i, name))
            break
        if i % batch == 0 and i < len(scripts):
            if not alive(pid):
                print('CLIENTE MORTO no limite do lote #%d — abortando' % (i // batch))
                break
            print('  --- lote %d ok (injecoes=%d) assentando %.1fs ---' % (i // batch, i, a.settle), flush=True)
            time.sleep(a.settle)

    medidas = {r['name'] for r in res}
    faltam = [s for s in scripts if s not in medidas]
    for name in faltam:
        res.append({'name': name, 'verdict': 'NAO_MEDIDO'})

    por = dict(Counter(r['verdict'] for r in res))
    out = {'when': datetime.datetime.now().isoformat(), 'pid': pid, 'dll': a.dll, 'dll_sha256': dll_sha,
           'batch': batch, 'retries': a.retries, 'n': len(res), 'por_verdict': por, 'results': res}
    json.dump(out, open(a.out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print('WROTE', a.out, por)
    return 0 if por.get('INJECT_FALHOU', 0) == 0 and not faltam else 3


if __name__ == '__main__':
    sys.exit(main())
