// state_fingerprinter.h — distingue "sem VM" de "layout de cabeçalho diferente" quando a
// reconstrução do `gt` falha, com métricas medidas (não com rótulo).
//
// Três métricas, todas contadas na varredura real:
//   needle_hits      ocorrências dos BYTES da string de âncora (ex.: "typeof")
//   layout_counts    quantos candidatos casaram com cada um dos 8 layouts de cabeçalho de TString
//   valid_tstrings   TStrings válidos (tag + comprimento + bytes conferidos por leitura)
//
// Interpretação (refinada por medição — ver P1.12 §4): `needle_hits > 0` NÃO prova que existe VM,
// porque literais C++ do parser e source JavaScript do WebView2 contêm a mesma palavra. O
// discriminador primário é o DataModel (`bootstrap_wait.dm_present`):
//   gt_ok                                          -> OK
//   state_valido (lua_State medido) e sem ancora   -> VM_SEM_ANCORA   (medido: VM viva em
//        bootstrapping do 0.747 — o ambiente global ainda não registrou "typeof") -> ABORTA
//   state_valido e COM ancora (gt não pedido)      -> VM_COM_ANCORA   (informativo: seguir)
//   !dm_present                                    -> NO_VM
//   dm_present && valid_tstrings == 0              -> GT_LAYOUT      (ambiente existe, cabeçalho mudou)
//   dm_present && valid_tstrings > 0 && !gt_ok     -> RECONSTRUCTION_ERROR
#pragma once
#include <windows.h>
#include "content_anchor_scanner.h"

#define SF_MAX_LAYOUT 8

struct SfReport {
    const char* needle;
    unsigned long long needle_hits;
    int n_layout;
    int layout_counts[SF_MAX_LAYOUT];
    int layout_matches_total;
    int valid_tstrings;
    // segunda âncora (confirmação de "sem VM"): mesma medida, outra palavra
    const char* needle2;
    unsigned long long needle2_hits;
    int needle2_valid_tstrings;
    int dm_present;
    int gt_ok;
    int state_valid;             // 1 = havia lua_State validado (por RVA do chamador ou reconstrução)
    int ca_ran;                  // 1 = o fingerprinter rodou a varredura (ca == NULL)
    unsigned long long ms;
    char diagnosis[24];          // OK | VM_COM_ANCORA | VM_SEM_ANCORA | NO_VM | GT_LAYOUT | RECONSTRUCTION_ERROR
    int  abort;                  // 1 = o veredito manda abortar o pipeline
    char note[256];
};

// ca == NULL: roda a varredura da âncora primária (needle1; NULL -> "typeof") e, quando preciso,
// da segunda âncora (needle2; NULL -> "print"). needle1 configurável existe para exercitar o
// classificador (VM_SEM_ANCORA) com uma palavra que comprovadamente não tem TString.
int sf_diagnose(DWORD pid, const char* module, const CaReport* ca, const char* needle1,
                const char* needle2, int dm_present, int gt_ok, int state_valid, SfReport* out);