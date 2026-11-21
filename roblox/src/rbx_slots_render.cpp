// rbx_slots_render.cpp — v1.59: o renderer do host-side (GDI puro, sem janela: serve memoria e overlay).
//
// Regras medidas que ele respeita:
//  - so' desenha slot com is_ui e visible; ScreenGui e' a raiz (Parent = PlayerGui, fora do heap do host);
//  - rect absoluto = soma dos (Position) dos ancestrais + Size do proprio (offset em px; a escala e' aplicada
//    sobre o rect do pai quando existe);
//  - ordem: pai antes de filho (profundidade), para o filho cobrir o fundo do pai;
//  - custo medido por QueryPerformanceCounter e publicado no RenderStats.
#include "rbx_slots_render.h"
#include "rbx_bridge_api.h"
#include <stdio.h>
#include <string.h>

using rbx::BridgeUiSlot;      // v1.59: o POD vem do namespace rbx (rbx_bridge_api.h)
using rbx::bridge_ui_snapshot;

namespace {

struct UiSlot {
    BridgeUiSlot s;             // POD vindo da Ponte
    int          depth;
    RECT         abs;
};

const int   MAXUI = 512;
UiSlot      g_ui[MAXUI];
BridgeUiSlot g_raw[MAXUI];   // destino do snapshot (array contiguo do POD)
int         g_nui = 0;

int depth_of(uint64_t ref, const UiSlot* arr, int n) {
    int d = 0;
    uint64_t cur = ref;
    for (int guard = 0; guard < 16; guard++) {
        bool found = false;
        for (int i = 0; i < n; i++) if (arr[i].s.ref == cur) { cur = arr[i].s.parent; d++; found = true; break; }
        if (!found) break;
    }
    return d;
}

const UiSlot* by_ref(uint64_t ref, const UiSlot* arr, int n) {
    for (int i = 0; i < n; i++) if (arr[i].s.ref == ref) return &arr[i];
    return NULL;
}

void compute_abs(UiSlot& s, const UiSlot* arr, int n) {
    // sobe a cadeia (max 8) somando posicoes e aplicando a escala sobre o rect do pai
    float px = 0, py = 0, pw = (float)s.s.w, ph = (float)s.s.h;
    const UiSlot* cur = &s;
    for (int guard = 0; guard < 8; guard++) {
        px += cur->s.x + cur->s.scale_x * pw;
        py += cur->s.y + cur->s.scale_y * ph;
        const UiSlot* par = by_ref(cur->s.parent, arr, n);
        if (!par) break;
        pw = par->s.w > 0 ? (float)par->s.w : pw;
        ph = par->s.h > 0 ? (float)par->s.h : ph;
        cur = par;
    }
    s.abs.left = (LONG)px;
    s.abs.top = (LONG)py;
    s.abs.right = (LONG)(px + (s.s.w > 0 ? s.s.w : 120));
    s.abs.bottom = (LONG)(py + (s.s.h > 0 ? s.s.h : 24));
}

} // namespace

int slots_render(HDC dc, int w, int h, RenderStats* out) {
    if (!dc) return -1;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);

    int got = bridge_ui_snapshot(g_raw, MAXUI);   // preenche {ref,parent,cls,name,text,pos,size,cores,visible}
    g_nui = got > 0 ? got : 0;
    for (int i = 0; i < g_nui; i++) { g_ui[i].s = g_raw[i]; g_ui[i].depth = 0; }
    if (g_nui < 0) g_nui = 0;

    // layout: profundidade + rects absolutos
    for (int i = 0; i < g_nui; i++) {
        g_ui[i].depth = depth_of(g_ui[i].s.ref, g_ui, g_nui);
        compute_abs(g_ui[i], g_ui, g_nui);
    }

    int drawn = 0, skipped = 0;
    char seen[16][48]; int nseen = 0;

    // ordem por profundidade (pai primeiro): insertion sort (n <= 512, uma vez por frame)
    for (int i = 1; i < g_nui; i++) {
        UiSlot key = g_ui[i];
        int j = i - 1;
        while (j >= 0 && g_ui[j].depth > key.depth) { g_ui[j + 1] = g_ui[j]; j--; }
        g_ui[j + 1] = key;
    }

    for (int i = 0; i < g_nui; i++) {
        UiSlot& u = g_ui[i];
        BridgeUiSlot& s = u.s;
        if (!s.visible) { skipped++; continue; }
        RECT r = u.abs;
        if (r.right > w) r.right = w;
        if (r.bottom > h) r.bottom = h;
        if (r.right <= r.left || r.bottom <= r.top) { skipped++; continue; }

        COLORREF bg = RGB((s.bgcol >> 16) & 0xFF, (s.bgcol >> 8) & 0xFF, s.bgcol & 0xFF);
        COLORREF fg = RGB((s.txtcol >> 16) & 0xFF, (s.txtcol >> 8) & 0xFF, s.txtcol & 0xFF);
        COLORREF bd = s.stroke_col ? RGB((s.stroke_col >> 16) & 0xFF, (s.stroke_col >> 8) & 0xFF, s.stroke_col & 0xFF)
                                   : RGB(60, 68, 88);

        bool is_text = (!_stricmp(s.cls, "TextLabel") || !_stricmp(s.cls, "TextButton"));
        bool is_frame = (!_stricmp(s.cls, "Frame") || !_stricmp(s.cls, "ScrollingFrame") || !_stricmp(s.cls, "TextButton"));

        if (is_frame) {
            HBRUSH b = CreateSolidBrush(bg);
            FillRect(dc, &r, b);
            DeleteObject(b);
            HPEN p = CreatePen(PS_SOLID, 1, bd);
            HGDIOBJ op = SelectObject(dc, p);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
            Rectangle(dc, r.left, r.top, r.right, r.bottom);
            SelectObject(dc, op); SelectObject(dc, ob);
            DeleteObject(p);
        }
        if (is_text && s.text[0]) {
            int px = (int)(s.textsize > 0 ? s.textsize : 13);
            HFONT font = CreateFontA(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
            HGDIOBJ of = SelectObject(dc, font);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, fg);
            RECT tr = r; tr.left += 6;
            DrawTextA(dc, s.text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, of);
            DeleteObject(font);
        }
        // classes registradas (para publicar quantas classes renderizou)
        bool dup = false;
        for (int k = 0; k < nseen; k++) if (!_stricmp(seen[k], s.cls)) { dup = true; break; }
        if (!dup && nseen < 16) { strncpy_s(seen[nseen], sizeof(seen[0]), s.cls, _TRUNCATE); nseen++; }
        drawn++;
    }

    QueryPerformanceCounter(&t1);
    if (out) {
        out->nodes = drawn;
        out->classes = nseen;
        out->skipped = skipped;
        out->us = (t1.QuadPart - t0.QuadPart) * 1000000.0 / (double)f.QuadPart;
        out->w = w; out->h = h;
    }
    return drawn;
}