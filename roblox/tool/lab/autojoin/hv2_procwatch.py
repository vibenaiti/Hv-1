#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""hv2_procwatch.py — instrumento de ERROS/WARNINGS + PROCESSOS SECUNDARIOS (Roblox + Fishstrap).

Motivo (medido 25/11): quando o cliente crasha, processos satelites (RobloxCrashHandler) podem
continuar vivos por dezenas de segundos; o Fishstrap avisa (Yes/No) se tentar abrir 2a sessao com
uma aberta; e ler o estado por tasklist pode mentir. Este instrumento:
  * lista RobloxPlayerBeta / RobloxCrashHandler / crashpad / Fishstrap com pid/ppid e detecta ORFAOS
    (handler cujo pai ja morreu = candidato a bloquear a "fechada completa");
  * diz PRONTO_PARA_START (0 clientes e 0 handlers do player vivos);
  * le os logs: Fishstrap (erros/warnings/eventos Yes-No), Roblox Player (Error/Warning) e
    CrashHandler recentes (excecao/fastfail);
  * --clean: mata SOMENTE crash-handlers Roblox orfaos (nunca cliente, launcher ou Studio).

Uso: python hv2_procwatch.py [report|--clean] [--json] [--tail N]
Saida: 0=pronto/limpo, 1=bloqueadores presentes, 2=erro de execucao.
"""
import glob, json, os, re, subprocess, sys, time, datetime

FS_LOGS = r'C:/Users/Administrator/AppData/Local/Fishstrap/Logs'
RBX_LOGS = r'C:/Users/Administrator/AppData/Local/Roblox/logs'
OUT_DIR = 'C:/hv/hv2out'
NAME_RE = re.compile(r'^(RobloxPlayerBeta|RobloxCrashHandler|crashpad_handler|Fishstrap)\.exe$', re.I)


def sh(cmd, tmo=60):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', timeout=tmo)
    return r.stdout


def procs():
    ps = ("[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
          "Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name,"
          "WorkingSetSize,CommandLine | ConvertTo-Json -Compress -Depth 2")
    out = sh(['powershell', '-NoProfile', '-Command', ps], tmo=90)
    try:
        d = json.loads(out)
    except Exception:
        return []
    if isinstance(d, dict):
        d = [d]
    # descriptions (marca "Roblox Game Client" = o residual de 20-30 s pos-morte)
    ps2 = ("[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
           "Get-Process | Where-Object { $_.ProcessName -match 'Roblox|Fishstrap' } | "
           "Select-Object Id,ProcessName,Description,MainWindowTitle | ConvertTo-Json -Compress -Depth 2")
    try:
        d2 = json.loads(sh(['powershell', '-NoProfile', '-Command', ps2], tmo=60))
        if isinstance(d2, dict):
            d2 = [d2]
        desc = {int(x['Id']): (x.get('Description') or '') for x in (d2 or [])}
        for p in (d or []):
            p['Description'] = desc.get(int(p['ProcessId']), '')
    except Exception:
        pass
    return d or []


def classify(allp):
    live = set(int(p['ProcessId']) for p in allp)
    by_id = {int(p['ProcessId']): p for p in allp}
    rel = []
    for p in allp:
        nm = (p.get('Name') or '')
        if not NAME_RE.match(nm):
            continue
        ppid = int(p.get('ParentProcessId') or 0)
        parent = by_id.get(ppid)
        pname = (parent or {}).get('Name') or ('(morto)' if ppid not in live else '?')
        alive_parent = ppid in live
        kind = 'outro'
        n = nm.lower()
        if n == 'robloxplayerbeta.exe':
            kind = 'cliente'
        elif n in ('robloxcrashhandler.exe', 'crashpad_handler.exe'):
            kind = 'crash_handler'
        elif n == 'fishstrap.exe':
            kind = 'launcher'
        rec = {'name': nm, 'pid': int(p['ProcessId']), 'ppid': ppid, 'parent': pname,
               'kind': kind, 'parent_alive': alive_parent,
               'ws_mb': round(int(p.get('WorkingSetSize') or 0) / 1048576.0, 1),
               'desc': (p.get('Description') or '')[:40],
               'cmd': (p.get('CommandLine') or '')[:160]}
        rel.append(rec)
    clientes = [r for r in rel if r['kind'] == 'cliente']
    handlers = [r for r in rel if r['kind'] == 'crash_handler']
    launchers = [r for r in rel if r['kind'] == 'launcher']
    h_player = [r for r in handlers if r['parent'].lower().startswith('robloxplayerbeta')]
    h_studio = [r for r in handlers if r['parent'].lower().startswith('robloxstudiobeta')]
    h_orfaos = [r for r in handlers if not r['parent_alive']]
    blq = []
    if len(clientes) > 1:
        blq.append('MULTIPLAS_SESSOES_CLIENTE(%d) — risco de warning Fishstrap Yes/No' % len(clientes))
    if h_orfaos:
        blq.append('CRASH_HANDLER_ORFAO(%d) — pode segurar a fechada' % len(h_orfaos))
    pronto = (len(clientes) == 0 and not h_player and not h_orfaos)
    return rel, dict(clientes=clientes, handlers=handlers, launchers=launchers,
                     h_player=h_player, h_studio=h_studio, h_orfaos=h_orfaos, blq=blq, pronto=pronto)


def tail_lines(path, n):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
        return lines[-n:]
    except Exception:
        return []


def last_by_mtime(pattern, n=1, exclude='CrashHandler'):
    fs = [f for f in glob.glob(pattern) if exclude.lower() not in os.path.basename(f).lower()]
    fs.sort(key=lambda f: os.path.getmtime(f), reverse=True)
    return fs[:n]


INT = re.compile(r'(error|exception|warn|fail|messagebox|denied|missing|already|terminat|join(ing|ed)? )', re.I)


def scan_logs(tail_n=6):
    out = {}
    # Fishstrap: log mais recente
    fsl = last_by_mtime(FS_LOGS + '/Fishstrap_*.log', 1)
    if fsl:
        lines = open(fsl[0], encoding='utf-8', errors='replace').read().splitlines()
        hits = [l for l in lines if INT.search(l)]
        out['fishstrap'] = {'file': fsl[0], 'lines': len(lines),
                            'hits': hits[-tail_n:], 'last': lines[-2:]}
    # Roblox Player log (exclui CrashHandler)
    pl = last_by_mtime(RBX_LOGS + '/*_Player_*.log', 1)
    if pl:
        lines = open(pl[0], encoding='utf-8', errors='replace').read().splitlines()
        hits = [l for l in lines if re.search(r'error|warning', l, re.I)][-tail_n:]
        out['player'] = {'file': pl[0], 'lines': len(lines), 'hits': hits}
    # CrashHandler logs (2 mais recentes)
    ch = last_by_mtime(RBX_LOGS + '/*_CrashHandler_last.log', 2, exclude='zzz')
    out['crashhandlers'] = []
    for f in ch:
        lines = open(f, encoding='utf-8', errors='replace').read().splitlines()
        key = [l for l in lines if re.search(r'exception|fastfail|code|dmp|report|handler', l, re.I)][-3:]
        out['crashhandlers'].append({'file': f, 'mtime': time.strftime('%H:%M:%S', time.localtime(os.path.getmtime(f))), 'key': key})
    return out


def main():
    args = sys.argv[1:]
    clean = '--clean' in args
    as_json = '--json' in args
    tail_n = 6
    if '--tail' in args:
        tail_n = int(args[args.index('--tail') + 1])

    allp = procs()
    rel, cls = classify(allp)
    logs = scan_logs(tail_n)

    result = {'at': datetime.datetime.now().isoformat(timespec='seconds'),
              'processos': rel, 'pronto_para_start': cls['pronto'], 'bloqueadores': cls['blq'],
              'crash_handlers_player': cls['h_player'], 'crash_handlers_studio': cls['h_studio'],
              'crash_handlers_orfaos': cls['h_orfaos'], 'logs': logs}

    if clean and cls['h_orfaos']:
        killed = []
        for h in cls['h_orfaos']:
            r = subprocess.run(['taskkill', '/F', '/PID', str(h['pid'])], capture_output=True, text=True)
            killed.append({'pid': h['pid'], 'name': h['name'], 'ok': r.returncode == 0, 'out': r.stdout.strip()[:80]})
        result['clean'] = killed

    os.makedirs(OUT_DIR, exist_ok=True)
    stamp = time.strftime('%Y%m%d_%H%M%S')
    json.dump(result, open('%s/procwatch_%s.json' % (OUT_DIR, stamp), 'w', encoding='utf-8'), ensure_ascii=False, indent=1)

    if as_json:
        print(json.dumps(result, ensure_ascii=False, indent=1))
    else:
        print('== hv2_procwatch %s ==' % result['at'])
        print('PRONTO_PARA_START = %s' % cls['pronto'])
        for b in cls['blq']:
            print('  BLOQUEADOR: %s' % b)
        print('-- processos Roblox/Fishstrap (%d) --' % len(rel))
        for r in rel:
            print('  %-24s pid=%-6d ppid=%-6d pai=%-18s %5.1fMB [%s] %s' % (r['name'], r['pid'], r['ppid'], r['parent'], r['ws_mb'], r.get('desc') or '-', r['cmd'][:70]))
        lg = logs.get('fishstrap')
        if lg:
            print('-- Fishstrap log %s (%d linhas) --' % (os.path.basename(lg['file']), lg['lines']))
            for l in lg['hits']:
                print('  %s' % l[:170])
        pl = logs.get('player')
        if pl:
            print('-- Player log %s (%d linhas, %d hits error/warning) --' % (os.path.basename(pl['file']), pl['lines'], len(pl['hits'])))
            for l in pl['hits']:
                print('  %s' % l[:170])
        for c in logs.get('crashhandlers', []):
            print('-- CrashHandler %s (mtime %s) --' % (os.path.basename(c['file'])[:56], c['mtime']))
            for l in c['key']:
                print('  %s' % l[:170])
        if 'clean' in result:
            for k in result['clean']:
                print('  CLEAN pid=%d %s ok=%s %s' % (k['pid'], k['name'], k['ok'], k['out']))
    return 0 if cls['pronto'] else 1


if __name__ == '__main__':
    sys.exit(main())
