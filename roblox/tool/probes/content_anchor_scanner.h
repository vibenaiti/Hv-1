// content_anchor_scanner.h — acha um TString pelo CONTEÚDO da string (âncora que não depende de
// offset nenhum de tabela nem de estado).
//
// Por que existe: na build 0.746 as heurísticas por offset (tt do lua_State, gt em L+0x78,
// lsizenode em 0x05) deram 0 confirmações em 2,9M candidatos. A string é a única coisa que não
// muda com o layout: ela está lá, byte a byte. O scanner varre a memória procurando os BYTES da
// string e, em volta de cada ocorrência, testa 4 posições de cabeçalho do TString × 3 posições de
// comprimento — e conta qual combinação realmente casa. O layout sai MEDIDO, não assumido.
#pragma once
#include <windows.h>

#define CA_MAX_LAYOUT 8
#define CA_MAX_ANCHOR 8

struct CaLayout {
    unsigned int data_off;      // offset dos bytes da string dentro do TString
    unsigned int len_off;       // offset do comprimento
    int len_is_dword;
    unsigned int tt_off;        // offset da tag
    int tt_value;               // valor da tag esperado (5 = string)
    int matches;                // quantas ocorrências casaram com ESTE layout
};

struct CaAnchor {
    unsigned long long ts;      // endereço do TString
    unsigned long long data;    // endereço dos bytes
    int layout;                 // índice do layout que casou
};

struct CaReport {
    const char* needle;
    unsigned long long raw_hits;    // ocorrências dos bytes da string na memória legível
    int n_layout;
    CaLayout lay[CA_MAX_LAYOUT];
    int n_anchor;
    CaAnchor a[CA_MAX_ANCHOR];
    unsigned long long scanned, ms;
    char verdict[192];
};

// Varre a memória do alvo procurando `needle`. Preenche até CA_MAX_ANCHOR TStrings válidos.
int ca_scan(DWORD pid, const char* needle, CaReport* out);

// Verifica se um endereço é um TString de fato, com o layout dado (leitura real).
int ca_check_tstring(HANDLE hp, unsigned long long ts, const CaLayout* lay, const char* needle);