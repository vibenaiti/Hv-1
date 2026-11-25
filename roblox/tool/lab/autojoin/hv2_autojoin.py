#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""hv2_autojoin.py — join do mmo2 POR SOFTWARE (cua-driver), sem clique humano.

METODO PROVADO 2026-11-25 (join OK, place_id=70436455086277):
  1. clique FOREGROUND no tile mmo2 da home (241,557 no espaco do PNG do get_window_state 1456x591);
  2. clique FOREGROUND no botao Play do painel (1175,152); fallback barra grande (1170,568);
  3. verificacao por `hv2ctl dm` -> place_id.
Fatos medidos: delivery_mode=background NAO chega ao engine (PostMessage dropado; tela identica);
foreground (SendInput) passa. As coords sao NO ESPACO DO PNG do get_window_state (janela 2560x1040 -> PNG 1456x591);
se a janela mudar de tamanho, recalibrar (o script avisa).

Uso: python hv2_autojoin.py [--pid N] [--tile x,y] [--play x,y] [--play2 x,y] [--timeout 40]
Saida: 0=JOIN_OK; 2=sem cliente/janela; 3=JOIN_FAIL. Log: C:/hv/hv2out/autojoin_<ts>.log
IMPORTANTE: 1 cliente por vez. NAO abrir 2a sessao com um cliente aberto (warning do Fishstrap p/ o dono).
"""
import argparse, hashlib, json, os, subprocess, sys, time, datetime

DRIVER = r'C:/Users/Administrator/AppData/Local/hermes/tools/cua-driver-0.21.0-win32-x64/cua-driver.exe'
HV2CTL = r'C:/hv/hv2ctl.exe'
EXP_W = 1456  # largura do PNG de referencia (janela 2560x1040)


def log(msg, fh=None):
    line = '%s %s' % (datetime.datetime.now().strftime('%H:%M:%S'), msg)
    print(line, flush=True)
    if fh:
        fh.write(line + '\n'); fh.flush()


def call(tool, args=None, tmo=60):
    cmd = [DRIVER, 'call', tool]
    if args is not None:
        cmd.append(json.dumps(args))
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=tmo)
        return json.loads(r.stdout)
    except Exception as e:
        return {'_raw': (r.stdout[:300] if 'r' in dir() else ''), '_err': str(e)[:200]}


def dm_place():
    try:
        r = subprocess.run([HV2CTL, 'dm'], capture_output=True, text=True, timeout=30)
        for line in reversed(r.stdout.splitlines()):
            line = line.strip()
            if line.startswith('{'):
                d = json.loads(line)
                return d.get('place_id')
    except Exception:
        pass
    return None


def sha(s):
    return hashlib.sha256((s or '').encode()).hexdigest()[:12]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pid', type=int, default=0)
    ap.add_argument('--tile', default='241,557')
    ap.add_argument('--play', default='1175,152')
    ap.add_argument('--play2', default='1170,568')
    ap.add_argument('--timeout', type=int, default=40)
    a = ap.parse_args()

    os.makedirs('C:/hv/hv2out', exist_ok=True)
    fh = open('C:/hv/hv2out/autojoin_%s.log' % time.strftime('%Y%m%d_%H%M%S'), 'a', encoding='utf-8')
    t0 = time.time()
    log('AUTOJOIN start pid=%s tile=%s play=%s' % (a.pid or '?', a.tile, a.play), fh)

    if dm_place():
        log('JA IN_PLACE (place=%s) — nada a fazer' % dm_place(), fh)
        return 0

    pid = a.pid
    if not pid:
        r = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq RobloxPlayerBeta.exe', '/FO', 'CSV', '/NH'],
                           capture_output=True, text=True)
        for line in r.stdout.splitlines():
            parts = line.split('","')
            if len(parts) > 1 and parts[1].strip().isdigit():
                pid = int(parts[1].strip()); break
    if not pid:
        log('SEM CLIENTE', fh); return 2

    wins = call('list_windows', {})
    win = None
    for w in (wins.get('_legacy_windows') or []):
        if w.get('pid') == pid and (w.get('title') or '').lower().startswith('roblox'):
            win = w; break
    if not win:
        log('SEM JANELA do pid=%d' % pid, fh); return 2
    wid = win['window_id']
    log('janela pid=%d window_id=%s xy=(%s,%s) %sx%s' % (pid, wid, win.get('x'), win.get('y'), win.get('width'), win.get('height')), fh)

    st0 = call('get_window_state', {'pid': pid, 'window_id': wid})
    sw = st0.get('screenshot_width') or 0
    h0 = sha(st0.get('screenshot_png_b64'))
    log('snapshot0 %sx%s hash=%s' % (sw, st0.get('screenshot_height'), h0), fh)
    if sw and sw != EXP_W:
        log('AVISO: PNG em escala diferente da calibrada (%d != %d) — coords podem precisar recalibracao' % (sw, EXP_W), fh)

    # WARM-UP (medido 25/11: clique cedo demais se perde na renderizacao da home):
    # espera o screenshot estabilizar (2 hashes iguais consecutivos, ate 30 s) antes do 1o clique.
    hs = None
    for i in range(15):
        time.sleep(2)
        st = call('get_window_state', {'pid': pid, 'window_id': wid})
        h = sha(st.get('screenshot_png_b64'))
        if h == hs:
            h0 = h
            log('warm-up ok (estavel em %ds, hash=%s)' % (2 * (i + 1), h), fh)
            break
        hs = h
    else:
        h0 = hs or h0
        log('warm-up: sem estabilidade em 30s — seguindo com hash=%s' % h0, fh)

    tx, ty = [int(v) for v in a.tile.split(',')]
    r1 = call('click', {'pid': pid, 'x': tx, 'y': ty, 'delivery_mode': 'foreground'})
    log('click tile (%d,%d) -> %s' % (tx, ty, json.dumps(r1)[:140]), fh)

    opened = False
    for i in range(20):
        time.sleep(1.5)
        st = call('get_window_state', {'pid': pid, 'window_id': wid})
        h = sha(st.get('screenshot_png_b64'))
        if h != h0:
            log('tela mudou (%s -> %s) — pagina do jogo aberta' % (h0, h), fh)
            opened = True; break
    if not opened:
        log('AVISO: tela nao mudou apos o tile (layout/scroll diferente? conferir coords)', fh)

    # v3 (medido 2/2 nos testes E2E): a pagina do jogo abre no clique do tile; o clique confiavel e' a
    # BARRA grande de play sobre o painel — clicar direto nela apos curto settle e verificar por dm
    # (o hash do window-state do driver tem cache; a verdade e' hv2ctl dm).
    time.sleep(6)
    px2, py2 = [int(v) for v in a.play2.split(',')]
    r3 = call('click', {'pid': pid, 'x': px2, 'y': py2, 'delivery_mode': 'foreground'})
    log('click play2/barra (%d,%d) -> %s' % (px2, py2, json.dumps(r3)[:140]), fh)

    deadline = time.time() + a.timeout
    while time.time() < deadline:
        time.sleep(2)
        pl = dm_place()
        if pl:
            log('JOIN_OK place_id=%s (%.1fs)' % (pl, time.time() - t0), fh)
            return 0

    px, py = [int(v) for v in a.play.split(',')]
    r2 = call('click', {'pid': pid, 'x': px, 'y': py, 'delivery_mode': 'foreground'})
    log('fallback click play/topo (%d,%d) -> %s' % (px, py, json.dumps(r2)[:140]), fh)
    deadline = time.time() + 20
    while time.time() < deadline:
        time.sleep(2)
        pl = dm_place()
        if pl:
            log('JOIN_OK place_id=%s (via fallback) (%.1fs)' % (pl, time.time() - t0), fh)
            return 0
    log('JOIN_FAIL (%.1fs)' % (time.time() - t0), fh)
    return 3


if __name__ == '__main__':
    sys.exit(main())
