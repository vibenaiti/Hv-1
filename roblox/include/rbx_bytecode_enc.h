// rbx_bytecode_enc.h -- GERADO. NAO EDITAR A MAO.
//
// Tabelas do encoder de opcode do cliente Roblox (Luau) + macro de codificacao por palavra.
// Fonte: leitura read-only da memoria do processo vivo pela sonda do repo; este arquivo e'
// apenas a materializacao do que a sonda mediu (o corpo dos arrays vem do campo "c" de
// `opcodes_verify.py --emit-c`, sem reescrita).
//
//   comando  : C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe roblox/tool/probes/opcodes_verify.py 19588 --emit-c > opc.json
//              C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe roblox/tool/gen_bytecode_enc.py opc.json roblox/include/rbx_bytecode_enc.h
//   build    : version-4ea8e85481e34f46
//   processo : pid 19588, base 0x7ff7e0950000
//   RVA      : L (OpcodeLookupTable) 0x7419400 · D (OpcodeDecodeTable) 0x7419500
//   tabelas  : sha256(L || D) = 7ff2d7f1067841144bcf88678a8bd15364652419f84d73b4262fd1faec2c4b70
//   provado  : composite_identity=true · roundtrip_all_256=true · law_unique=true
//              multiplicadores impares que fecham = [227] · L e D sao permutacoes de 0..255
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

static const unsigned char kOpLookup[256] = {17,57,206,175,176,37,2,160,81,11,86,237,6,15,251,130,1,145,123,25,155,250,255,232,19,214,193,217,33,115,29,77,35,51,224,172,22,164,182,53,55,45,39,163,73,203,7,233,125,187,167,147,137,63,21,209,13,244,151,74,102,221,118,95,150,241,14,229,161,44,205,107,65,122,67,186,211,240,236,144,146,85,111,192,153,113,101,106,10,97,27,68,71,99,91,184,105,177,70,226,228,149,87,189,114,169,76,119,179,183,75,127,103,133,62,185,42,173,89,143,69,197,174,178,49,46,199,239,138,135,79,181,129,171,61,36,48,38,96,253,59,78,231,158,94,210,47,40,235,166,196,215,216,64,83,213,34,32,132,191,198,80,43,140,201,162,98,238,90,170,26,249,194,254,66,204,3,82,139,8,56,152,218,108,159,0,93,16,242,222,208,207,121,104,109,136,23,227,18,246,248,126,88,200,148,72,5,223,190,142,245,116,117,202,141,60,28,50,230,124,54,110,243,20,9,168,157,4,134,247,165,188,31,154,120,252,41,180,219,84,58,30,131,100,52,234,92,12,112,156,225,220,128,24,195,212};
static const unsigned char kOpDecode[256] = {179,176,194,144,1,90,132,122,241,160,200,35,221,104,86,79,73,0,2,8,213,210,140,108,159,17,206,94,72,202,27,248,127,52,180,96,13,247,163,78,145,36,252,118,183,131,31,198,216,84,19,43,124,237,116,184,188,203,80,4,125,66,102,7,83,24,250,174,41,40,182,244,143,228,201,58,14,149,207,22,171,88,91,30,133,59,238,226,46,146,56,138,18,126,48,245,110,147,162,191,177,50,148,208,11,32,253,77,29,214,63,6,168,103,120,255,81,28,42,217,142,64,227,70,169,16,99,5,212,172,229,230,74,155,204,75,161,60,128,38,65,178,187,93,165,123,112,113,196,23,192,254,135,156,195,220,115,54,101,232,141,236,215,25,87,98,39,166,107,67,3,119,193,199,190,97,44,235,137,164,239,225,34,111,85,49,121,219,45,173,240,21,209,158,100,106,242,243,224,234,249,12,231,175,197,130,150,117,170,157,251,68,53,233,211,189,136,105,82,186,9,95,223,37,246,62,129,55,76,33,222,154,61,69,71,92,218,185,109,181,15,139,20,10,51,134,205,151,152,153,167,26,89,57,47,114};
#define RBX_ENCODE_OP(op) kOpLookup[((op) * 227) & 0xFF]
#define RBX_DECODE_OP(b)  kOpDecode[(b)]

// palavra de 32 bits: troca SO' o byte de opcode, preserva A/B/C
#define RBX_ENC_WORD(w) \
    (((w) & ~0xFFu) | (uint32_t)kOpLookup[(((w) & 0xFFu) * RBX_ENC_MULT) & 0xFFu])
// inverso por palavra (byte baixo): usado pelo selftest e pelo lado do cliente
#define RBX_DEC_WORD(w) \
    (((w) & ~0xFFu) | (uint32_t)kOpDecode[(w) & 0xFFu])

#endif // RBX_BYTECODE_ENC_H
