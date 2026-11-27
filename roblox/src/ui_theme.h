// ui_theme.h — tokens visuais do NULL SIGNAL (medidos no print de referencia, 620x431).
// A referencia visual do produto e' o Null; nada aqui deriva de outro produto anterior.
#pragma once

#include <windows.h>
#include <string.h>

namespace theme {

// --- paleta medida (hex do print -> RGB) ---
static const COLORREF Back        = RGB(11, 13, 18);     // #0b0d12 fundo da janela
static const COLORREF PanelBack   = RGB(19, 23, 31);     // #13171f cartoes
static const COLORREF PanelAlt    = RGB(25, 29, 40);     // #191d28 superficie ativa
static const COLORREF Border      = RGB(47, 56, 73);     // #2f3849 borda forte
static const COLORREF BorderSoft  = RGB(39, 47, 65);     // #272f41 borda suave
static const COLORREF Accent      = RGB(116, 136, 207);  // #7488cf CTA indigo
static const COLORREF AccentHi    = RGB(140, 158, 222);  // hover do CTA
static const COLORREF Ok          = RGB(89, 186, 141);   // #59ba8d online/ok
static const COLORREF Warn        = RGB(255, 166, 48);   // alerta
static const COLORREF Text        = RGB(235, 239, 246);  // #ebeff6 texto principal
static const COLORREF Muted       = RGB(139, 147, 167);  // texto secundario
static const COLORREF Foot        = RGB(96, 103, 120);   // rodape

struct Fonts {
    HFONT h1;       // 20 bold  - titulo de cartao
    HFONT h2;       // 13 bold  - secoes/labels
    HFONT body;     // 10       - corpo
    HFONT body_b;   // 10 bold  - valores
    HFONT chip;     // 8 bold   - pills/tabs
    HFONT mono;     // 10 mono  - editor
    HFONT mono_s;   // 9 mono   - log
    HFONT glyph;    // 16       - icones de janela
};

inline void load(Fonts* f) {
    f->h1     = CreateFontA(-26, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->h2     = CreateFontA(-17, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->body   = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->body_b = CreateFontA(-13, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->chip   = CreateFontA(-11, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->mono   = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_MODERN, "Consolas");
    f->mono_s = CreateFontA(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_MODERN, "Consolas");
    f->glyph  = CreateFontA(-17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
}

inline void fill(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

inline void frame(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FrameRect(dc, &r, b);
    DeleteObject(b);
}

// cartao com cantos arredondados e borda de 1 px
inline void card(HDC dc, RECT r, COLORREF bg, COLORREF border, int radius = 12) {
    HBRUSH b = CreateSolidBrush(bg);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

// pill (aba/botao)
inline void pill(HDC dc, RECT r, COLORREF bg, COLORREF border, int radius = 18) {
    HBRUSH b = CreateSolidBrush(bg);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

inline void text(HDC dc, int x, int y, const char* s, COLORREF c, bool right = false, int rightEdge = 0) {
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    if (right) {
        SIZE sz;
        GetTextExtentPoint32A(dc, s, (int)strlen(s), &sz);
        TextOutA(dc, rightEdge - sz.cx, y, s, (int)strlen(s));
    } else {
        TextOutA(dc, x, y, s, (int)strlen(s));
    }
}

inline void text_c(HDC dc, RECT r, const char* s, COLORREF c) {
    SIZE sz;
    SetBkMode(dc, TRANSPARENT);
    GetTextExtentPoint32A(dc, s, (int)strlen(s), &sz);
    text(dc, r.left + (r.right - r.left - sz.cx) / 2, r.top + (r.bottom - r.top - sz.cy) / 2, s, c);
}

inline void dot(HDC dc, int x, int y, int d, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    HPEN p = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Ellipse(dc, x, y, x + d, y + d);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

} // namespace theme