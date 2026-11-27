// ui_panel.inc — painel do executor no padrao visual NULL SIGNAL.
// Incluido por mo-rbx-ui.cpp depois de ui_pipe.inc (usa ui_queue_exec).
// Estrutura: header (logo + wordmark + chip de estado + icones), pills de aba, cartoes, footer.
#include "ui_theme.h"
#include <windowsx.h>
#include <uxtheme.h>
#pragma comment(lib, "uxtheme.lib")

#define PW 820
#define PH 648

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
#define ID_RUNLIB     1008
#define ID_FETCH      1009
#define ID_AUTOLOAD   1010
#define ID_EDITCTL    1100
#define ID_OUTCTL     1101
#define ID_LISTCTL    1102
#define ID_URLCTL     1103
#define ID_LIBCTL     1104

static theme::Fonts g_fonts;
static int  g_hoverTab = -1;
static char g_info_lines[14][240];
static char LIB_DIR[MAX_PATH]  = {0};
static char AUTO_DIR[MAX_PATH] = {0};

// monta library/ e autoload/ a partir da raiz de scripts (uma vez)
static void ensure_script_dirs(void) {
    if (LIB_DIR[0]) return;
    _snprintf_s(LIB_DIR, sizeof(LIB_DIR), _TRUNCATE, "%s\\library", RBX_SCRIPTS_ROOT);
    _snprintf_s(AUTO_DIR, sizeof(AUTO_DIR), _TRUNCATE, "%s\\autoload", RBX_SCRIPTS_ROOT);
    CreateDirectoryA(RBX_SCRIPTS_ROOT, NULL);
    CreateDirectoryA(LIB_DIR, NULL);
    CreateDirectoryA(AUTO_DIR, NULL);
}
static char g_footer1[160] = {0};
static char g_footer2[220] = {0};

static const char* TAB_NAMES[3] = { "EXECUTOR", "SCRIPTS", "INFO" };
static const int   TAB_W[3]     = { 116, 104, 84 };

static LRESULT CALLBACK PanelProc(HWND w, UINT m, WPARAM wp, LPARAM lp);

// ---------------------------------------------------------------- geometria
static RECT tab_rect(int i) {
    int x = 22;
    for (int k = 0; k < i; k++) x += TAB_W[k] + 8;
    RECT r = { x, 84, x + TAB_W[i], 116 };
    return r;
}

static RECT card_editor(void) { RECT r = { 22, 128, PW - 22, 402 }; return r; }
static RECT card_output(void) { RECT r = { 22, 414, PW - 22, 580 }; return r; }
static RECT card_scripts(void) { RECT r = { 22, 128, PW - 22, 470 }; return r; }
static RECT card_scripts_out(void) { RECT r = { 22, 482, PW - 22, 580 }; return r; }
static RECT card_info(void) { RECT r = { 22, 128, PW - 22, 580 }; return r; }

static RECT icon_rect(int i) {   // 0 => run, 1 => info, 2 => minimizar, 3 => fechar
    int x = PW - 30 - (4 - i) * 34;
    RECT r = { x, 20, x + 26, 46 };
    return r;
}

// ---------------------------------------------------------------- util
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

// baixa uma URL (WinINet) para um buffer; usado pelo "fetch to library"
static int fetch_url(const char* url, char* out, int outn) {
    out[0] = 0;
    HINTERNET h1 = InternetOpenA("hv2/2.3", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    if (!h1) return 0;
    DWORD fl = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE;
    if (!_strnicmp(url, "https:", 6)) fl |= INTERNET_FLAG_SECURE;
    HINTERNET h2 = InternetOpenUrlA(h1, url, NULL, 0, fl, 0);
    int total = 0;
    if (h2) {
        DWORD rd = 0;
        do {
            if (!InternetReadFile(h2, out + total, (DWORD)(outn - total - 1), &rd)) break;
            total += (int)rd;
        } while (rd > 0 && total < outn - 1);
        InternetCloseHandle(h2);
    }
    InternetCloseHandle(h1);
    out[total] = 0;
    return total;
}

static void panel_list_library(void) {
    if (!g_lib) return;
    ensure_script_dirs();
    SendMessageA(g_lib, LB_RESETCONTENT, 0, 0);
    CreateDirectoryA(LIB_DIR, NULL);
    char pattern[MAX_PATH];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", LIB_DIR);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        SendMessageA(g_lib, LB_ADDSTRING, 0, (LPARAM)fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    {
        int n = (int)SendMessageA(g_lib, LB_GETCOUNT, 0, 0);
        char msg[200];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[lib] %d item(s) em %s", n, LIB_DIR);
        logline(msg);
        g_logdirty = 1;
    }
}

static void panel_run_selected(HWND list, const char* dir) {
    if (!list) return;
    int sel = (int)SendMessageA(list, LB_GETCURSEL, 0, 0);
    if (sel < 0) { logline("[exec] selecione um script"); g_logdirty = 1; return; }
    char name[MAX_PATH] = {0};
    SendMessageA(list, LB_GETTEXT, (WPARAM)sel, (LPARAM)name);
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\%s", dir, name);
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { logline("[exec] nao abriu o arquivo"); g_logdirty = 1; return; }
    DWORD sz = GetFileSize(f, NULL);
    char* buf = (char*)malloc(sz + 1);
    DWORD rd = 0;
    ReadFile(f, buf, sz, &rd, NULL);
    buf[rd] = 0;
    CloseHandle(f);
    char msg[MAX_PATH + 48];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[exec] %s (%lu bytes)", name, (unsigned long)rd);
    logline(msg);
    g_logdirty = 1;
    ui_queue_exec(buf, name);
    free(buf);
}

// baixa a URL do campo e salva em library/<nome>.lua
static void panel_fetch_to_library(void) {
    if (!g_url) return;
    ensure_script_dirs();
    char url[1024] = {0};
    GetWindowTextA(g_url, url, sizeof(url) - 1);
    if (!url[0] || !strcmp(url, "https://")) { logline("[lib] informe uma URL"); g_logdirty = 1; return; }
    static char body[1 << 20];
    int n = fetch_url(url, body, sizeof(body));
    if (n <= 0) { logline("[lib] download falhou"); g_logdirty = 1; return; }
    // nome: ultimo segmento da URL, saneado
    const char* base = strrchr(url, '/');
    base = base ? base + 1 : url;
    char name[MAX_PATH];
    int o = 0;
    for (const char* p = base; *p && o < (int)sizeof(name) - 6; p++) {
        char c = *p;
        if (c == '?' || c == '&') break;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') name[o++] = c;
    }
    name[o] = 0;
    if (!o) _snprintf_s(name, sizeof(name), _TRUNCATE, "script");
    if (!strstr(name, ".lua")) _snprintf_s(name, sizeof(name), _TRUNCATE, "%s.lua", name);
    CreateDirectoryA(LIB_DIR, NULL);
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\%s", LIB_DIR, name);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { logline("[lib] falha ao salvar"); g_logdirty = 1; return; }
    DWORD wr = 0;
    WriteFile(f, body, (DWORD)n, &wr, NULL);
    CloseHandle(f);
    char msg[MAX_PATH + 64];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[lib] %s salvo (%d bytes)", name, n);
    logline(msg);
    g_logdirty = 1;
    panel_list_library();
}

// copia o script da biblioteca para autoload (roda a cada injecao, como o Wave)
static void panel_mark_autoload(void) {
    if (!g_lib) return;
    ensure_script_dirs();
    int sel = (int)SendMessageA(g_lib, LB_GETCURSEL, 0, 0);
    if (sel < 0) { logline("[auto] selecione um script da biblioteca"); g_logdirty = 1; return; }
    char name[MAX_PATH] = {0};
    SendMessageA(g_lib, LB_GETTEXT, (WPARAM)sel, (LPARAM)name);
    char src[MAX_PATH], dst[MAX_PATH];
    _snprintf_s(src, sizeof(src), _TRUNCATE, "%s\%s", LIB_DIR, name);
    CreateDirectoryA(AUTO_DIR, NULL);
    _snprintf_s(dst, sizeof(dst), _TRUNCATE, "%s\%s", AUTO_DIR, name);
    if (CopyFileA(src, dst, FALSE)) {
        char msg[MAX_PATH + 48];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[auto] %s marcado para autoload", name);
        logline(msg);
    } else logline("[auto] falha ao copiar");
    g_logdirty = 1;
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

static void panel_run_file(void) { panel_run_selected(g_list, RBX_SCRIPTS_ROOT); }

static void panel_run_url(void) {
    if (!g_url) return;
    static char url[1024];
    GetWindowTextA(g_url, url, sizeof(url) - 1);
    if (!url[0] || !strcmp(url, "https://")) { logline("[exec] informe uma URL"); g_logdirty = 1; return; }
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
    char path[MAX_PATH];
    panel_mkfile(RBX_SCRIPTS_ROOT, "main.lua", path, sizeof(path));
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
    theme::card(dc, RECT{ x, y, x + size, y + size }, theme::Accent, theme::Accent, 10);
    SelectObject(dc, g_fonts.chip);
    SetBkMode(dc, TRANSPARENT);
    theme::text_c(dc, RECT{ x, y, x + size, y + size }, "HV", theme::Back);
}

static void paint_tab(HDC dc, int i, int active, int hover) {
    RECT r = tab_rect(i);
    COLORREF bg = active ? theme::PanelAlt : (hover ? theme::PanelBack : theme::Back);
    COLORREF bd = active ? theme::Border : (hover ? theme::BorderSoft : theme::Back);
    theme::pill(dc, r, bg, bd, 16);
    SelectObject(dc, g_fonts.chip);
    theme::text_c(dc, r, TAB_NAMES[i], active ? theme::Text : theme::Muted);
}

static void paint_button(HDC dc, RECT r, const char* label, int primary, int hot) {
    if (primary) theme::pill(dc, r, hot ? theme::AccentHi : theme::Accent, theme::Accent, 10);
    else         theme::pill(dc, r, hot ? theme::PanelAlt : theme::PanelBack, theme::Border, 10);
    SelectObject(dc, g_fonts.chip);
    theme::text_c(dc, r, label, primary ? theme::Back : theme::Text);
}

static void paint_card_title(HDC dc, RECT card, const char* title, const char* sub) {
    SelectObject(dc, g_fonts.h2);
    theme::text(dc, card.left + 20, card.top + 16, title, theme::Text);
    if (sub && *sub) {
        SelectObject(dc, g_fonts.body);
        theme::text(dc, card.left + 20, card.top + 44, sub, theme::Muted);
    }
}

static void panel_paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc0 = BeginPaint(w, &ps);
    // buffer duplo: monta o frame fora da tela e joga inteiro (sem piscar)
    HDC dc = CreateCompatibleDC(dc0);
    HBITMAP bmp = CreateCompatibleBitmap(dc0, PW, PH);
    HGDIOBJ oldbmp = SelectObject(dc, bmp);

    RECT full = { 0, 0, PW, PH };
    theme::fill(dc, full, theme::Back);
    theme::frame(dc, full, theme::Border);

    // ---- header ----
    paint_logo(dc, 22, 17, 32);
    SelectObject(dc, g_fonts.h1);
    theme::text(dc, 66, 16, "HV-2", theme::Text);
    SelectObject(dc, g_fonts.body);
    theme::text(dc, 66, 44, "Roblox M/O executor", theme::Muted);

    {   // chip de estado
        int attached = rbx::attached() || g_base != 0;
        RECT chip = { PW - 356, 22, PW - 210, 48 };
        theme::pill(dc, chip, theme::PanelBack, theme::Border, 13);
        theme::dot(dc, chip.left + 12, chip.top + 9, 8, attached ? theme::Ok : theme::Warn);
        SelectObject(dc, g_fonts.chip);
        theme::text(dc, chip.left + 28, chip.top + 7, attached ? "ATTACHED" : "NO CLIENT",
                    attached ? theme::Text : theme::Warn);
        char pid[48];
        _snprintf_s(pid, sizeof(pid), _TRUNCATE, "pid %u", g_pid);
        SelectObject(dc, g_fonts.body);
        theme::text(dc, chip.left + 28, chip.top + 20, pid, theme::Muted);
    }

    SelectObject(dc, g_fonts.glyph);
    theme::text_c(dc, icon_rect(0), ">", theme::Text);
    theme::text_c(dc, icon_rect(1), "i", theme::Text);
    theme::text_c(dc, icon_rect(2), "-", theme::Text);
    theme::text_c(dc, icon_rect(3), "x", theme::Text);

    // ---- pills de aba ----
    for (int i = 0; i < 3; i++) paint_tab(dc, i, i == g_tab, i == g_hoverTab);

    // ---- conteudo ----
    if (g_tab == P_TAB_EDITOR) {
        RECT a = card_editor();
        theme::card(dc, a, theme::PanelBack, theme::Border, 12);
        paint_card_title(dc, a, "Script", "cole o codigo e clique EXECUTE");
        RECT e = { a.left + 20, a.top + 68, a.right - 20, a.top + 218 };
        theme::card(dc, e, theme::Back, theme::BorderSoft, 8);
        RECT b = card_output();
        theme::card(dc, b, theme::PanelBack, theme::Border, 12);
        paint_card_title(dc, b, "Output", NULL);
        RECT o = { b.left + 20, b.top + 44, b.right - 20, b.bottom - 16 };
        theme::card(dc, o, theme::Back, theme::BorderSoft, 8);
    } else if (g_tab == P_TAB_SCRIPTS) {
        RECT a = card_scripts();
        theme::card(dc, a, theme::PanelBack, theme::Border, 12);
        paint_card_title(dc, a, "Scripts", NULL);
        int half = (a.right - a.left) / 2 - 34;
        SelectObject(dc, g_fonts.chip);
        theme::text(dc, a.left + 24, a.top + 46, "LOCAL", theme::Muted);
        theme::text(dc, a.left + 24 + half + 20, a.top + 46, "LIBRARY", theme::Muted);
        RECT l = { a.left + 20, a.top + 62, a.left + 24 + half, a.top + 200 };
        RECT r2 = { a.left + 24 + half + 20, a.top + 62, a.right - 20, a.top + 200 };
        theme::card(dc, l, theme::Back, theme::BorderSoft, 8);
        theme::card(dc, r2, theme::Back, theme::BorderSoft, 8);
        RECT u = { a.left + 20, a.top + 240, a.right - 20, a.top + 272 };
        theme::card(dc, u, theme::Back, theme::BorderSoft, 6);
        SelectObject(dc, g_fonts.body);
        theme::text(dc, a.left + 24, a.top + 318, "AUTOLOAD: todo script em autoload/ roda antes do script do usuario", theme::Muted);
        RECT b = card_scripts_out();
        theme::card(dc, b, theme::PanelBack, theme::Border, 12);
        paint_card_title(dc, b, "Output", NULL);
        RECT o = { b.left + 20, b.top + 40, b.right - 20, b.bottom - 14 };
        theme::card(dc, o, theme::Back, theme::BorderSoft, 8);
    } else {
        RECT a = card_info();
        theme::card(dc, a, theme::PanelBack, theme::Border, 12);
        paint_card_title(dc, a, "Status", "estado do executor e do canal");
        SelectObject(dc, g_fonts.mono_s);
        int y = a.top + 84;
        for (int i = 0; i < 14 && g_info_lines[i][0]; i++) {
            COLORREF c = theme::Text;
            if (!strncmp(g_info_lines[i], "OFFLINE", 7)) c = theme::Warn;
            theme::text(dc, a.left + 20, y, g_info_lines[i], c);
            y += 24;
        }
    }

    // ---- footer ----
    theme::fill(dc, RECT{ 22, PH - 46, PW - 22, PH - 45 }, theme::BorderSoft);
    theme::dot(dc, 22, PH - 32, 7, g_base ? theme::Ok : theme::Warn);
    SelectObject(dc, g_fonts.body);
    theme::text(dc, 34, PH - 34, g_footer1, theme::Muted);
    char right[220];
    _snprintf_s(right, sizeof(right), _TRUNCATE, "pipe hv2-ctl active      v%s", RBX_VERSION);
    theme::text(dc, 0, PH - 34, right, theme::Foot, true, PW - 22);

    BitBlt(dc0, 0, 0, PW, PH, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldbmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(w, &ps);
}

// ---------------------------------------------------------------- layout
static void place(HWND b, int x, int y, int w, int h, int show) {
    if (!b) return;
    if (show) SetWindowPos(b, NULL, x, y, w, h, SWP_NOZORDER | SWP_SHOWWINDOW);
    else ShowWindow(b, SW_HIDE);
}

static void panel_layout(void) {
    int ed = (g_tab == P_TAB_EDITOR);
    int sc = (g_tab == P_TAB_SCRIPTS);
    RECT a = ed ? card_editor() : card_scripts();
    RECT out = ed ? card_output() : card_scripts_out();
    int half = (a.right - a.left) / 2 - 34;

    if (g_edit) place(g_edit, a.left + 24, a.top + 72, (a.right - a.left) - 48, 142, ed);
    if (g_list) place(g_list, a.left + 24, a.top + 66, half, 130, sc);
    if (g_lib)  place(g_lib, a.left + 24 + half + 20, a.top + 66, half, 130, sc);
    if (g_url)  place(g_url, a.left + 24, a.top + 244, (a.right - a.left) - 48, 24, sc);
    if (g_out)  place(g_out, out.left + 24, out.top + 44, (out.right - out.left) - 48,
                      (out.bottom - out.top) - 58, ed || sc);

    int by = ed ? (a.top + 220) : (a.top + 204);   // aba EXECUTOR tem editor mais alto
    int x = a.left + 20;
    place(g_btnExec, x, by, 170, 32, ed);       if (ed) x += 182;
    place(g_btnClear, x, by, 104, 32, ed);      if (ed) x += 116;
    place(g_btnLoad, x, by, 104, 32, ed);       if (ed) x += 116;
    place(g_btnSave, x, by, 104, 32, ed);

    x = a.left + 20;
    int by2 = a.top + 280;
    place(g_btnRun, x, by, 130, 32, sc);        if (sc) x += 142;
    place(g_btnRunLib, x, by, 120, 32, sc);     if (sc) x += 132;
    place(g_btnRunUrl, x, by, 120, 32, sc);     if (sc) x += 132;
    place(g_btnRefresh, x, by, 110, 32, sc);
    x = a.left + 20;
    place(g_btnFetch, x, by2, 110, 32, sc);     if (sc) x += 122;
    place(g_btnAuto, x, by2, 120, 32, sc);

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

    RECT a = card_editor();
    g_edit = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
        a.left + 24, a.top + 72, (a.right - a.left) - 48, 142, g_panel, (HMENU)ID_EDITCTL, hi, NULL);
    SendMessageA(g_edit, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    SetWindowTheme(g_edit, L"DarkMode_Explorer", NULL);

    static const struct { int id; const char* label; int w; } BTNS[] = {
        { ID_EXEC,    "EXECUTE",  170 },
        { ID_CLEAR,   "CLEAR",    104 },
        { ID_LOAD,    "RELOAD",   104 },
        { ID_SAVE,    "SAVE",     104 },
        { ID_RUN,      "RUN LOCAL", 130 },
        { ID_RUNLIB,   "RUN LIB",   120 },
        { ID_RUNURL,   "RUN URL",   120 },
        { ID_REFRESH,  "REFRESH",   110 },
        { ID_FETCH,    "FETCH",     110 },
        { ID_AUTOLOAD, "AUTOLOAD",  120 },
    };
    for (int i = 0; i < (int)(sizeof(BTNS) / sizeof(BTNS[0])); i++) {
        HWND b = CreateWindowExA(0, "BUTTON", BTNS[i].label,
            WS_CHILD | BS_OWNERDRAW, 0, 0, BTNS[i].w, 32, g_panel, (HMENU)(INT_PTR)BTNS[i].id, hi, NULL);
        SendMessageA(b, WM_SETFONT, (WPARAM)g_fonts.chip, 1);
        switch (BTNS[i].id) {
            case ID_EXEC:    g_btnExec = b; break;
            case ID_CLEAR:   g_btnClear = b; break;
            case ID_LOAD:    g_btnLoad = b; break;
            case ID_SAVE:    g_btnSave = b; break;
            case ID_RUN:     g_btnRun = b; break;
            case ID_REFRESH: g_btnRefresh = b; break;
            case ID_RUNURL:  g_btnRunUrl = b; break;
            case ID_RUNLIB:  g_btnRunLib = b; break;
            case ID_FETCH:   g_btnFetch = b; break;
            case ID_AUTOLOAD: g_btnAuto = b; break;
        }
    }

    RECT s = card_scripts();
    g_list = CreateWindowExA(0, "LISTBOX", "",
        WS_CHILD | WS_VSCROLL | LBS_NOTIFY | LBS_HASSTRINGS,
        s.left + 24, s.top + 72, (s.right - s.left) - 48, 142, g_panel, (HMENU)ID_LISTCTL, hi, NULL);
    SendMessageA(g_list, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    SetWindowTheme(g_list, L"DarkMode_Explorer", NULL);

    g_lib = CreateWindowExA(0, "LISTBOX", "",
        WS_CHILD | WS_VSCROLL | LBS_NOTIFY | LBS_HASSTRINGS,
        s.left + 24, s.top + 72, (s.right - s.left) / 2 - 34, 142, g_panel, (HMENU)ID_LIBCTL, hi, NULL);
    SendMessageA(g_lib, WM_SETFONT, (WPARAM)g_fonts.mono, 1);
    SetWindowTheme(g_lib, L"DarkMode_Explorer", NULL);

    g_url = CreateWindowExA(0, "EDIT", "https://",
        WS_CHILD | ES_AUTOHSCROLL, s.left + 24, s.top + 266, (s.right - s.left) - 48, 26,
        g_panel, (HMENU)ID_URLCTL, hi, NULL);
    SendMessageA(g_url, WM_SETFONT, (WPARAM)g_fonts.mono, 1);

    RECT o = card_output();
    g_out = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
        o.left + 24, o.top + 48, (o.right - o.left) - 48, (o.bottom - o.top) - 66,
        g_panel, (HMENU)ID_OUTCTL, hi, NULL);
    SendMessageA(g_out, WM_SETFONT, (WPARAM)g_fonts.mono_s, 1);
    SetWindowTheme(g_out, L"DarkMode_Explorer", NULL);

    ensure_script_dirs();
    panel_load_main();
    panel_list_scripts();
    panel_list_library();
    panel_layout();
}

// ---------------------------------------------------------------- refresh
static void panel_refresh(void) {
    if (!g_panel) return;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    char f1[160];
    if (g_base) _snprintf_s(f1, sizeof(f1), _TRUNCATE, "%s   %s", RBX_EXECUTOR, g_l1[0] ? g_l1 : "conectado");
    else        _snprintf_s(f1, sizeof(f1), _TRUNCATE, "aguardando cliente");
    // evita repintar 20x/s: so' invalida quando o conteudo muda (fim do flicker)
    int changed = strcmp(f1, g_footer1) != 0;
    if (changed) _snprintf_s(g_footer1, sizeof(g_footer1), _TRUNCATE, "%s", f1);

    if (g_tab == P_TAB_INFO && now - last > 500) {
        last = now;
        uint64_t dm = datamodel();
        int n = 0;
        char job[80] = {0};
        if (is_ptr(dm)) rstr(dm + OFF_DM_JOBID, job, sizeof(job));
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "versao          %s   (%d modulos / %d funcoes)",
                    RBX_VERSION, rbx::module_count(), rbx::func_count());
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "processo        pid %u   base 0x%llX",
                    g_pid, (unsigned long long)g_base);
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "place / job     %llu / %s",
                    is_ptr(dm) ? (unsigned long long)r64(dm + OFF_DM_PLACEID) : 0ULL, job[0] ? job : "-");
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "walkspeed       alvo %.1f   lock %s",
                    g_wsTarget, g_lockOn ? "ON" : "off");
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "jump            alvo %.0f   %s",
                    g_jpTargets[g_jpIdx], g_jpOn ? "ON" : "off");
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "overlay         %s   painel %s",
                    g_espEnabled ? "visivel" : "oculto", g_panelOpen ? "aberto" : "fechado");
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "canal           pipe hv2-ctl + IOCTL CR3-walk");
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "scripts         %s", RBX_SCRIPTS_ROOT);
        _snprintf_s(g_info_lines[n++], 240, _TRUNCATE, "teclas          INSERT painel | F3 overlay | F5/F7 WS | F6 lock | F8 jump | F9 sair");
        g_info_lines[n][0] = 0;
        InvalidateRect(g_panel, NULL, FALSE);
    } else if (changed) {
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
            if (p.y < 68) return HTCAPTION;     // header arrasta
            return HTCLIENT;
        }
        case WM_MOUSEMOVE: {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            int tab = -1;
            for (int i = 0; i < 3; i++) {
                RECT r = tab_rect(i);
                if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) tab = i;
            }
            if (tab != g_hoverTab) { g_hoverTab = tab; InvalidateRect(w, NULL, FALSE); }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            for (int i = 0; i < 3; i++) {
                RECT r = tab_rect(i);
                if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                    if (i != g_tab) {
                        g_tab = i;
                        panel_layout();
                        if (g_tab == P_TAB_SCRIPTS) { panel_list_scripts(); panel_list_library(); }
                        InvalidateRect(w, NULL, TRUE);
                    }
                    return 0;
                }
            }
            for (int i = 0; i < 4; i++) {
                RECT r = icon_rect(i);
                if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                    if (i == 0) { g_tab = P_TAB_EDITOR; panel_exec_from_editor(); panel_layout(); }
                    if (i == 1) { g_tab = P_TAB_INFO; panel_layout(); }
                    if (i == 2 || i == 3) { ShowWindow(w, SW_HIDE); g_panelOpen = 0; }
                    return 0;
                }
            }
            return 0;
        }
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)lp;
            char buf[64] = {0};
            GetWindowTextA(di->hwndItem, buf, sizeof(buf) - 1);
            int primary = (di->CtlID == ID_EXEC || di->CtlID == ID_RUN);
            int hot = (di->itemState & ODS_SELECTED) ? 1 : 0;
            paint_button(di->hDC, di->rcItem, buf, primary, hot);
            return TRUE;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, theme::Text);
            SetBkColor(dc, theme::Back);
            static HBRUSH b = NULL;
            if (!b) b = CreateSolidBrush(theme::Back);
            return (LRESULT)b;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, theme::Text);
            SetBkColor(dc, theme::PanelBack);
            static HBRUSH b2 = NULL;
            if (!b2) b2 = CreateSolidBrush(theme::PanelBack);
            return (LRESULT)b2;
        }
        case WM_ERASEBKGND:
            return 1;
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
            if (id == ID_REFRESH) { panel_list_scripts(); panel_list_library(); return 0; }
            if (id == ID_RUNURL)  { panel_run_url(); return 0; }
            if (id == ID_RUNLIB)  { panel_run_selected(g_lib, LIB_DIR); return 0; }
            if (id == ID_FETCH)   { panel_fetch_to_library(); return 0; }
            if (id == ID_AUTOLOAD){ panel_mark_autoload(); return 0; }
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
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcA(w, m, wp, lp);
}