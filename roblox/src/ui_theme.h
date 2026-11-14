// ui_theme.h — tokens visuais do padrao NULL/VISION (medidos em nullsignal_secret/MainForm.cs).
// Copiado literalmente para o executor manter a mesma integridade visual.
#pragma once

#include <windows.h>
#include <string.h>

namespace theme {

// paleta (mesmos valores do Null/Vision)
static const COLORREF Back        = RGB(15, 17, 19);
static const COLORREF PanelBack   = RGB(23, 26, 29);
static const COLORREF Sidebar     = RGB(18, 20, 22);
static const COLORREF Accent      = RGB(9, 220, 126);
static const COLORREF AccentDim   = RGB(6, 150, 86);
static const COLORREF Muted       = RGB(132, 137, 143);
static const COLORREF Warn        = RGB(255, 166, 48);
static const COLORREF Sep         = RGB(40, 44, 48);
static const COLORREF SelBack     = RGB(32, 70, 55);
static const COLORREF Copyright   = RGB(100, 104, 108);
static const COLORREF TextDim     = RGB(170, 175, 180);

// fontes do padrão: Segoe UI para texto, Consolas para codigo/status
struct Fonts {
    HFONT h1;       // 21 bold  - titulo
    HFONT h2;       // 12 bold  - subtitulo/secao
    HFONT body;     // 9        - corpo
    HFONT body_b;   // 8 bold   - status
    HFONT chip;     // 7 bold   - labels/sidebar
    HFONT mono;     // 9 mono   - editor
    HFONT mono_s;   // 8 mono   - log
    HFONT glyph;    // 16       - botoes de janela
};

inline void load(Fonts* f) {
    f->h1     = CreateFontA(-28, 0, 0, 0, FW_BOLD,     0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->h2     = CreateFontA(-16, 0, 0, 0, FW_BOLD,     0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->body   = CreateFontA(-12, 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->body_b = CreateFontA(-12, 0, 0, 0, FW_BOLD,     0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->chip   = CreateFontA(-11, 0, 0, 0, FW_BOLD,     0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    f->mono   = CreateFontA(-13, 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_MODERN, "Consolas");
    f->mono_s = CreateFontA(-12, 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_MODERN, "Consolas");
    f->glyph  = CreateFontA(-17, 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
}

// texto simples com fonte/cor atuais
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

// barra de acento (detalhe do padrao: linha fina marcando secao ativa)
inline void accent_bar(HDC dc, int x, int y, int h, COLORREF c) {
    RECT r = { x, y, x + 3, y + h };
    fill(dc, r, c);
}

} // namespace theme
