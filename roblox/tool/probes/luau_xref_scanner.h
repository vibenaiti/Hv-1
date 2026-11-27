// luau_xref_scanner.h — resolucao de funcoes do Luau por XREF DIRECIONAL a partir de ancora medida.
//
// Por que XREF e nao pattern: medido nesta sessao (xref_probe.py + xref_graph.py, cliente vivo)
//   - prologos genericos repetem: 517.327 bytes E8 na .text inteira, 16001 deles na janela
//     0x2600000..0x2800000 -> casar prologue nunca identifica funcao;
//   - a .text desta build tem 0x66167DC bytes (~107 MB), nao 38-40 MB como a diretiva supunha:
//     a ancora luaD_rawrunprotected esta' em 0x266A440, mas a janela de 2 MB em volta dela
//     contem apenas 12 dos 43 call sites que existem na .text inteira. Varrer 2 MB perderia 31.
// Portanto: (1) varre a .text INTEIRA, (2) conta os E8 rel32 que decodificam para a ancora,
// (3) acha o INICIO de cada funcao chamadora pela convencao de padding int3 do compilador,
// (4) monta o grafo de nivel 2 (quem chama cada chamadora), (5) classifica por estrutura.
// Tudo o que sai daqui e' medido no processo vivo; quando a evidencia nao fecha, o campo fica 0
// e o verdict diz exatamente qual gate falhou e com que numero.
#pragma once
#include <windows.h>

#define XS_MAX_SITES 128
#define XS_MAX_NODES 32

struct XsNode {
    unsigned long long func_rva;   // inicio da funcao chamadora
    unsigned long long call_rva;   // RVA do `call luaD_rawrunprotected` dentro dela
    int sites;                     // quantos call sites para rawrun dentro desta funcao
    int callers_l2;                // funcoes que chamam esta (grafo nivel 2)
    unsigned long long caller_l2[4];
    // --- classificacao estrutural (cada flag e' um byte lido, nao uma suposicao) ---
    int api_checkstack;            // `cmp reg,0x1f40` antes do call  -> camada de API (lapi.cpp)
    int status_check;              // `test eax,eax` nas 6 instrucoes depois do call
    int store_arg_nresults;        // `mov dword [rsp+X], <reg32>` antes do call (nresults vem de arg)
    int pfunc_const;               // instrucao imediatamente antes do call e' `lea rdx,[rip+d]`
    int reads_L_errfunc;           // toca L+0x30..L+0x48 (errfunc/allowhook) antes do call
    int score;                     // ranking derivado das flags (para ordenar, nao para decidir)
};

struct XsReport {
    unsigned long long base;
    unsigned long long text_rva, text_size;      // da secao .text lida do PE VIVO
    unsigned long long scanned;                  // bytes efetivamente legiveis
    unsigned long long scan_ms;
    unsigned long long rawrun_va, throw_va;
    int e8_total;                                // bytes 0xE8 na .text (candidatos brutos)
    int sites;                                   // E8 rel32 que resolvem para rawrun
    int nodes;
    int edges_l2;
    XsNode list[XS_MAX_NODES];
    unsigned long long luaD_pcall_rva;           // 0 = nao ha no separado (inlined) - medido
    unsigned long long lua_pcall_rva;            // 0 = gate nao fechou
    unsigned long long protectedparser_rva;      // chamadora que monta struct na pilha e passa Pfunc
    int rawrun_selftest_ok;                      // bytes da ancora conferem com a AOB de campo
    char verdict[256];
};

// pid/module: alvo. Nao abre nada com PROCESS_ALL_ACCESS: so' QUERY|VM_READ.
int luau_xref_scan(DWORD pid, const char* module, XsReport* out);