<!-- ANEXO DE PESQUISA DE AGENTE - NAO E' MEDICAO NOSSA.
     Escrito por um subagente de pesquisa (deepseek-v4-flash) em 2026-11-15, a partir de fontes
     publicas baixadas por curl. Vale como INDICE DE FONTES; cada citacao precisa ser conferida
     antes de virar codigo. O que foi conferido por medicao propria nesta sessao:
       - a lei de encoding: RE-DERIVADA e provada em roblox/tool/probes/opcodes_verify.py (o
         relatorio de encoding acertou a forma composta; a conclusao "op*227 nao vale" era da
         nossa v3.5.0 e foi corrigida na v3.5.1);
       - as strings de ancora: medidas ao vivo por aob_live.py (RVAs em
         roblox/docs/VM-P1-lua_state.md secao 8 e no handoff v5);
       - o xref por string: testado com controle positivo (ScriptContext::Resume acha a sua);
         para lua_newstate/loadsafe o teste deu 0 hits dentro da propria funcao -> a string e'
         carregada por tabela, entao essa rota NAO resolve esses enderecos.
     Nada aqui entra em release sem reproducao propria.
-->

# ENC_REPORT — Codificação de opcodes Luau do cliente Roblox (build `version-4ea8e85481e34f46`)

- Build/version: `version-4ea8e85481e34f46` (canal 0.747.0.7471481)
- Módulo: `RobloxPlayerBeta.exe`, pid 13664, base VA `0x7ff6a8ae0000`
- Método: leitura read-only via `ReadProcessMemory` (`work/hv-1/roblox/tool/probes/memdump.py`)
- Gerado em 2026-11-15 02:42:07

---

## (a) As duas tabelas de 256 bytes (medidas na memória viva)

### `OpcodeLookupTable` — RVA `0x7419400` (256 bytes)
hex:
```
1139ceafb02502a0510b56ed060ffb8201917b199bfaffe813d6c1d921731d4d2333e0ac16a4b635372d27a349cb07e97dbba793893f15d10df4974a66dd765f96f10ee5a12ccd6b417a43bad3f0ec9092556fc09971656a0a611b4447635bb869b146e2e49557bd72a94c77b3b74b7f67853eb92aad598f45c5aeb2312ec7ef8a874fb581ab3d24302660fd3b4ee79e5ed22f28eba6c4d7d84053d5222084bfc6502b8cc9a262ee5aaa1af9c2fe42cc03528b083898da6c9f005d10f2ded0cf79686d8817e312f6f87e58c8944805dfbe8ef57475ca8d3c1c32e67c366ef31409a89d0486f7a5bc1f9a78fc29b4db543a1e836434ea5c0c709ce1dc8018c3d4
```

por linhas (16/linha):
```
    0x11, 0x39, 0xCE, 0xAF, 0xB0, 0x25, 0x02, 0xA0, 0x51, 0x0B, 0x56, 0xED, 0x06, 0x0F, 0xFB, 0x82,
    0x01, 0x91, 0x7B, 0x19, 0x9B, 0xFA, 0xFF, 0xE8, 0x13, 0xD6, 0xC1, 0xD9, 0x21, 0x73, 0x1D, 0x4D,
    0x23, 0x33, 0xE0, 0xAC, 0x16, 0xA4, 0xB6, 0x35, 0x37, 0x2D, 0x27, 0xA3, 0x49, 0xCB, 0x07, 0xE9,
    0x7D, 0xBB, 0xA7, 0x93, 0x89, 0x3F, 0x15, 0xD1, 0x0D, 0xF4, 0x97, 0x4A, 0x66, 0xDD, 0x76, 0x5F,
    0x96, 0xF1, 0x0E, 0xE5, 0xA1, 0x2C, 0xCD, 0x6B, 0x41, 0x7A, 0x43, 0xBA, 0xD3, 0xF0, 0xEC, 0x90,
    0x92, 0x55, 0x6F, 0xC0, 0x99, 0x71, 0x65, 0x6A, 0x0A, 0x61, 0x1B, 0x44, 0x47, 0x63, 0x5B, 0xB8,
    0x69, 0xB1, 0x46, 0xE2, 0xE4, 0x95, 0x57, 0xBD, 0x72, 0xA9, 0x4C, 0x77, 0xB3, 0xB7, 0x4B, 0x7F,
    0x67, 0x85, 0x3E, 0xB9, 0x2A, 0xAD, 0x59, 0x8F, 0x45, 0xC5, 0xAE, 0xB2, 0x31, 0x2E, 0xC7, 0xEF,
    0x8A, 0x87, 0x4F, 0xB5, 0x81, 0xAB, 0x3D, 0x24, 0x30, 0x26, 0x60, 0xFD, 0x3B, 0x4E, 0xE7, 0x9E,
    0x5E, 0xD2, 0x2F, 0x28, 0xEB, 0xA6, 0xC4, 0xD7, 0xD8, 0x40, 0x53, 0xD5, 0x22, 0x20, 0x84, 0xBF,
    0xC6, 0x50, 0x2B, 0x8C, 0xC9, 0xA2, 0x62, 0xEE, 0x5A, 0xAA, 0x1A, 0xF9, 0xC2, 0xFE, 0x42, 0xCC,
    0x03, 0x52, 0x8B, 0x08, 0x38, 0x98, 0xDA, 0x6C, 0x9F, 0x00, 0x5D, 0x10, 0xF2, 0xDE, 0xD0, 0xCF,
    0x79, 0x68, 0x6D, 0x88, 0x17, 0xE3, 0x12, 0xF6, 0xF8, 0x7E, 0x58, 0xC8, 0x94, 0x48, 0x05, 0xDF,
    0xBE, 0x8E, 0xF5, 0x74, 0x75, 0xCA, 0x8D, 0x3C, 0x1C, 0x32, 0xE6, 0x7C, 0x36, 0x6E, 0xF3, 0x14,
    0x09, 0xA8, 0x9D, 0x04, 0x86, 0xF7, 0xA5, 0xBC, 0x1F, 0x9A, 0x78, 0xFC, 0x29, 0xB4, 0xDB, 0x54,
    0x3A, 0x1E, 0x83, 0x64, 0x34, 0xEA, 0x5C, 0x0C, 0x70, 0x9C, 0xE1, 0xDC, 0x80, 0x18, 0xC3, 0xD4,
```

Python list:
```python
L = [17, 57, 206, 175, 176, 37, 2, 160, 81, 11, 86, 237, 6, 15, 251, 130, 1, 145, 123, 25, 155, 250, 255, 232, 19, 214, 193, 217, 33, 115, 29, 77, 35, 51, 224, 172, 22, 164, 182, 53, 55, 45, 39, 163, 73, 203, 7, 233, 125, 187, 167, 147, 137, 63, 21, 209, 13, 244, 151, 74, 102, 221, 118, 95, 150, 241, 14, 229, 161, 44, 205, 107, 65, 122, 67, 186, 211, 240, 236, 144, 146, 85, 111, 192, 153, 113, 101, 106, 10, 97, 27, 68, 71, 99, 91, 184, 105, 177, 70, 226, 228, 149, 87, 189, 114, 169, 76, 119, 179, 183, 75, 127, 103, 133, 62, 185, 42, 173, 89, 143, 69, 197, 174, 178, 49, 46, 199, 239, 138, 135, 79, 181, 129, 171, 61, 36, 48, 38, 96, 253, 59, 78, 231, 158, 94, 210, 47, 40, 235, 166, 196, 215, 216, 64, 83, 213, 34, 32, 132, 191, 198, 80, 43, 140, 201, 162, 98, 238, 90, 170, 26, 249, 194, 254, 66, 204, 3, 82, 139, 8, 56, 152, 218, 108, 159, 0, 93, 16, 242, 222, 208, 207, 121, 104, 109, 136, 23, 227, 18, 246, 248, 126, 88, 200, 148, 72, 5, 223, 190, 142, 245, 116, 117, 202, 141, 60, 28, 50, 230, 124, 54, 110, 243, 20, 9, 168, 157, 4, 134, 247, 165, 188, 31, 154, 120, 252, 41, 180, 219, 84, 58, 30, 131, 100, 52, 234, 92, 12, 112, 156, 225, 220, 128, 24, 195, 212]
```

### `OpcodeDecodeTable` — RVA `0x7419500` (= Lookup + 0x100) (256 bytes)
hex:
```
b3b0c290015a847af1a0c823dd68564f49000208d5d28c6c9f11ce5e48ca1bf87f34b4600df7a34e9124fc76b7831fc6d854132b7ced74b8bccb50047d4266075318faae2928b6f48fe4c93a0e95cf16ab585b1e853beee22e92388a127e30f56e93a2bfb13294d00b20fd4d1dd63f06a86778ff511c2ad98e40e346a9106305d4ace5e64a9bcc4ba13c802641b2bb5da57b7071c417c0fe879cc3dc733665e88decd719576227a66b430377c1c7be612ceb89a4efe1226f553179db2dadf015d19e646af2f3e0eaf90ce7afc5829675aa9dfb4435e9d3bd886952ba095fdf25f63e81374c21de9a3d45475cdab96db50f8b140a3386cd979899a71a59392f72
```

por linhas (16/linha):
```
    0xB3, 0xB0, 0xC2, 0x90, 0x01, 0x5A, 0x84, 0x7A, 0xF1, 0xA0, 0xC8, 0x23, 0xDD, 0x68, 0x56, 0x4F,
    0x49, 0x00, 0x02, 0x08, 0xD5, 0xD2, 0x8C, 0x6C, 0x9F, 0x11, 0xCE, 0x5E, 0x48, 0xCA, 0x1B, 0xF8,
    0x7F, 0x34, 0xB4, 0x60, 0x0D, 0xF7, 0xA3, 0x4E, 0x91, 0x24, 0xFC, 0x76, 0xB7, 0x83, 0x1F, 0xC6,
    0xD8, 0x54, 0x13, 0x2B, 0x7C, 0xED, 0x74, 0xB8, 0xBC, 0xCB, 0x50, 0x04, 0x7D, 0x42, 0x66, 0x07,
    0x53, 0x18, 0xFA, 0xAE, 0x29, 0x28, 0xB6, 0xF4, 0x8F, 0xE4, 0xC9, 0x3A, 0x0E, 0x95, 0xCF, 0x16,
    0xAB, 0x58, 0x5B, 0x1E, 0x85, 0x3B, 0xEE, 0xE2, 0x2E, 0x92, 0x38, 0x8A, 0x12, 0x7E, 0x30, 0xF5,
    0x6E, 0x93, 0xA2, 0xBF, 0xB1, 0x32, 0x94, 0xD0, 0x0B, 0x20, 0xFD, 0x4D, 0x1D, 0xD6, 0x3F, 0x06,
    0xA8, 0x67, 0x78, 0xFF, 0x51, 0x1C, 0x2A, 0xD9, 0x8E, 0x40, 0xE3, 0x46, 0xA9, 0x10, 0x63, 0x05,
    0xD4, 0xAC, 0xE5, 0xE6, 0x4A, 0x9B, 0xCC, 0x4B, 0xA1, 0x3C, 0x80, 0x26, 0x41, 0xB2, 0xBB, 0x5D,
    0xA5, 0x7B, 0x70, 0x71, 0xC4, 0x17, 0xC0, 0xFE, 0x87, 0x9C, 0xC3, 0xDC, 0x73, 0x36, 0x65, 0xE8,
    0x8D, 0xEC, 0xD7, 0x19, 0x57, 0x62, 0x27, 0xA6, 0x6B, 0x43, 0x03, 0x77, 0xC1, 0xC7, 0xBE, 0x61,
    0x2C, 0xEB, 0x89, 0xA4, 0xEF, 0xE1, 0x22, 0x6F, 0x55, 0x31, 0x79, 0xDB, 0x2D, 0xAD, 0xF0, 0x15,
    0xD1, 0x9E, 0x64, 0x6A, 0xF2, 0xF3, 0xE0, 0xEA, 0xF9, 0x0C, 0xE7, 0xAF, 0xC5, 0x82, 0x96, 0x75,
    0xAA, 0x9D, 0xFB, 0x44, 0x35, 0xE9, 0xD3, 0xBD, 0x88, 0x69, 0x52, 0xBA, 0x09, 0x5F, 0xDF, 0x25,
    0xF6, 0x3E, 0x81, 0x37, 0x4C, 0x21, 0xDE, 0x9A, 0x3D, 0x45, 0x47, 0x5C, 0xDA, 0xB9, 0x6D, 0xB5,
    0x0F, 0x8B, 0x14, 0x0A, 0x33, 0x86, 0xCD, 0x97, 0x98, 0x99, 0xA7, 0x1A, 0x59, 0x39, 0x2F, 0x72,
```

Python list:
```python
D = [179, 176, 194, 144, 1, 90, 132, 122, 241, 160, 200, 35, 221, 104, 86, 79, 73, 0, 2, 8, 213, 210, 140, 108, 159, 17, 206, 94, 72, 202, 27, 248, 127, 52, 180, 96, 13, 247, 163, 78, 145, 36, 252, 118, 183, 131, 31, 198, 216, 84, 19, 43, 124, 237, 116, 184, 188, 203, 80, 4, 125, 66, 102, 7, 83, 24, 250, 174, 41, 40, 182, 244, 143, 228, 201, 58, 14, 149, 207, 22, 171, 88, 91, 30, 133, 59, 238, 226, 46, 146, 56, 138, 18, 126, 48, 245, 110, 147, 162, 191, 177, 50, 148, 208, 11, 32, 253, 77, 29, 214, 63, 6, 168, 103, 120, 255, 81, 28, 42, 217, 142, 64, 227, 70, 169, 16, 99, 5, 212, 172, 229, 230, 74, 155, 204, 75, 161, 60, 128, 38, 65, 178, 187, 93, 165, 123, 112, 113, 196, 23, 192, 254, 135, 156, 195, 220, 115, 54, 101, 232, 141, 236, 215, 25, 87, 98, 39, 166, 107, 67, 3, 119, 193, 199, 190, 97, 44, 235, 137, 164, 239, 225, 34, 111, 85, 49, 121, 219, 45, 173, 240, 21, 209, 158, 100, 106, 242, 243, 224, 234, 249, 12, 231, 175, 197, 130, 150, 117, 170, 157, 251, 68, 53, 233, 211, 189, 136, 105, 82, 186, 9, 95, 223, 37, 246, 62, 129, 55, 76, 33, 222, 154, 61, 69, 71, 92, 218, 185, 109, 181, 15, 139, 20, 10, 51, 134, 205, 151, 152, 153, 167, 26, 89, 57, 47, 114]
```

Primeiros 16 bytes de cada tabela (conferência rápida):
- `L[0:16] = [17, 57, 206, 175, 176, 37, 2, 160, 81, 11, 86, 237, 6, 15, 251, 130]`
- `D[0:16] = [179, 176, 194, 144, 1, 90, 132, 122, 241, 160, 200, 35, 221, 104, 86, 79]`

Ambas são **permutações** de `0..255` (verificado: `sorted(L)==sorted(D)==list(range(256))`).

---

## (b) Lei de codificação/decodificação derivada + prova aritmética

**A lei NÃO é `op*227` sozinho, nem `table[op]` sozinho — é a composição dos dois:**

```c
encoded_byte = OpcodeLookupTable[ (op * 227) & 0xFF ];   // ENCODE (compile -> bytecode do cliente)
op           = OpcodeDecodeTable[ encoded_byte ];        // DECODE (bytecode -> opcode real)
```

### Prova por medição (rodada sobre as tabelas dumpadas, 256/256):

| Teste | Resultado |
|---|---|
| `D[ L[(op*227)&0xFF] ] == op` para **todos** os 256 opcodes | **True** (256/256) |
| `D == inversa-de-enc` (permutação inversa de `op -> L[op*227]`) | **True** |
| `enc(dec(b)) == b` para os 256 bytes | **True** |
| `227 * 203 mod 256 == 1` (inverso multiplicativo) | `inv227 = 203` |
| `L` é identidade (`L[i]==i`)? | **False** (L[0]=17: refuta "tabela identidade") |
| `D` é identidade? | **False** |
| `L[i] == i*227 mod 256`? | **False** -> refuta a hipótese simples `encoded = op*227` |
| `D[i] == i*227 mod 256`? | **False** |

**Refutação explícita da hipótese do enunciado:** a hipótese `encoded = op*227 (mod 256)`
FALHA. Números que a refutam: para `op=0` a hipótese prevê `0`, mas o byte real de encode é
`L[(0*227)&0xFF] = L[0] = 17`. A multiplicação por 227 é apenas **o índice** dentro de
`OpcodeLookupTable`; falta a etapa de lookup. Idem, `D` não é `i*227` (isto é False).

Tabela de exemplos (`real op` -> índice `op*227 mod 256` -> byte codificado -> volta a `op`):

| real op | (op*227)&0xFF | encoded = L[idx] | decode D[encoded] |
|---:|---:|---:|---:|
| 0 | 0 | 17 | 0 |
| 1 | 227 | 4 | 1 |
| 2 | 198 | 18 | 2 |
| 3 | 169 | 170 | 3 |
| 7 | 53 | 63 | 7 |
| 8 | 24 | 19 | 8 |
| 48 | 144 | 94 | 48 |
| 50 | 86 | 101 | 50 |
| 248 | 232 | 31 | 248 |
| 255 | 29 | 115 | 255 |

### Snippet C copiável (encode + decode)

```c
/* Roblox Luau opcode encoder — build version-4ea8e85481e34f46
 * Tabelas medidas na memoria viva do cliente (RVA 0x7419400 / 0x7419500).
 * Aplica-se ao bytecode cru do Luau::compile ANTES de luau_load / luaVM_load.
 */
#include <stdint.h>
#include <stddef.h>

static const uint8_t OpcodeLookupTable[256] = {
    0x11, 0x39, 0xCE, 0xAF, 0xB0, 0x25, 0x02, 0xA0, 0x51, 0x0B, 0x56, 0xED, 0x06, 0x0F, 0xFB, 0x82,
    0x01, 0x91, 0x7B, 0x19, 0x9B, 0xFA, 0xFF, 0xE8, 0x13, 0xD6, 0xC1, 0xD9, 0x21, 0x73, 0x1D, 0x4D,
    0x23, 0x33, 0xE0, 0xAC, 0x16, 0xA4, 0xB6, 0x35, 0x37, 0x2D, 0x27, 0xA3, 0x49, 0xCB, 0x07, 0xE9,
    0x7D, 0xBB, 0xA7, 0x93, 0x89, 0x3F, 0x15, 0xD1, 0x0D, 0xF4, 0x97, 0x4A, 0x66, 0xDD, 0x76, 0x5F,
    0x96, 0xF1, 0x0E, 0xE5, 0xA1, 0x2C, 0xCD, 0x6B, 0x41, 0x7A, 0x43, 0xBA, 0xD3, 0xF0, 0xEC, 0x90,
    0x92, 0x55, 0x6F, 0xC0, 0x99, 0x71, 0x65, 0x6A, 0x0A, 0x61, 0x1B, 0x44, 0x47, 0x63, 0x5B, 0xB8,
    0x69, 0xB1, 0x46, 0xE2, 0xE4, 0x95, 0x57, 0xBD, 0x72, 0xA9, 0x4C, 0x77, 0xB3, 0xB7, 0x4B, 0x7F,
    0x67, 0x85, 0x3E, 0xB9, 0x2A, 0xAD, 0x59, 0x8F, 0x45, 0xC5, 0xAE, 0xB2, 0x31, 0x2E, 0xC7, 0xEF,
    0x8A, 0x87, 0x4F, 0xB5, 0x81, 0xAB, 0x3D, 0x24, 0x30, 0x26, 0x60, 0xFD, 0x3B, 0x4E, 0xE7, 0x9E,
    0x5E, 0xD2, 0x2F, 0x28, 0xEB, 0xA6, 0xC4, 0xD7, 0xD8, 0x40, 0x53, 0xD5, 0x22, 0x20, 0x84, 0xBF,
    0xC6, 0x50, 0x2B, 0x8C, 0xC9, 0xA2, 0x62, 0xEE, 0x5A, 0xAA, 0x1A, 0xF9, 0xC2, 0xFE, 0x42, 0xCC,
    0x03, 0x52, 0x8B, 0x08, 0x38, 0x98, 0xDA, 0x6C, 0x9F, 0x00, 0x5D, 0x10, 0xF2, 0xDE, 0xD0, 0xCF,
    0x79, 0x68, 0x6D, 0x88, 0x17, 0xE3, 0x12, 0xF6, 0xF8, 0x7E, 0x58, 0xC8, 0x94, 0x48, 0x05, 0xDF,
    0xBE, 0x8E, 0xF5, 0x74, 0x75, 0xCA, 0x8D, 0x3C, 0x1C, 0x32, 0xE6, 0x7C, 0x36, 0x6E, 0xF3, 0x14,
    0x09, 0xA8, 0x9D, 0x04, 0x86, 0xF7, 0xA5, 0xBC, 0x1F, 0x9A, 0x78, 0xFC, 0x29, 0xB4, 0xDB, 0x54,
    0x3A, 0x1E, 0x83, 0x64, 0x34, 0xEA, 0x5C, 0x0C, 0x70, 0x9C, 0xE1, 0xDC, 0x80, 0x18, 0xC3, 0xD4,
};

static const uint8_t OpcodeDecodeTable[256] = {
    0xB3, 0xB0, 0xC2, 0x90, 0x01, 0x5A, 0x84, 0x7A, 0xF1, 0xA0, 0xC8, 0x23, 0xDD, 0x68, 0x56, 0x4F,
    0x49, 0x00, 0x02, 0x08, 0xD5, 0xD2, 0x8C, 0x6C, 0x9F, 0x11, 0xCE, 0x5E, 0x48, 0xCA, 0x1B, 0xF8,
    0x7F, 0x34, 0xB4, 0x60, 0x0D, 0xF7, 0xA3, 0x4E, 0x91, 0x24, 0xFC, 0x76, 0xB7, 0x83, 0x1F, 0xC6,
    0xD8, 0x54, 0x13, 0x2B, 0x7C, 0xED, 0x74, 0xB8, 0xBC, 0xCB, 0x50, 0x04, 0x7D, 0x42, 0x66, 0x07,
    0x53, 0x18, 0xFA, 0xAE, 0x29, 0x28, 0xB6, 0xF4, 0x8F, 0xE4, 0xC9, 0x3A, 0x0E, 0x95, 0xCF, 0x16,
    0xAB, 0x58, 0x5B, 0x1E, 0x85, 0x3B, 0xEE, 0xE2, 0x2E, 0x92, 0x38, 0x8A, 0x12, 0x7E, 0x30, 0xF5,
    0x6E, 0x93, 0xA2, 0xBF, 0xB1, 0x32, 0x94, 0xD0, 0x0B, 0x20, 0xFD, 0x4D, 0x1D, 0xD6, 0x3F, 0x06,
    0xA8, 0x67, 0x78, 0xFF, 0x51, 0x1C, 0x2A, 0xD9, 0x8E, 0x40, 0xE3, 0x46, 0xA9, 0x10, 0x63, 0x05,
    0xD4, 0xAC, 0xE5, 0xE6, 0x4A, 0x9B, 0xCC, 0x4B, 0xA1, 0x3C, 0x80, 0x26, 0x41, 0xB2, 0xBB, 0x5D,
    0xA5, 0x7B, 0x70, 0x71, 0xC4, 0x17, 0xC0, 0xFE, 0x87, 0x9C, 0xC3, 0xDC, 0x73, 0x36, 0x65, 0xE8,
    0x8D, 0xEC, 0xD7, 0x19, 0x57, 0x62, 0x27, 0xA6, 0x6B, 0x43, 0x03, 0x77, 0xC1, 0xC7, 0xBE, 0x61,
    0x2C, 0xEB, 0x89, 0xA4, 0xEF, 0xE1, 0x22, 0x6F, 0x55, 0x31, 0x79, 0xDB, 0x2D, 0xAD, 0xF0, 0x15,
    0xD1, 0x9E, 0x64, 0x6A, 0xF2, 0xF3, 0xE0, 0xEA, 0xF9, 0x0C, 0xE7, 0xAF, 0xC5, 0x82, 0x96, 0x75,
    0xAA, 0x9D, 0xFB, 0x44, 0x35, 0xE9, 0xD3, 0xBD, 0x88, 0x69, 0x52, 0xBA, 0x09, 0x5F, 0xDF, 0x25,
    0xF6, 0x3E, 0x81, 0x37, 0x4C, 0x21, 0xDE, 0x9A, 0x3D, 0x45, 0x47, 0x5C, 0xDA, 0xB9, 0x6D, 0xB5,
    0x0F, 0x8B, 0x14, 0x0A, 0x33, 0x86, 0xCD, 0x97, 0x98, 0x99, 0xA7, 0x1A, 0x59, 0x39, 0x2F, 0x72,
};

static inline uint8_t hv2_encode_opcode(uint8_t real_op) {
    return OpcodeLookupTable[(uint8_t)(real_op * 227)];   /* *227 faz wrap em uint8 */
}

static inline uint8_t hv2_decode_opcode(uint8_t encoded) {
    return OpcodeDecodeTable[encoded];
}

/* Preencha com o getOpLength do Luau desta versao (enum LuauOpcode) — ver unknowns #4. */
extern size_t hv2_getOpLength(uint8_t real_op);

/* Encoder no estilo Luau::BytecodeEncoder::encode(uint32_t* data, size_t count). */
void hv2_encode_bytecode(uint32_t* data, size_t count) {
    for (size_t i = 0; i < count; ) {
        uint8_t op = (uint8_t)(data[i] & 0xFF);
        uint8_t encoded = hv2_encode_opcode(op);
        data[i] = (data[i] & 0xFFFFFF00u) | encoded;
        i += hv2_getOpLength(op);            /* avanca pela INSTRUCAO, nao 1 byte */
    }
}
```

Decodificação usada pelo cliente para validar: `op = OpcodeDecodeTable[encoded]`.

---

## (c) Fontes públicas (buscadas de verdade; URL + linhas citadas)

### C1. lfdyn/RobloxExecutor — `workspace/core/Execution/Execution.h` (branch `main`)
URL: https://github.com/lfdyn/RobloxExecutor/blob/main/workspace/core/Execution/Execution.h
RAW: https://raw.githubusercontent.com/lfdyn/RobloxExecutor/main/workspace/core/Execution/Execution.h

Linhas **13-26** (citação literal):
```cpp
class BytecodeEncoder : public Luau::BytecodeEncoder
{
	inline void
	encode( uint32_t* data, size_t count ) override
	{
		for ( auto i = 0; i < count; )
		{
			uint8_t Opcode = LUAU_INSN_OP( data[ i ] );
			const auto LookupTable = reinterpret_cast<BYTE*>( Update::LuaU::OpCodeLookupTable );
			uint8_t FinalOpcode = Opcode * 227;
			FinalOpcode = LookupTable[ FinalOpcode ];

			data[ i ] = ( FinalOpcode ) | ( data[ i ] & ~0xFF );
			i += Luau::getOpLength( static_cast<LuauOpcode>( Opcode ) );
		}
	}
};
```
Isto é **exatamente** a lei medida: `FinalOpcode = LookupTable[Opcode * 227]`.
O mesmo repo usa `Luau::compile(Source, Options, {}, &BytecodeEncoding)` e
`luau_load(Thread, Name, Bytecode.data(), Bytecode.size(), 0)` -> **bytecode cru já codificado**
direto no `luau_load`, **sem** RSB1.

Offset por-build no repo (confirma que a tabela é por-build):
`workspace/core/Roblox/Update.h:32` -> `const uintptr_t OpCodeLookupTable = volt( 0x6f7fc40 );`

### C2. xd3d9/roblox-internal — `execution.cpp` (branch `main`)
URL: https://github.com/xd3d9/roblox-internal/blob/main/execution.cpp
RAW: https://raw.githubusercontent.com/xd3d9/roblox-internal/main/execution.cpp

```cpp
class bytecode_encoder_t : public Luau::BytecodeEncoder {
    inline void encode(uint32_t* data, size_t count) override
    {
        for (auto i = 0u; i < count;)
        {
            auto& opcode = *reinterpret_cast<uint8_t*>(data + i);
            i += Luau::getOpLength(LuauOpcode(opcode));
            opcode *= 227;
        }
    }
};
```
```cpp
static const char kBytecodeMagic[4] = { 'R', 'S', 'B', '1' };
static const unsigned int kBytecodeHashSeed = 42;
static const unsigned int kBytecodeHashMultiplier = 41;
...
bytecode_encoder_t encoder;
std::string bytecode = Luau::compile(source, { 2, 1, 0 }, {}, &encoder);
std::string compressed_src = compress_bytecode(bytecode);
int status = rbx_luavmload(LuaState, &compressed_src, name, NULL);
```

### C3. peyton2065/Roblox-External — `src/execution/luau_wrapper.h`
URL: https://raw.githubusercontent.com/peyton2065/Roblox-External/main/src/execution/luau_wrapper.h
```cpp
// Key: Uses BytecodeEncoder that multiplies opcodes by 227.
// This is REQUIRED — Roblox's VM expects encrypted opcodes.
class BytecodeEncoder : public Luau::BytecodeEncoder {
  inline void encode(uint32_t data, size_t count) override {
    for (auto i = 0u; i < count;) {
      auto& opcode = reinterpret_cast<uint8_t>(data + i);
      i += Luau::getOpLength(LuauOpcode(opcode));
      opcode *= 227;
    }
  }
};
```

### C4. UnknownCheats — thread "Roblox executer"
URL: https://www.unknowncheats.me/forum/roblox/705413-roblox-executer.html
Citação: "(FOR LUAVM_LOAD) inside of the bytecode encoder you will need to encode your opcode by 227."

### C5. codexvsberserkerxylo/offsets (o dump por-build; fonte dos RVAs)
URL: https://github.com/codexvsberserkerxylo/offsets
- `guides/lua/OpcodeLookupTable.md`: "so currently `OpcodeLookupTable` is `unk_7419400` (`0x7419400`)"
  e "since you found `OpcodeLookupTable` just add `+100` ... you have `OpcodeDecodeTable`".
  -> confere com a medição: 0x7419400 e 0x7419500.
- `guides/miscellaneous/loadsafe.md`: descreve `loadsafe` = `luau_load` interno.
- `versions/version-4ea8e85481e34f46/offsets.hpp:492`: `const uintptr_t OpcodeLookupTable = REBASE(0x7419400);`

### C6. SecondNewtonLaw/RbxStu-V3 e RbxStu-V4 (branch `dev`) — CONTRAEXEMPLO
- RbxStu-V3 `StuLuau/ExecutionEngine.cpp:123-125`:
  ```cpp
  const auto bytecode = Luau::compile(executeRequest.szLuauCode, opts);
  if (luau_load(nL, "=RbxStuV3", bytecode.data(), bytecode.size(), 0) != LUA_OK) { ... }
  ```
- RbxStu-V4 `librbxstu/CompilerService.cpp` (`CompileLuau`): `return Luau::compile(szLuauCode.data(), compileOpts);`
- `Dependencies/Luau/Compiler/src/BytecodeBuilder.cpp:264`: `if (encoder) encoder->encode(insns.data(), insns.size());`

Ou seja: **RbxStu compila SEM passar `BytecodeEncoder`** (encoder == nullptr -> nao codifica).
Para isso carregar no cliente deles, o mapa de opcodes do cliente tem de ser identidade (ou
ser patchado). No NOSSO build o mapa NAO e identidade (`L[0]=17`), logo o caminho do
RbxStu **nao serve como esta** aqui — bate com o sintoma do projeto ("bytecode cru falha
silenciosamente"). RbxStu e **divergente** de C1-C4.

**Contagem:** 4 fontes diretas concordam com a codificacao por 227 (C1 lfdyn, C2 xd3d9,
C3 peyton2065, C4 unknowncheats); apenas C1 mostra a forma completa `mul + lookup`. C5 e o
dump por-build (RVAs, nao descreve a lei). C6 (RbxStu V3/V4) **nao codifica** -> contraexemplo.

---

## (d) Container: blob cru ou "RSB1"?

**Resposta: os dois existem, e correspondem a duas funcoes de load diferentes. Neste build o
caminho RSB1 existe e e o do `luaVM_load`; o `luau_load`/`loadsafe` consome o bytecode cru ja
codificado.**

Evidência medida neste build (read-only):
- O literal `52 53 42 31` = `"RSB1"` existe **dentro de código** em RVA `0x42c66bf`,
  imediatamente antes de `luaVM_load` (RVA `0x42c8020`). Bytes medidos:
  `... c7 00 52 53 42 31 ...` = `mov dword ptr [rax], 'RSB1'`, seguido de `mov [rax+4], ecx`
  (magic de 4 bytes + um `uint32`) — casa com `magic ++ u32 dataSize ++ payload`.
- O mesmo literal existe em dados em RVA `0x68cd6b4` (região: `... 14 00 00 00 52 53 42 31 00 ...`).
- `"bytecode version mismatch"` esta em RVA `0x7419604`, logo apos as duas tabelas (medido).

Interpretacao:
- **`luaVM_load` (RVA 0x42c8020)** = entrada de alto nivel; o container **RSB1** e formatado/
  parseado nessa vizinhanca. C2 (xd3d9) passa RSB1 comprimido (zstd) e ofuscado (XOR por
  XXH32) para `luaVM_load`.
- **`luau_load`/`loadsafe` (RVA 0x2691bd0)** = deserializador interno; recebe o **blob cru ja
  codificado** (sem RSB1). C1 (lfdyn) passa o bytecode codificado direto nesse caminho.

A codificacao de opcodes (`*227` + lookup) e **ortogonal** ao container: acontece sobre o
bytecode do Luau, antes de qualquer wrapper. Independentemente do caminho, os bytes de opcode
precisam da lei do item (b).

---

## (e) Desconhecidos / nao provado

1. **Nao observei** o interpretador em runtime escolhendo tabela; a prova de que `D` e a
   inversa de `enc` e numerica (256/256) e auto-consistente com C1, mas nao vi `luau_execute`
   decodificando ao vivo.
2. **RSB1 payload**: confirmei o magic `"RSB1"` em codigo/dados. NAO confirmei por medicao se
   este build exige **zstd** e/ou a **ofuscacao XOR por XXH32** do C2 — isso e citado, nao medido.
3. **Qual caminho o alvo exige** entre `luau_load` (cru) e `luaVM_load` (RSB1) nao foi decidido
   por execucao (restricao read-only: nao injetei/chamei nada). Ambas as assinaturas existem.
4. **`getOpLength`**: o snippet usa o opcode **real** (pre-codificacao), conforme C1/C2/C3. O
   mapa real->length desta versao nao foi re-derivado aqui (depende da enum LuauOpcode do Luau).
5. **RbxStu (C6)**: nao localizei, nos arquivos baixados, o patch de tabela que explique como o
   bytecode nao-codificado deles carrega; pode estar em arquivo nao baixado. Divergencia aberta.
6. `L`/`D` sao **por-build** (C5 e `Update.h` do C1 usam offsets diferentes); NAO reaproveitar
   estas tabelas em outro `version-*`.

---

### TL;DR

- **Lei (provada por medicao, 256/256):** `encoded = OpcodeLookupTable[(op*227) & 0xFF]`;
  `op = OpcodeDecodeTable[encoded]`, com `OpcodeLookupTable` @ RVA `0x7419400` e
  `OpcodeDecodeTable` @ RVA `0x7419500` deste build.
- **`op*227` sozinho esta REFUTADO** (op=0 daria 0; real e 17). `227` e apenas o indice.
- **Container:** `luaVM_load` (0x42c8020) usa o wrapper **RSB1** (magic `"RSB1"` medido em codigo
  em 0x42c66bf); `luau_load`/`loadsafe` (0x2691bd0) usa bytecode **cru ja codificado**.
