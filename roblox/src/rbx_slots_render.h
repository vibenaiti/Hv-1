// rbx_slots_render.h — v1.59: renderer GENERICO da arvore de slots host-side para um HDC (memoria ou overlay).
//
// Fonte de verdade: o BrSlot (heap do host), nao o cliente. Desenha o que o script criou — fundo, borda
// (UIStroke/Color), canto (UICorner aproximado), texto (TextLabel/TextButton) e visibilidade — em ordem de
// profundidade (pai antes de filho). UIListLayout/UIPadding sao tratados como posicionamento sequencial quando
// o filho nao tem Position propria (medido: a biblioteca do dono posiciona por layout em varias abas).
#pragma once
#include <windows.h>

struct RenderStats {
    int    nodes;       // slots desenhados
    int    classes;     // classes distintas desenhadas
    int    skipped;     // invisiveis/sem rect
    double us;          // custo do passe (QPC), em microssegundos
    int    w, h;        // alvo
};

// Desenha a arvore no HDC dado. Devolve o numero de nos desenhados (ou -1 em erro).
int slots_render(HDC dc, int w, int h, RenderStats* out);