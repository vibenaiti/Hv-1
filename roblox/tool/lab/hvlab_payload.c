// hvlab_payload.c — payload compilado (nao hand-asm) para o E1: roda DENTRO do cliente a partir
// do carrier em win32u .data. Sem chamadas, sem globais, sem CRT: seguro para copiar como blob.
// LCG de 64 passos; escreve o resultado no slot e o devolve em RAX. A/Python conferem o valor.
__declspec(dllexport) unsigned long long HvPayload(unsigned long long *slot, unsigned long long seed) {
    unsigned long long x = seed;
    int i;
    for (i = 0; i < 64; i++) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
    }
    if (slot) *slot = x;
    return x;
}