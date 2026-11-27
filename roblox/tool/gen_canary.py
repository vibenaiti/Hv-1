#!/usr/bin/env python3
# gen_canary.py -- TS-003 / P1.2b: gera e VERIFICA o canario de escopo de AUX.
#
# O que este instrumento decide (sem cliente vivo, sem injecao):
#   * a codificacao W (palavra inteira) e' o inverso byte-a-byte do decoder D nas posicoes que ela
#     toca            -> decode(W) == raw, 0 bytes sem inverso;
#   * as palavras AUX REALMENTE mudam entre W e O (a variante O codifica so' posicoes de opcode),
#     e o quanto;
#   * os dois mundos produzem resultados DIFERENTES e nao-crashing quando o MESMO chunk roda:
#       mundo "decoder aplica D em todas as palavras"  == rodar o blob cru    -> CANARY_OK
#       mundo "decoder aplica D so' em posicao de opcode" == rodar variante a -> CANARY_DIFF
#     (variante a = AUX codificado, opcode cru: isomorfa ao mundo 2 dentro da nossa VM, que nao
#      tem a tabela D).
#
# O que ele NAO decide: se o luau_load DO CLIENTE aplica D em AUX. Isso exige o cliente vivo
# (probe_aux_scope.py ou o A/B de escrita+execucao do TS-003). Este script entrega a predicao
# exata dos dois desfechos e a prova de que a diferenca e' observavel.
#
# uso: <python> roblox/tool/gen_canary.py [--host C:/hv/mo-rbx-host.exe] [--src <canary.luau>]

import argparse
import json
import os
import re
import subprocess
import sys
import hashlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))          # ...\hv-1
HEADER = os.path.join(ROOT, "roblox", "include", "rbx_bytecode_enc.h")
SRC = os.path.join(ROOT, "roblox", "tool", "canary", "canary_aux.luau")
OUTDIR = os.path.join(ROOT, "roblox", "tool", "canary", "out")
MULT = 227
EXPECT_OK = "CANARY_OK"
EXPECT_DIFF = "CANARY_DIFF"


def load_tables(path=HEADER):
    text = open(path, "r", encoding="utf-8").read()

    def arr(name):
        m = re.search(name + r"\[256\]\s*=\s*\{(.*?)\};", text, re.S)
        if not m:
            raise SystemExit("gen_canary: tabela %s ausente em %s" % (name, path))
        vals = [int(x) for x in m.group(1).split(",")]
        if len(vals) != 256:
            raise SystemExit("gen_canary: %s com %d bytes (esperado 256)" % (name, len(vals)))
        return bytes(vals)

    return arr("kOpLookup"), arr("kOpDecode")


def check_law(L, D):
    """A lei e a unicidade de k saem dos BYTES, nao do comentario do cabecalho."""
    law = sum(1 for op in range(256) if D[L[(op * MULT) & 0xFF]] == op)
    ks = [k for k in range(1, 256, 2) if all(D[L[(i * k) & 0xFF]] == i for i in range(256))]
    return law, ks, len(set(L)) == 256 and len(set(D)) == 256


def emit(host, src, enc, dst):
    cp = subprocess.run([host, "--emit-bytecode", src, "--enc", enc, "--out", dst],
                        capture_output=True, text=True)
    if cp.returncode != 0:
        raise SystemExit("gen_canary: emit %s falhou rc=%d\n%s%s" % (enc, cp.returncode, cp.stdout, cp.stderr))
    m = re.search(r"bytes=(\d+) inst_words=(\d+) aux_words=(\d+)", cp.stdout)
    if not m:
        raise SystemExit("gen_canary: saida de emit sem censo: %r" % cp.stdout)
    return {"bytes": int(m.group(1)), "inst_words": int(m.group(2)), "aux_words": int(m.group(3)),
            "line": cp.stdout.strip()}


def run_bc(host, path):
    cp = subprocess.run([host, "--run-bc", path], capture_output=True, text=True)
    out = (cp.stdout + cp.stderr).strip()
    m = re.search(r"BC-RESULT type=(\w+) value=(.*)", out)
    if m:
        return {"rc": cp.returncode, "type": m.group(1), "value": m.group(2).strip(), "raw": out}
    return {"rc": cp.returncode, "type": None, "value": None, "raw": out}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=os.environ.get("HV_HOST", "C:/hv/mo-rbx-host.exe"))
    ap.add_argument("--src", default=SRC)
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()

    L, D = load_tables()
    law, ks, is_perm = check_law(L, D)
    os.makedirs(OUTDIR, exist_ok=True)

    blobs = {}
    census = {}
    for enc in ("raw", "w", "o", "a"):
        dst = os.path.join(OUTDIR, "canary_aux.%s.luac" % enc)
        census[enc] = emit(a.host, a.src, enc, dst)
        blobs[enc] = open(dst, "rb").read()
        census[enc]["sha256"] = hashlib.sha256(blobs[enc]).hexdigest()

    raw, w, o, av = blobs["raw"], blobs["w"], blobs["o"], blobs["a"]
    sizes = {k: len(v) for k, v in blobs.items()}

    # ---- invariante 1: W e' o inverso byte-a-byte de D nas posicoes que toca
    w_changed = [p for p in range(len(raw)) if raw[p] != w[p]]
    w_bad = [p for p in w_changed if D[w[p]] != raw[p]]
    o_changed = [p for p in range(len(raw)) if raw[p] != o[p]]
    a_changed = [p for p in range(len(raw)) if raw[p] != av[p]]

    # ---- invariante 2: as tres variantes so' tocam o MESMO conjunto de palavras (byte baixo de
    # palavra de 32 bits: todas as posicoes tocadas tem de ter a mesma congruencia mod 4).
    touched = sorted(set(w_changed) | set(o_changed) | set(a_changed))
    phase = (touched[0] % 4) if touched else None
    off_phase = [p for p in touched if p % 4 != phase]

    # ---- invariante 3: O toca SO' posicoes de opcode e a toca SO' posicoes de AUX (disjuntos).
    # Sem parse do container a classificacao e' por diferenca entre variantes -- e' o que o
    # encoder do cliente teria de fazer tambem.
    opcode_only = sorted(set(o_changed) - set(a_changed))
    aux_only = sorted(set(a_changed) - set(o_changed))
    both = sorted(set(o_changed) & set(a_changed))

    # ---- invariante 4: AUX tocado tem de ser subconjunto do census do encoder (21 palavras AUX)
    aux_words = census["w"]["aux_words"]
    opcode_changed = len(o_changed)
    checks = []
    checks.append(("law_256", law == 256, "%d/256" % law))
    checks.append(("k_unico_227", ks == [227], str(ks)))
    checks.append(("tabelas_sao_permutacoes", bool(is_perm), "L,D = 256 valores unicos"))
    checks.append(("tamanho_preservado", len(set(sizes.values())) == 1, str(sizes)))
    checks.append(("decode_w_restaura_tudo", len(w_bad) == 0, "%d bytes alterados, %d sem inverso" % (len(w_changed), len(w_bad))))
    checks.append(("alinhamento_de_palavra_unico", not off_phase,
                   "fase mod4=%s, fora=%d (propriedade de chunk de UM proto; multi-proto tem varias fases)"
                   % (phase, len(off_phase))))
    checks.append(("opcode_e_aux_disjuntos", not both, "interseccao=%d" % len(both)))
    # Subconjunto + CONTIGUIDADE: as posicoes tocadas por W tem de ser exatamente uma sequencia de
    # palavras de 4 bytes (passo 4 do primeiro ao ultimo byte), com
    # (inst_words + aux_words) palavras. E' isso que prova W == encoder cego por palavra; a
    # desigualdade de contagem sozinha nao provava (achado da revisao de 2026-11-15).
    words = (max(touched) - min(touched)) // 4 + 1 if touched else 0
    contiguous = bool(touched) and (max(touched) - min(touched)) == 4 * (words - 1) and \
        all((p - min(touched)) % 4 == 0 for p in touched)
    checks.append(("w_palavras_contiguas_e_completas",
                   contiguous and words == census["w"]["inst_words"] + aux_words,
                   "%d palavras contiguas (inst+aux=%d), passo4=%s"
                   % (words, census["w"]["inst_words"] + aux_words, contiguous)))
    checks.append(("aux_tocado_dentro_do_censo", len(a_changed) <= aux_words,
                   "%d bytes de AUX tocados / %d palavras AUX" % (len(a_changed), aux_words)))
    checks.append(("w_toca_opcode_e_aux", len(w_changed) == opcode_changed + len(a_changed),
                   "%d = %d + %d" % (len(w_changed), opcode_changed, len(a_changed))))

    # ---- execucao-sombra: os dois mundos, mesmo chunk
    r_raw = run_bc(a.host, os.path.join(OUTDIR, "canary_aux.raw.luac"))
    r_w = run_bc(a.host, os.path.join(OUTDIR, "canary_aux.w.luac"))
    r_a = run_bc(a.host, os.path.join(OUTDIR, "canary_aux.a.luac"))
    checks.append(("mundo_decodifica_tudo_ok", r_raw["rc"] == 0 and r_raw["value"] == EXPECT_OK, str(r_raw)))
    checks.append(("mundo_aux_nao_decodificado_difere", r_a["rc"] == 0 and r_a["value"] == EXPECT_DIFF, str(r_a)))
    checks.append(("w_cru_nao_e_executavel_na_vm_crua", r_w["rc"] != 0 or r_w["value"] != EXPECT_OK,
                   "%s (opcode codificado sem decoder: resultado tem de divergir)" % r_w))
    checks.append(("canario_discrimina", r_raw["value"] != r_a["value"],
                   "%s vs %s" % (r_raw["value"], r_a["value"])))

    # A rotulo do verify-all cita o numero de checagens: um check removido nao pode deixar o gate
    # verde com rotulo mentiroso (achado da revisao de 2026-11-15).
    assert len(checks) == 14, "gen_canary: %d checagens (rotulo do verify-all diz 14)" % len(checks)

    ok = all(c[1] for c in checks)
    manifest = {
        "tool": "gen_canary.py",
        "task": "TS-003 / P1.2b (escopo de AUX)",
        "src": os.path.relpath(a.src, ROOT).replace("\\", "/"),
        "src_sha256": hashlib.sha256(open(a.src, "rb").read()).hexdigest(),
        "host": a.host,
        "tables": {"header": os.path.relpath(HEADER, ROOT).replace("\\", "/"),
                   "sha256_LD": hashlib.sha256(L + D).hexdigest(), "mult": MULT,
                   "law": "%d/256" % law, "odd_k_that_close": ks},
        "sizes": sizes,
        "census_c": {k: {kk: census[k][kk] for kk in ("inst_words", "aux_words")} for k in census},
        "positions": {
            "w_changed_bytes": len(w_changed),
            "w_bad_bytes": len(w_bad),
            "o_changed_bytes": opcode_changed,
            "a_changed_bytes": len(a_changed),
            "opcode_only": len(opcode_only),
            "aux_only": len(aux_only),
            "word_phase_mod4": phase,
            "first_aux_offsets": aux_only[:12],
        },
        "shadow_execution": {"raw": r_raw, "w_as_is": r_w, "a_aux_encoded": r_a},
        "checks": [{"name": n, "ok": bool(v), "measured": m} for (n, v, m) in checks],
        "verdict": "PASS" if ok else "FAIL",
        "note": ("CANARY_OK == decoder aplica D em TODAS as palavras (inclui AUX): variante W correta. "
                 "CANARY_DIFF/erro == decoder ignora AUX: adotar variante O. "
                 "O cliente decide; este script prova que a diferenca e' observavel e da' a predicao."),
    }
    dst = os.path.join(OUTDIR, "canary_aux.json")
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)

    if not a.quiet:
        print("== gen_canary (TS-003 / P1.2b) ==")
        print("  leis: D[L[(op*227)&0xFF]]==op -> %d/256 · k unicos = %s · permutacoes = %s"
              % (law, ks, is_perm))
        print("  blob: %s" % (sizes,))
        print("  censo do encoder (C): inst_words=%d aux_words=%d"
              % (census["w"]["inst_words"], aux_words))
        print("  bytes: W altera %d (0 sem inverso) · O altera %d (opcode) · a altera %d (AUX)"
              % (len(w_changed), opcode_changed, len(a_changed)))
        print("  fase mod4 unica = %s · opcode∩aux = %d · primeiros offsets de AUX = %s"
              % (phase, len(both), aux_only[:8]))
        print("  sombra: cru -> %s (rc=%d) · a -> %s (rc=%d) · W cru -> rc=%d"
              % (r_raw["value"], r_raw["rc"], r_a["value"], r_a["rc"], r_w["rc"]))
        for n, v, m in checks:
            print("  %s %s (%s)" % ("PASS" if v else "FAIL", n, m))
        print("  JSON: %s" % dst)
        print("  VEREDITO: %s" % manifest["verdict"])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())