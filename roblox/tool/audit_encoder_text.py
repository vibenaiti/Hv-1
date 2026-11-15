#!/usr/bin/env python3
"""audit_encoder_text.py - prova que a lei de encoding esta MATERIALIZADA no .text do binario.

O que NAO serve (premissa falsa ja' medida): procurar o literal 227 no BUFFER de bytecode. O
buffer contem os bytes de opcode JA permutados por L, nunca o multiplicador.

O que serve: o compilador deixa a multiplicacao como instrucao. Em x64 a forma emitida pela MSVC
para ((w & 0xFF) * 227) & 0xFF e' `imul r32, r32, imm8` (opcode 6B /r ib) com imm8 = 0xE3.
Note que o dumpbin imprime `0FFFFFFE3h` (extensao de sinal de um imm8) -- 227 e' congruente a -29
mod 256, e o `and ..., 0FFFFFF00h` da sequencia garante que o resultado e' identico ao de
((w & 0xFF) * 227) & 0xFF.

Uso: python audit_encoder_text.py <binario> [--expect N]
Sai 0 se achou >= 1 ocorrencia (ou exatamente N).
"""
import sys

# sequencia medida no obj (dumpbin /DISASM rbx_compiler.obj, funcao rbx_encode_word):
#   6B C1 E3              imul  eax,ecx,0FFFFFFE3h
#   81 E1 00 FF FF FF     and   ecx,0FFFFFF00h
#   0F B6 D0              movzx edx,al
#   48 8D 05 <rel32>      lea   rax,[kOpLookup]
SIG = bytes.fromhex("6BC1E3" "81E100FFFFFF" "0FB6D0" "488D05")
IMUL_IMM_E3 = bytes.fromhex("E3")


def main(argv):
    if not argv:
        print("uso: audit_encoder_text.py <binario> [--expect N]")
        return 2
    path = argv[0]
    expect = None
    if "--expect" in argv:
        expect = int(argv[argv.index("--expect") + 1])

    data = open(path, "rb").read()
    hits = []
    i = data.find(SIG)
    while i >= 0:
        hits.append(i)
        i = data.find(SIG, i + 1)

    # contagem mais frouxa: qualquer imul imm8 == 0xE3 (6B /r E3) no arquivo
    loose = 0
    for j in range(len(data) - 3):
        if data[j] == 0x6B and data[j + 2] == 0xE3:
            loose += 1

    print("arquivo      = %s (%d bytes)" % (path, len(data)))
    print("assinatura   = %s (imul eax,ecx,0E3h; and ecx,~0FFh; movzx edx,al; lea rax,[kOpLookup])"
          % SIG.hex())
    print("ocorrencias  = %d (offsets: %s)" % (len(hits), ", ".join("0x%x" % h for h in hits) or "-"))
    print("imul imm 0xE3 (6B /r E3) no arquivo = %d" % loose)
    ok = len(hits) >= 1 and (expect is None or len(hits) == expect)
    print("RESULT: %s" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))