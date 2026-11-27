#!/usr/bin/env python3
"""gen_bytecode_enc.py - materializa as tabelas do encoder do cliente em cabecalho C.

Entrada: o JSON que `opcodes_verify.py <pid> --emit-c` imprime (campo "c" = os dois
arrays de 256 bytes + macros). Nao ha' tabela digitada a mao: este script so' reformata
o que a sonda mediu, recusa gerar se algum predicado da lei nao fechar, e carimba a
proveniencia (comando, pid, base, RVA, hash das tabelas) no topo do arquivo gerado.

  python gen_bytecode_enc.py <opc.json> [saida.h]

Saida default: roblox/include/rbx_bytecode_enc.h
"""
import hashlib
import json
import os
import sys

DEFAULT_OUT = os.path.join("roblox", "include", "rbx_bytecode_enc.h")

HEADER = """// rbx_bytecode_enc.h -- GERADO. NAO EDITAR A MAO.
//
// Tabelas do encoder de opcode do cliente Roblox (Luau) + macro de codificacao por palavra.
// Fonte: leitura read-only da memoria do processo vivo pela sonda do repo; este arquivo e'
// apenas a materializacao do que a sonda mediu (o corpo dos arrays vem do campo "c" de
// `opcodes_verify.py --emit-c`, sem reescrita).
//
//   comando  : {py} roblox/tool/probes/opcodes_verify.py {pid} --emit-c > opc.json
//              {py} roblox/tool/gen_bytecode_enc.py opc.json roblox/include/rbx_bytecode_enc.h
//   build    : version-{build}
//   processo : pid {pid}, base {base}
//   RVA      : L (OpcodeLookupTable) {rva_l} · D (OpcodeDecodeTable) {rva_d}
//   tabelas  : sha256(L || D) = {thash}
//   provado  : composite_identity={ident} · roundtrip_all_256={rt} · law_unique={unique}
//              multiplicadores impares que fecham = {mult_list} · L e D sao permutacoes de 0..255
//
// Lei (as formas ingenuas L[i]==(i*227)&0xFF e D[L[i]]==i sao FALSAS nesta build -- a
// multiplicacao esta' no INDICE de L; nao "conserte" a lei por elas):
//   encode(op) = kOpLookup[(op * 227) & 0xFF]      bytecode nosso -> o que o cliente executa
//   op         = kOpDecode[encoded]                bytecode do cliente -> opcode real do Luau
//
// Aplicacao: palavra de 32 bits. Em Luau o opcode e' o byte BAIXO da palavra (op = w & 0xFF);
// os 24 bits altos (A/B/C) nao sao tocados. A encode() do Luau recebe a array inteira de
// instrucoes, inclusive as palavras AUX -- ver MUST-MEASURE de P1.2b em rbx_compiler.cpp.
#ifndef RBX_BYTECODE_ENC_H
#define RBX_BYTECODE_ENC_H

#include <stdint.h>

#define RBX_ENC_MULT 227u

{body}

// palavra de 32 bits: troca SO' o byte de opcode, preserva A/B/C
#define RBX_ENC_WORD(w) \\
    (((w) & ~0xFFu) | (uint32_t)kOpLookup[(((w) & 0xFFu) * RBX_ENC_MULT) & 0xFFu])
// inverso por palavra (byte baixo): usado pelo selftest e pelo lado do cliente
#define RBX_DEC_WORD(w) \\
    (((w) & ~0xFFu) | (uint32_t)kOpDecode[(w) & 0xFFu])

#endif // RBX_BYTECODE_ENC_H
"""


def fail(msg):
    sys.stderr.write("GEN-FAIL: %s\n" % msg)
    raise SystemExit(1)


def main(argv):
    if not argv:
        fail("uso: gen_bytecode_enc.py <opc.json> [saida.h]")
    src = argv[0]
    out = argv[1] if len(argv) > 1 else DEFAULT_OUT
    d = json.load(open(src, "r"))

    if not d.get("ok"):
        fail("sonda nao leu as tabelas: %r" % d.get("error"))
    for k, want in (("composite_identity", True), ("verify_roundtrip_all_256", True),
                    ("law_unique", True), ("lookup_is_permutation", True),
                    ("decode_is_permutation", True)):
        if d.get(k) is not want:
            fail("predicado %s = %r, esperado %r -- recusando gerar cabecalho"
                 % (k, d.get(k), want))
    if d.get("odd_multipliers_that_work") != [227]:
        fail("lei nao unica: %r" % d.get("odd_multipliers_that_work"))

    L = bytes.fromhex(d["lookup_hex"])
    D = bytes.fromhex(d["decode_hex"])
    if len(L) != 256 or len(D) != 256:
        fail("tamanho das tabelas: %d/%d" % (len(L), len(D)))
    # reconfere a lei aqui tambem (barato e independente do campo booleano)
    if any(D[L[(op * 227) & 0xFF]] != op for op in range(256)):
        fail("D[L[(op*227)&0xFF]] != op na propria geracao")

    body = d["c"].rstrip("\n")
    thash = hashlib.sha256(L + D).hexdigest()
    py = "C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
    text = HEADER.format(
        py=py,
        pid=d.get("pid", "?"),
        build=d.get("build", "4ea8e85481e34f46"),
        base=d.get("base_hex", "?"),
        rva_l=d.get("lookup_rva", "?"),
        rva_d=d.get("decode_rva", "?"),
        thash=thash,
        ident=str(d.get("composite_identity")).lower(),
        rt=str(d.get("verify_roundtrip_all_256")).lower(),
        unique=str(d.get("law_unique")).lower(),
        mult_list=d.get("odd_multipliers_that_work"),
        body=body,
    )
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", newline="\n") as f:
        f.write(text)
    print("GEN-OK %s (tables sha256=%s)" % (out, thash))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))