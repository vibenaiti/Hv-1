// ui_panel.inc — painel do executor no padrao visual NULL/VISION.
// Incluido por mo-rbx-ui.cpp depois de ui_pipe.inc (usa ui_queue_exec).
// Layout: sidebar 102 | header 72 | conteudo | footer 66, janela sem borda arrastavel.
#include "ui_theme.h"
#include <windowsx.h>
#include <uxtheme.h>
#pragma comment(lib, "uxtheme.lib")

#define PW 780
#define PH 620
#define P_SB  102
#define P_HDR 72
#define P_CX  121
#define P_CY  83
#define P_CW  (PW - P_CX - 20)
#define P_CH  (PH - P_CY - 66 - 20)

#define P_TAB_EDITOR  0
#define P_TAB_SCRIPTS 1
#define P_TAB_INFO    2

#define ID_EXEC       1001
#define ID_CLEAR      1002
#define ID_LOAD       1003
#define ID_SAVE       1004
#define ID_RUN        1005
#define ID_REFRESH    1006
#define ID_RUNURL     1007
#define ID_MIN        1008
#define ID_HIDEPANEL  1009
#define ID_EDITCTL    1100
#define ID_OUTCTL     1101
#define ID_LISTCTL    1102
#define ID_URLCTL     1103

static theme::Fonts g_fonts;
static LRESULT CALLBACK PanelProc(HWND w, UINT m, WPARAM wp, LPARAM lp);
static int  g_hoverTab = -1;
static int  g_btnHot = -1;
static char g_info_lines[16][220];
static char g_footer1[160] = {0};
static char g_footer2[220] = {0};

static const char* TAB_NAMES[3] = { "EXECUTOR", "SCRIPTS", "INFO" };

// ---------------------------------------------------------------- util
// O editor e' controle Unicode; o resto do produto fala UTF-8 (bytes para o Luau).
static void u8_to_u16(const char* s, wchar_t* out, int outn) {
    out[0] = 0;
    if (!s || !*s) return;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, outn);
}

static void u16_to_u8(const wchar_t* s, char* out, int outn) {
    out[0] = 0;
    if (!s || !*s) return;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out, outn, NULL, NULL);
}

static void panel_mkfile(const char* dir, const char* name, char* out, int outsz) {
    _snprintf_s(out, outsz, _TRUNCATE, "%s\\%s", dir, name);
}

static void panel_list_scripts(void) {
    if (!g_list) return;
    SendMessageA(g_list, LB_RESETCONTENT, 0, 0);
    char pattern[MAX_PATH];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", RBX_SCRIPTS_ROOT);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const char* dot = strrchr(fd.cFileName, '.');
        if (!dot) continue;
        if (_stricmp(dot, ".lua") && _stricmp(dot, ".luau")) continue;
        SendMessageA(g_list, LB_ADDSTRING, 0, (LPARAM)fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void panel_editor_text(char* out, int outsz) {
    out[0] = 0;
    if (!g_edit) return;
    int len = GetWindowTextLengthW(g_edit);
    if (len <= 0) return;
    wchar_t* w = (wchar_t*)malloc((size_t)(len + 1) * sizeof(wchar_t));
    if (!w) return;
    GetWindowTextW(g_edit, w, len + 1);
    u16_to_u8(w, out, outsz);
    free(w);
}

static void panel_exec_from_editor(void) {
    static char code[1 << 16];
    panel_editor_text(code, sizeof(code));
    if (!code[0]) { logline("[exec] editor vazio"); g_logdirty = 1; return; }
    // persiste o script do usuario (mesmo comportamento do 1.0)
    CreateDirectoryA(RBX_SCRIPTS_ROOT, NULL);
    char path[MAX_PATH];
    panel_mkfile(RBX_SCRIPTS_ROOT, "main.lua", path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD wr = 0; WriteFile(f, code, (DWORD)strlen(code), &wr, NULL); CloseHandle(f); }
    char msg[96];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[exec] %u bytes (editor)", (unsigned)strlen(code));
    logline(msg);
    g_logdirty = 1;
    ui_queue_exec(code, "editor");
}

static void panel_run_file(void) {
    if (!g_list) return;
    int sel = (int)SendMessageA(g_list, LB_GETCURSEL, 0, 0);
    if (sel < 0) { logline("[exec] selecione um script na lista"); g_logdirty = 1; return; }
    char name[MAX_PATH] = {0};
    SendMessageA(g_list, LB_GETTEXT, (WPARAM)sel, (LPARAM)name);
    char path[MAX_PATH];
    panel_mkfile(RBX_SCRIPTS_ROOT, name, path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { logline("[exec] nao abriu o arquivo"); g_logdirty = 1; return; }
    DWORD sz = GetFileSize(f, NULL);
    char* buf = (char*)malloc(sz + 1);
    DWORD rd = 0;
    ReadFile(f, buf, sz, &rd, NULL);
    buf[rd] = 0;
    CloseHandle(f);
    char msg[MAX_PATH + 32];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[exec] %s (%lu bytes)", name, (unsigned long)rd);
    logline(msg);
    g_logdirty = 1;
    ui_queue_exec(buf, name);
    free(buf);
}

static void panel_run_url(void) {
    if (!g_url) return;
    char url[1024] = {0};
    GetWindowTextA(g_url, url, sizeof(url) - 1);
    if (!url[0]) { logline("[exec] informe uma URL"); g_logdirty = 1; return; }
    size_t n = strlen(url) + 220;
    char* snippet = (char*)malloc(n);
    _snprintf_s(snippet, n, _TRUNCATE,
        "local __s = game:HttpGet(\"%s\")\nlocal __f = loadstring(__s)\n"
        "if not __f then return print(\"[exec] payload nao compilou\") end\n__f()", url);
    logline("[exec] url");
    g_logdirty = 1;
    ui_queue_exec(snippet, "url");
    free(snippet);
}

static void panel_save_as(void) {
    static char code[1 << 16];
    panel_editor_text(code, sizeof(code));
    char name[128] = "script.lua";
    if (g_url) { char t[128] = {0}; GetWindowTextA(g_url, t, sizeof(t) - 1); }
    _snprintf_s(name, sizeof(name), _TRUNCATE, "main.lua");
    char path[MAX_PATH];
    panel_mkfile(RBX_SCRIPTS_ROOT, name, path, sizeof(path));
    CreateDirectoryA(RBX_SCRIPTS_ROOT, NULL);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { logline("[fs] falha ao salvar"); g_logdirty = 1; return; }
    DWORD wr = 0;
    WriteFile(f, code, (DWORD)strlen(code), &wr, NULL);
    CloseHandle(f);
    char msg[160];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[fs] salvo em %s (%u bytes)", path, (unsigned)strlen(code));
    logline(msg);
    g_logdirty = 1;
    panel_list_scripts();
}

static void panel_load_main(void) {
    char path[MAX_PATH];
    panel_mkfile(RBX_SCRIPTS_ROOT, "main.lua", path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(f, NULL);
    if (sz > 0 && sz < (1 << 16)) {
        char* buf = (char*)malloc(sz + 1);
        DWORD rd = 0;
        ReadFile(f, buf, sz, &rd, NULL);
        buf[rd] = 0;
        wchar_t* w = (wchar_t*)malloc((size_t)(rd + 2) * sizeof(wchar_t));
        if (w) { u8_to_u16(buf, w, rd + 2); SetWindowTextW(g_edit, w); free(w); }
        free(buf);
    }
    CloseHandle(f);
}

// ---------------------------------------------------------------- pintura
static void paint_logo(HDC dc, int x, int y, int size) {
    // marca propria: quadrado arredondado no acento + sigla (nao reusa asset de terceiros)
    HBRUSH b = CreateSolidBrush(theme::Accent);
    HGDIOBJ old = SelectObject(dc, b);
    HGDIOBJ pen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, x, y, x + size, y + size, 14, 14);
    SelectObject(dc, old);
    SelectObject(dc, pen);
    DeleteObject(b);
    SelectObject(dc, g_fonts.h1);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme::Back);
    const char* mark = "HV";
    SIZE sz;
    GetTextExtentPoint32A(dc, mark, 2, &sz);
    TextOutA(dc, x + (size - sz.cx) / 2, y + (size - sz.cy) / 2, mark, 2);
}

static void paint_tab(HDC dc, int idx, RECT r, int active, int hover) {
    if (active) theme::fill(dc, r, theme::SelBack);
    else if (hover) theme::fill(dc, r, RGB(24, 27, 30));
    if (active) theme::accent_bar(dc, r.left, r.top + 8, (r.bottom - r.top) - 16, theme::Accent);
    SelectObject(dc, g_fonts.chip);
    RECT t = r;
    t.left += 16;
    SetBkMode(dc, TRANSPARENT);
    theme::text(dc, t.left, r.top + (r.bottom - r.top) / 2 - 7, TAB_NAMES[idx],
                active ? theme::Accent : theme::Muted);
}

static void panel_paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT full = { 0, 0, PW, PH };
    theme::fill(dc, full, theme::Back);

    // sidebar
    RECT sb = { 0, 0, P_SB, PH };
    theme::fill(dc, sb, theme::Sidebar);
    paint_logo(dc, 15, 15, 72);
    SelectObject(dc, g_fonts.chip);
    theme::text(dc, 15, 92, "M/O", theme::Accent);

    // abas
    for (int i = 0; i < 3; i++) {
        RECT r = { 0, 163 + i * 60, P_SB, 163 + i * 60 + 46 };
        paint_tab(dc, i, r, i == g_tab, i == g_hoverTab);
    }
    // assinatura na sidebar
    SelectObject(dc, g_fonts.chip);
    theme::text(dc, 15, PH - 42, "HV-2", theme::Accent);
    theme::text(dc, 15, PH - 26, RBX_VERSION, theme::Muted);

    // header
    RECT hd = { P_SB, 0, PW, P_HDR };
    theme::fill(dc, hd, theme::Back);
    SelectObject(dc, g_fonts.h1);
    theme::text(dc, P_SB + 35, 16, "HV-2 EXECUTOR", RGB(255, 255, 255));
    SelectObject(dc, g_fonts.body);
    theme::text(dc, P_SB + 35, 48, "Roblox M/O over HV-1", theme::Muted);

    // badge de estado
    {
        int attached = rbx::attached() || g_base != 0;
        RECT b = { PW - 230, 24, PW - 80, 50 };
        theme::fill(dc, b, theme::PanelBack);
        theme::frame(dc, b, attached ? theme::Accent : theme::Warn);
        SelectObject(dc, g_fonts.chip);
        const char* s = attached ? "ATTACHED" : "NO CLIENT";
        SIZE sz;
        GetTextExtentPoint32A(dc, s, (int)strlen(s), &sz);
        theme::text(dc, b.left + (b.right - b.left - sz.cx) / 2, b.top + 8, s,
                    attached ? theme::Accent : theme::Warn);
    }
    // botoes de janela
    SelectObject(dc, g_fonts.glyph);
    theme::text(dc, PW - 62, 24, "-", theme::Muted);
    theme::text(dc, PW - 34, 24, "x", theme::Muted);

    // conteudo: moldura da secao
    RECT cx = { P_CX, P_CY, P_CX + P_CW, P_CY + P_CH };
    theme::fill(dc, cx, theme::Back);
    SelectObject(dc, g_fonts.chip);
    if (g_tab == P_TAB_EDITOR) {
        theme::text(dc, P_CX, P_CY, "SCRIPT", theme::Accent);
        theme::text(dc, P_CX + 90, P_CY, "cole o codigo e clique EXECUTE", theme::Muted);
        RECT e = { P_CX, P_CY + 24, P_CX + P_CW, P_CY + 244 };
        theme::frame(dc, e, theme::Sep);
        theme::text(dc, P_CX, P_CY + 292, "OUTPUT", theme::Accent);
        RECT o = { P_CX, P_CY + 316, P_CX + P_CW, P_CY + 451 };
        theme::frame(dc, o, theme::Sep);
    } else if (g_tab == P_TAB_SCRIPTS) {
        theme::text(dc, P_CX, P_CY, "SCRIPTS", theme::Accent);
        theme::text(dc, P_CX + 90, P_CY, RBX_SCRIPTS_ROOT, theme::Muted);
        RECT l = { P_CX, P_CY + 24, P_CX + P_CW, P_CY + 204 };
        theme::frame(dc, l, theme::Sep);
        theme::text(dc, P_CX, P_CY + 292, "OUTPUT", theme::Accent);
        RECT o = { P_CX, P_CY + 316, P_CX + P_CW, P_CY + 451 };
        theme::frame(dc, o, theme::Sep);
    } else {
        theme::text(dc, P_CX, P_CY, "INFO", theme::Accent);
        theme::text(dc, P_CX + 60, P_CY, "estado do executor e do canal", theme::Muted);
        SelectObject(dc, g_fonts.mono_s);
        int y = P_CY + 34;
        for (int i = 0; i < 16 && g_info_lines[i][0]; i++) {
            COLORREF c = theme::TextDim;
            if (!strncmp(g_info_lines[i], "PASS", 4)) c = theme::Accent;
            if (!strncmp(g_info_lines[i], "FAIL", 4)) c = theme::Warn;
            theme::text(dc, P_CX, y, g_info_lines[i], c);
            y += 22;
        }
    }

    // footer
    RECT ft = { P_SB, PH - 66, PW, PH };
    theme::fill(dc, ft, theme::Back);
    theme::fill(dc, RECT{ P_SB, PH - 67, PW, PH - 66 }, theme::Sep);
    SelectObject(dc, g_fonts.chip);
    theme::text(dc, P_CX, PH - 56, g_footer1, theme::Accent);
    SelectObject(dc, g_fonts.body);
    theme::text(dc, 0, PH - 54, g_footer2, theme::Muted, true, PW - 20);
    SelectObject(dc, g_fonts.body);
    theme::text(dc, P_CX + 180, PH - 30, "Copyright 2026 | Vision", theme::Copyright);

    EndPaint(w, &ps);
}

// ---------------------------------------------------------------- botoes
static void paint_button(HDC dc, RECT r, const char* label, int primary, int hot) {
    COLORREF bg = primary ? (hot ? theme::Accent : theme::AccentDim) : (hot ? RGB(30, 34, 38) : theme::PanelBack);
    theme::fill(dc, r, bg);
    theme::frame(dc, r, primary ? theme::Accent : theme::Sep);
    SelectObject(dc, g_fonts.chip);
    SIZE sz;
    GetTextExtentPoint32A(dc, label, (int)strlen(label), &sz);
    theme::text(dc, r.left + (r.right - r.left - sz.cx) / 2, r.top + (r.bottom - r.top) / 2 - 7,
                label, primary ? theme::Back : theme::TextDim);
}

// ---------------------------------------------------------------- layout por aba
static void place(HWND b, int x, int w, int y, int show) {
    if (!b) return;
    if (show) { SetWindowPos(b, NULL, x, y, w, 30, SWP_NOZORDER | SWP_SHOWWINDOW); }
    else ShowWindow(b, SW_HIDE);
}

static void panel_layout(void) {
    int editor  = (g_tab == P_TAB_EDITOR);
    int scripts = (g_tab == P_TAB_SCRIPTS);
    if (g_edit) ShowWindow(g_edit, editor ? SW_SHOW : SW_HIDE);
    if (g_out)  ShowWindow(g_out, (editor || scripts) ? SW_SHOW : SW_HIDE);
    if (g_list) ShowWindow(g_list, scripts ? SW_SHOW : SW_HIDE);
    if (g_url)  ShowWindow(g_url, scripts ? SW_SHOW : SW_HIDE);

    int y = P_CY + 252;
    int x = P_CX;
    place(g_btnExec, x, 130, y, editor);      if (editor) x += 138;
    place(g_btnClear, x, 100, y, editor);     if (editor) x += 108;
    place(g_btnLoad, x, 100, y, editor);      if (editor) x += 108;
    place(g_btnSave, x, 100, y, editor);
    x = P_CX;
    place(g_btnRun, x, 130, y, scripts);      if (scripts) x += 138;
    place(g_btnRefresh, x, 100, y, scripts);  if (scripts) x += 108;
    place(g_btnRunUrl, x, 100, y, scripts);
    InvalidateRect(g_panel, NULL, TRUE);
}

static void panel_build(HINSTANCE hi) {
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = hi;
    wc.lpszClassName = "hv2panel";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    theme::load(&g_fonts);

    g_panel = CreateWindowExA(WS_EX_TOPMOST, "hv2panel", "HV-2 Executor",
                              WS_POPUP, 0, 0, PW, PH, NULL, NULL, hi, NULL);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - PW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - PH) / 2;
    SetWindowPos(g_panel, HWND_TOPMOST, sx, sy, PW, PH, SWP_SHOWWINDOW);

    // editor
    g_edit = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
        P_CX + 4, P_CY + 28, P_CW - 8, 212, g_panel, (HMENU)ID_EDITCTL, hi, NULL);
    SendMessageA(g_edit, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    SetWindowTheme(g_edit, L"DarkMode_Explorer", NULL);   // scrollbar escura

    // botoes: todos criados; a aba decide quais aparecem (panel_layout)
    static const struct { int id; const char* label; int w; } BTNS[] = {
        { ID_EXEC,    "EXECUTE",  130 },
        { ID_CLEAR,   "CLEAR",    100 },
        { ID_LOAD,    "RELOAD",   100 },
        { ID_SAVE,    "SAVE",     100 },
        { ID_RUN,     "RUN FILE", 130 },
        { ID_REFRESH, "REFRESH",  100 },
        { ID_RUNURL,  "RUN URL",  100 },
    };
    for (int i = 0; i < (int)(sizeof(BTNS) / sizeof(BTNS[0])); i++) {
        HWND b = CreateWindowExA(0, "BUTTON", BTNS[i].label,
            WS_CHILD | BS_OWNERDRAW, 0, 0, BTNS[i].w, 30, g_panel, (HMENU)(INT_PTR)BTNS[i].id, hi, NULL);
        SendMessageA(b, WM_SETFONT, (WPARAM)g_fonts.chip, 1);
        switch (BTNS[i].id) {
            case ID_EXEC:    g_btnExec = b; break;
            case ID_CLEAR:   g_btnClear = b; break;
            case ID_LOAD:    g_btnLoad = b; break;
            case ID_SAVE:    g_btnSave = b; break;
            case ID_RUN:     g_btnRun = b; break;
            case ID_REFRESH: g_btnRefresh = b; break;
            case ID_RUNURL:  g_btnRunUrl = b; break;
        }
    }

    // lista de scripts + campo de URL (aba SCRIPTS)
    g_list = CreateWindowExA(0, "LISTBOX", "",
        WS_CHILD | WS_VSCROLL | LBS_NOTIFY | LBS_HASSTRINGS,
        P_CX + 4, P_CY + 28, P_CW - 8, 172, g_panel, (HMENU)ID_LISTCTL, hi, NULL);
    SendMessageA(g_list, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    g_url = CreateWindowExA(0, "EDIT", "",
        WS_CHILD | ES_AUTOHSCROLL, P_CX, P_CY + 212, 420, 26, g_panel, (HMENU)ID_URLCTL, hi, NULL);
    SendMessageA(g_url, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    SetWindowTextA(g_url, "https://");

    // saida
    g_out = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
        P_CX + 4, P_CY + 320, P_CW - 8, 127, g_panel, (HMENU)ID_OUTCTL, hi, NULL);
    SendMessageA(g_out, WM_SETFONT, (WPARAM)g_fonts.mono_s, 1);
    SetWindowTheme(g_out, L"DarkMode_Explorer", NULL);
    SetWindowTheme(g_list, L"DarkMode_Explorer", NULL);

    panel_load_main();
    panel_list_scripts();
    panel_layout();
}

// ---------------------------------------------------------------- refresh
static void panel_refresh(void) {
    if (!g_panel) return;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    _snprintf_s(g_footer1, sizeof(g_footer1), _TRUNCATE, "%s", g_l1[0] ? g_l1 : "aguardando cliente");
    _snprintf_s(g_footer2, sizeof(g_footer2), _TRUNCATE, "%s | %s", g_l2[0] ? g_l2 : "-", g_l3[0] ? g_l3 : "-");
    // aba INFO: dados ao vivo (2 Hz)
    if (g_tab == P_TAB_INFO && now - last > 500) {
        last = now;
        uint64_t dm = datamodel();
        int n = 0;
        char job[80] = {0};
        if (is_ptr(dm)) { rstr(dm + OFF_DM_JOBID, job, sizeof(job)); }
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "versao        %s (%d modulos, %d funcoes)",
                    RBX_VERSION, rbx::module_count(), rbx::func_count());
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "processo      pid %u @ base 0x%llX",
                    g_pid, (unsigned long long)g_base);
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "place / job   %llu / %s",
                    is_ptr(dm) ? (unsigned long long)r64(dm + OFF_DM_PLACEID) : 0ULL, job[0] ? job : "-");
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "walkspeed     alvo %.1f, lock %s, atual %.1f",
                    g_wsTarget, g_lockOn ? "ON" : "off", g_wsTarget);
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "jump          alvo %.0f, %s",
                    g_jpTargets[g_jpIdx], g_jpOn ? "ON" : "off");
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "overlay       %s   painel %s",
                    g_espEnabled ? "visivel" : "oculto", g_panelOpen ? "aberto" : "fechado");
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "pipe          \\\\.\\pipe\\hv2-ctl (MCP ativo)");
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "compat        %s\\compat.lua (polyfills, sem stubs)", RBX_SCRIPTS_ROOT);
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "");
        _snprintf_s(g_info_lines[n++], 220, _TRUNCATE, "teclas        INSERT painel | F3 overlay | F5/F7 WS +/- | F6 lock | F8 jump | F9 sair");
        g_info_lines[n][0] = 0;
        InvalidateRect(g_panel, NULL, FALSE);
    } else if (g_tab != P_TAB_INFO) {
        InvalidateRect(g_panel, NULL, FALSE);
    }
}

// ---------------------------------------------------------------- janela
static LRESULT CALLBACK PanelProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_DESTROY:
            return 0;
        case WM_CLOSE:
            ShowWindow(w, SW_HIDE);
            g_panelOpen = 0;
            return 0;
        case WM_NCHITTEST: {
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(w, &p);
            if (p.x < P_SB || p.y < P_HDR) return HTCAPTION;      // arrasta pela sidebar/header
            return HTCLIENT;
        }
        case WM_MOUSEMOVE: {
            int y = GET_Y_LPARAM(lp), x = GET_X_LPARAM(lp);
            int tab = -1;
            if (x < P_SB && y >= 163 && y < 163 + 3 * 60) {
                int idx = (y - 163) / 60;
                if (idx < 3 && ((y - 163) % 60) < 46) tab = idx;
            }
            if (tab != g_hoverTab) { g_hoverTab = tab; InvalidateRect(w, NULL, FALSE); }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int y = GET_Y_LPARAM(lp), x = GET_X_LPARAM(lp);
            if (x < P_SB && y >= 163 && y < 163 + 3 * 60) {
                int idx = (y - 163) / 60;
                if (idx < 3 && ((y - 163) % 60) < 46 && idx != g_tab) {
                    g_tab = idx;
                    panel_layout();
                    if (g_tab == P_TAB_SCRIPTS) panel_list_scripts();
                    InvalidateRect(w, NULL, TRUE);
                }
                return 0;
            }
            if (y < P_HDR && x > PW - 70 && x < PW - 44) { ShowWindow(w, SW_HIDE); g_panelOpen = 0; return 0; }  // -
            if (y < P_HDR && x >= PW - 44) { ShowWindow(w, SW_HIDE); g_panelOpen = 0; return 0; }               // x
            return 0;
        }
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)lp;
            const char* label = "";
            char buf[64] = {0};
            GetWindowTextA(di->hwndItem, buf, sizeof(buf) - 1);
            label = buf;
            RECT r = di->rcItem;
            int primary = (di->CtlID == ID_EXEC || di->CtlID == ID_RUN);
            int hot = (di->itemState & ODS_SELECTED) ? 1 : 0;
            HDC dc = di->hDC;
            paint_button(dc, r, label, primary, hot);
            return TRUE;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, RGB(235, 238, 240));
            SetBkColor(dc, theme::PanelBack);
            static HBRUSH b = NULL;
            if (!b) b = CreateSolidBrush(theme::PanelBack);
            return (LRESULT)b;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, theme::TextDim);
            SetBkColor(dc, theme::Back);
            static HBRUSH b2 = NULL;
            if (!b2) b2 = CreateSolidBrush(theme::Back);
            return (LRESULT)b2;
        }
        case WM_ERASEBKGND:
            return 1;   // tudo pintado em WM_PAINT (evita piscar)
        case WM_PAINT:
            panel_paint(w);
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == ID_EXEC)    { panel_exec_from_editor(); return 0; }
            if (id == ID_CLEAR)   { if (g_edit) SetWindowTextW(g_edit, L""); return 0; }
            if (id == ID_LOAD)    { panel_load_main(); panel_list_scripts(); return 0; }
            if (id == ID_SAVE)    { panel_save_as(); return 0; }
            if (id == ID_RUN)     { panel_run_file(); return 0; }
            if (id == ID_REFRESH) { panel_list_scripts(); return 0; }
            if (id == ID_RUNURL)  { panel_run_url(); return 0; }
            return 0;
        }
        default:
            return DefWindowProcA(w, m, wp, lp);
    }
}

static void panel_toggle(HINSTANCE hi) {
    if (!g_panel) panel_build(hi);
    g_panelOpen = !g_panelOpen;
    ShowWindow(g_panel, g_panelOpen ? SW_SHOW : SW_HIDE);
    if (g_panelOpen) {
        SetForegroundWindow(g_panel);
        InvalidateRect(g_panel, NULL, TRUE);
    }
}
// WndProc da janela do overlay (o painel tem o seu proprio PanelProc)
static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_NCHITTEST) return HTTRANSPARENT;   // overlay nao rouba clique do jogo
    return DefWindowProcA(w, m, wp, lp);
}
