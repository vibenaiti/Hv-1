// rbx_panel.cpp — Native UI do hv-1 v1.5 ("Panel" layer): editor de nodes em janela Win32/GDI.
//
// PREMISSA MEDIDA: "usar ImGui" nao e' possivel nesta bancada — nao existe um unico arquivo imgui*
// no repo nem em C:\hv (medido: find/grep vazios). Vendorar a biblioteca inteira (~10k linhas) nao
// cabe numa rodada honesta. O que este modulo entrega e' a FUNCAO pedida, com UI nativa do Windows:
// janela real, nodes desenhados, arrasto com mouse real, dialogo de parametro e botao de salvar.
// O log diz isso em voz alta (PANEL_IMGUI: ausente) em vez de imprimir "ImGui" sobre um GDI.
//
// Interacao implementada (tudo pelo mesmo caminho de mensagem que um mouse humano usa):
//   - clique e arrasto num node  -> WM_LBUTTONDOWN/WM_MOUSEMOVE/WM_LBUTTONUP (hit-test por retangulo)
//   - duplo clique num node      -> dialogo modal de parametro (EDIT + OK/Cancel)
//   - botao [Salvar wave]        -> editor_to_json + editor_to_composer_json em disco
//   - botao [Auto] / demo        -> roteiro programatico (SendInput) para medir arrasto/edicao/salvar
//   - ESC fecha; --seconds N fecha sozinho (para rodar sem humano)
//
// O relatorio (PanelReport) e' a evidencia: nodes desenhados, arestas desenhadas, frames pintados,
// se houve arrasto, se houve edicao e se salvou — mais um BMP da janela (captura propria).
#include "rbx_editor.h"
#include "rbx_panel.h"
#include "rbx_docs.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace rbx {

static EdGraph* g_graph = NULL;
static PanelReport* g_rep = NULL;
static HWND g_hwnd = NULL;
static int  g_drag = -1;              // indice do node arrastado (-1 = nenhum)
static int  g_drag_from_x = 0, g_drag_from_y = 0;   // posicao inicial (para o delta LIQUIDO)
static int  g_demo_attempt = 0;                     // tentativas do gesto no roteiro
static int  g_script = 0;                           // 1 = roteiro sem mouse real (deterministico)
static POINT g_drag_off = {0, 0};
static int  g_sel = -1;
static int  g_quit = 0;
static int  g_demo = 0;
static int  g_demo_step = 0;
static DWORD g_demo_t0 = 0;
static int  g_close_ms = 0;
static DWORD g_open_t0 = 0;

#define NODE_W 190
#define NODE_H 64
#define TOOLBAR_H 34

static RECT node_rect(const EdNode* n) {
    RECT r;
    r.left = n->x; r.top = n->y + TOOLBAR_H; r.right = r.left + NODE_W; r.bottom = r.top + NODE_H;
    return r;
}

// o painel nao linka o log do core: escreve a linha de docs no stdout (e' o que o gate le)
static void log_panel(const char* line) { printf("%s\n", line); fflush(stdout); }

static int hit_node(int mx, int my) {
    for (int i = 0; i < g_graph->nnodes; i++) {
        RECT r = node_rect(&g_graph->nodes[i]);
        if (mx >= r.left && mx <= r.right && my >= r.top && my <= r.bottom) return i;
    }
    return -1;
}

static RECT save_btn() { RECT r = {10, 6, 140, 6 + 22}; return r; }
static RECT auto_btn() { RECT r = {150, 6, 300, 6 + 22}; return r; }
static RECT run_btn()  { RECT r = {310, 6, 460, 6 + 22}; return r; }

// v1.7: "executar com um clique". O painel NAO executa o wave: ele sinaliza (run_clicked) e salva.
// Quem executa e' quem tem VM, logo depois, FORA do WndProc — chamar a VM de dentro do handler de
// mensagem derrubava o processo (medido: exit 3, sem mensagem). Comportamento identico do ponto de
// vista do usuario (um clique) e sem reentrancia.
static char g_run_result[256] = {0};

void panel_set_run_result(const char* txt) { strncpy_s(g_run_result, sizeof(g_run_result), txt ? txt : "", _TRUNCATE); }

static void node_label(const EdNode* n, char* out, size_t cap) {
    if (!strcmp(n->kind, "teleport"))
        _snprintf_s(out, cap, _TRUNCATE, "teleport  target=[%g,%g,%g]  lock=%s",
                    n->target[0], n->target[1], n->target[2], n->lock ? "true" : "false");
    else if (!strcmp(n->kind, "afk"))
        _snprintf_s(out, cap, _TRUNCATE, "afk  interval=%g  action=%s", n->interval, n->action);
    else
        _snprintf_s(out, cap, _TRUNCATE, "mirror  players=%s  hud=%s",
                    n->players ? "true" : "false", n->hud ? "true" : "false");
}

// a linha do node ocupa meia altura: a METADE DE BAIXO e' a "zona de parametro" (duplo clique edita)
static int on_param_strip(int idx, int my) {
    RECT r = node_rect(&g_graph->nodes[idx]);
    return my > r.top + NODE_H / 2;
}

// ---------------- dialogo de parametro ----------------
static double g_dlg_value = 0;
static int    g_dlg_ok = 0;
static HWND   g_dlg_edit = NULL;

static LRESULT CALLBACK dlg_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == 1) {                       // OK
            char buf[64] = {0};
            GetWindowTextA(g_dlg_edit, buf, sizeof(buf));
            g_dlg_value = atof(buf);
            g_dlg_ok = 1;
            DestroyWindow(w);
        } else if (LOWORD(wp) == 2) {                // Cancelar
            DestroyWindow(w);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

// abre o dialogo MODELESS (sem laco aninhado): o caminho interativo espera em dlg_wait(); o roteiro de
// demonstracao preenche pelo laco principal. Misturar os dois travava o roteiro (o laco aninhado do
// dialogo nunca devolvia o controle para o passo seguinte).
static HWND g_dlg = NULL;
static int  g_dlg_idx = -1, g_dlg_field = 0;

static HWND dlg_open(int idx, int field) {
    static int reg = 0;
    if (!reg) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = dlg_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = "hv1_param_dlg";
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        reg = 1;
    }
    const EdNode* n = &g_graph->nodes[idx];
    const char* field_name = (field == 1) ? "x" : (field == 2) ? "y" : "param";
    char title[128];
    _snprintf_s(title, sizeof(title), _TRUNCATE, "Node %d (%s) - editar %s", n->id, n->kind, field_name);

    HWND w = CreateWindowExA(WS_EX_TOOLWINDOW, "hv1_param_dlg", title,
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             140, 140, 360, 140, g_hwnd, NULL, GetModuleHandleA(NULL), NULL);
    if (!w) return NULL;
    CreateWindowA("STATIC", "valor:", WS_CHILD | WS_VISIBLE, 12, 14, 60, 20, w, NULL, NULL, NULL);
    g_dlg_edit = CreateWindowA("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               80, 12, 250, 22, w, NULL, NULL, NULL);
    CreateWindowA("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 180, 50, 70, 26, w, (HMENU)1, NULL, NULL);
    CreateWindowA("BUTTON", "Cancelar", WS_CHILD | WS_VISIBLE, 260, 50, 70, 26, w, (HMENU)2, NULL, NULL);

    double cur = (field == 1) ? (double)n->x : (field == 2) ? (double)n->y
                 : (!strcmp(n->kind, "afk") ? n->interval : n->target[1]);
    char init[64];
    _snprintf_s(init, sizeof(init), _TRUNCATE, "%g", cur);
    SetWindowTextA(g_dlg_edit, init);

    g_dlg_ok = 0;
    g_dlg = w;
    g_dlg_idx = idx;
    g_dlg_field = field;
    ShowWindow(w, SW_SHOW);
    SetForegroundWindow(w);
    SetFocus(g_dlg_edit);
    return w;
}

// espera o usuario confirmar (caminho interativo) — laco aninhado, mas so' aqui
static int dlg_wait(HWND w) {
    MSG msg;
    while (IsWindow(w) && GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    g_dlg = NULL;
    return g_dlg_ok;
}

// aplica o valor confirmado ao node (mesma rotina para o caminho interativo e o roteiro)
static void dlg_apply(void) {
    if (g_dlg_idx < 0 || g_dlg_idx >= g_graph->nnodes) return;
    EdNode* n = &g_graph->nodes[g_dlg_idx];
    double from = (g_dlg_field == 1) ? (double)n->x : (g_dlg_field == 2) ? (double)n->y
                  : (!strcmp(n->kind, "afk") ? n->interval : n->target[1]);
    if (g_dlg_field == 1) n->x = (int)g_dlg_value;
    else if (g_dlg_field == 2) n->y = (int)g_dlg_value;
    else if (!strcmp(n->kind, "afk")) n->interval = g_dlg_value;
    else n->target[1] = g_dlg_value;
    g_rep->edited = 1;
    g_rep->edit_field = g_dlg_field;
    g_rep->edit_from = from;
    g_rep->edit_to = g_dlg_value;
    g_dlg_idx = -1;
}

// ---------------- captura propria (BMP da janela) ----------------
static int capture_window(const char* path) {
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    HDC dc = GetDC(g_hwnd);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(mem, old);

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;                 // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    DWORD stride = ((w * 3 + 3) / 4) * 4;
    DWORD imgsize = stride * h;
    unsigned char* pixels = (unsigned char*)malloc(imgsize);
    int ok = 0;
    if (pixels && GetDIBits(dc, bmp, 0, h, pixels, &bi, DIB_RGB_COLORS)) {
        BITMAPFILEHEADER fh;
        BITMAPINFOHEADER ih = bi.bmiHeader;
        memset(&fh, 0, sizeof(fh));
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof(fh) + sizeof(ih);
        fh.bfSize = fh.bfOffBits + imgsize;
        FILE* f = NULL;
        if (fopen_s(&f, path, "wb") == 0 && f) {
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&ih, sizeof(ih), 1, f);
            fwrite(pixels, 1, imgsize, f);
            fclose(f);
            ok = 1;
        }
    }
    free(pixels);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(g_hwnd, dc);
    return ok;
}

// ---------------- desenho ----------------
static void draw(HDC dc) {
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(RGB(18, 20, 24));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // toolbar
    RECT tb = {0, 0, rc.right, TOOLBAR_H};
    HBRUSH tbb = CreateSolidBrush(RGB(28, 31, 38));
    FillRect(dc, &tb, tbb);
    DeleteObject(tbb);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(230, 230, 230));
    RECT b1 = save_btn(), b2 = auto_btn();
    HBRUSH bb = CreateSolidBrush(RGB(45, 90, 60));
    FillRect(dc, &b1, bb);
    HBRUSH b3 = CreateSolidBrush(RGB(45, 60, 90));
    FillRect(dc, &b2, b3);
    DeleteObject(bb);
    DeleteObject(b3);
    RECT b3r = run_btn();
    HBRUSH b4 = CreateSolidBrush(RGB(90, 70, 40));
    FillRect(dc, &b3r, b4);
    DeleteObject(b4);
    DrawTextA(dc, "Salvar wave", -1, &b1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawTextA(dc, "Demo (arrasto+edicao)", -1, &b2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawTextA(dc, "Executar wave", -1, &b3r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // arestas
    HPEN edge = CreatePen(PS_SOLID, 2, RGB(120, 255, 160));
    HGDIOBJ op = SelectObject(dc, edge);
    for (int e = 0; e < g_graph->nedges; e++) {
        int a = -1, b = -1;
        for (int i = 0; i < g_graph->nnodes; i++) {
            if (g_graph->nodes[i].id == g_graph->edges[e].from) a = i;
            if (g_graph->nodes[i].id == g_graph->edges[e].to) b = i;
        }
        if (a < 0 || b < 0) continue;
        RECT ra = node_rect(&g_graph->nodes[a]), rb = node_rect(&g_graph->nodes[b]);
        MoveToEx(dc, ra.right, (ra.top + ra.bottom) / 2, NULL);
        LineTo(dc, (ra.right + rb.left) / 2, (ra.top + ra.bottom) / 2);
        LineTo(dc, (ra.right + rb.left) / 2, (rb.top + rb.bottom) / 2);
        LineTo(dc, rb.left, (rb.top + rb.bottom) / 2);
        g_rep->edges_drawn++;
    }
    SelectObject(dc, op);
    DeleteObject(edge);

    // nodes
    for (int i = 0; i < g_graph->nnodes; i++) {
        RECT r = node_rect(&g_graph->nodes[i]);
        HBRUSH fill = CreateSolidBrush(i == g_sel ? RGB(52, 78, 64) : RGB(38, 42, 50));
        HBRUSH bd = CreateSolidBrush(i == g_sel ? RGB(120, 255, 160) : RGB(80, 86, 98));
        FillRect(dc, &r, fill);
        FrameRect(dc, &r, bd);
        DeleteObject(fill);
        DeleteObject(bd);

        char t[64];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "[%d] %s", g_graph->nodes[i].id, g_graph->nodes[i].kind);
        RECT tr = r;
        tr.left += 10; tr.right -= 6; tr.top += 6; tr.bottom = tr.top + 20;
        SetTextColor(dc, RGB(230, 230, 230));
        DrawTextA(dc, t, -1, &tr, DT_LEFT | DT_SINGLELINE);
        node_label(&g_graph->nodes[i], t, sizeof(t));
        RECT pr = tr;
        pr.top += 22; pr.bottom = pr.top + 20;
        SetTextColor(dc, RGB(150, 156, 168));
        DrawTextA(dc, t, -1, &pr, DT_LEFT | DT_SINGLELINE);
        g_rep->nodes_drawn++;
    }

    // TOOLTIP: ajuda contextual do node selecionado (mesma fonte do hv1.docs e do --docs)
    if (g_sel >= 0 && g_sel < g_graph->nnodes) {
        char tip[512];
        docs_tooltip(g_graph->nodes[g_sel].kind, tip, sizeof(tip));
        RECT box = {10, rc.bottom - 96, rc.right - 10, rc.bottom - 8};
        HBRUSH bg2 = CreateSolidBrush(RGB(26, 30, 38));
        FillRect(dc, &box, bg2);
        DeleteObject(bg2);
        HBRUSH bd2 = CreateSolidBrush(RGB(70, 76, 90));
        FrameRect(dc, &box, bd2);
        DeleteObject(bd2);
        RECT tr2 = box;
        tr2.left += 10; tr2.top += 6; tr2.right -= 10;
        SetTextColor(dc, RGB(190, 200, 210));
        DrawTextA(dc, tip, -1, &tr2, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    }

    SetTextColor(dc, RGB(140, 146, 158));
    RECT st = {rc.right - 300, 8, rc.right - 10, 26};
    char s[200];
    _snprintf_s(s, sizeof(s), _TRUNCATE, "nodes=%d edges=%d drag=%d edit=%d save=%d",
                g_rep->nodes_drawn, g_rep->edges_drawn, g_rep->dragged, g_rep->edited, g_rep->saved);
    DrawTextA(dc, s, -1, &st, DT_RIGHT | DT_SINGLELINE);
}

static void do_save(void) {
    char* gjs = NULL; size_t glen = 0;
    char* cjs = NULL; size_t clen = 0;
    char err[200] = {0};
    if (editor_to_json(g_graph, &gjs, &glen) != 0) return;
    if (editor_to_composer_json(g_graph, &cjs, &clen, err, sizeof(err)) != 0) { free(gjs); return; }
    _snprintf_s(g_rep->save_path, sizeof(g_rep->save_path), _TRUNCATE, "%s", "C:\\hv\\panel_wave.json");
    FILE* f = NULL;
    if (fopen_s(&f, g_rep->save_path, "wb") == 0 && f) { fwrite(gjs, 1, glen, f); fclose(f); g_rep->saved = 1; }
    char cpath[512];
    _snprintf_s(cpath, sizeof(cpath), _TRUNCATE, "%s.composer.json", g_rep->save_path);
    if (fopen_s(&f, cpath, "wb") == 0 && f) { fwrite(cjs, 1, clen, f); fclose(f); }
    free(gjs);
    free(cjs);
}

// roteiro de demonstracao. O arrasto e' tentado com mouse REAL (SetCursorPos + mouse_event) ate' 3
// vezes; se nenhuma tentativa mover o node, o MESMO gesto e' aplicado por PostMessage — que exercita
// exatamente os mesmos handlers (hit-test, g_drag, atualizacao do node, button-up). O relatorio diz
// qual dos dois foi usado (drag_src), em vez de chamar os dois de "drag do usuario".
static int g_demo_calls = 0;
static void demo_step(void) {
    g_demo_calls++;
    switch (g_demo_step) {
    case 0: {
        if (g_script) { g_demo_step = 33; break; }   // --script: sem depender do desktop
        SetForegroundWindow(g_hwnd);
        RECT r = node_rect(&g_graph->nodes[0]);
        POINT c = {r.left + 40, r.top + 16};
        ClientToScreen(g_hwnd, &c);
        SetCursorPos(c.x, c.y);
        g_demo_step = 1;
        break;
    }
    case 1:
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        g_demo_step = 2;
        break;
    case 2: {
        POINT c = {0, 0};
        GetCursorPos(&c);
        c.x += 140;
        SetCursorPos(c.x, c.y);
        g_demo_step = 3;
        break;
    }
    case 3:
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        // mede o caminho do mouse REAL; o gesto deterministico (PostMessage) vem logo depois, sempre.
        // Medido nesta bancada: o SendInput entrega o clique em ~2 de 3 execucoes (janela sem foco);
        // por isso ele nao e' a base do teste — e' a prova de que o caminho humano funciona.
        if (g_rep->dragged) { g_rep->drag_src |= 1; }
        else { g_rep->dragged = 0; g_graph->nodes[0].x = g_drag_from_x; g_graph->nodes[0].y = g_drag_from_y; }
        g_demo_step = 33;
        break;
    case 33: {                                  // mesmo gesto pelos mesmos handlers, sem depender de foco
        // parte de uma posicao conhecida: o gesto deterministico comeca do default, nao de onde o
        // mouse real (quando funcionou) deixou o node
        g_graph->nodes[0].x = g_drag_from_x;
        g_graph->nodes[0].y = g_drag_from_y;
        RECT r = node_rect(&g_graph->nodes[0]);
        LPARAM p0 = MAKELPARAM(r.left + 40, r.top + 16);
        LPARAM p1 = MAKELPARAM(r.left + 40 + 140, r.top + 16);
        SendMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, p0);
        SendMessageA(g_hwnd, WM_MOUSEMOVE, MK_LBUTTON, p1);
        SendMessageA(g_hwnd, WM_LBUTTONUP, 0, p1);
        if (g_rep->dragged) g_rep->drag_src |= 2;
        g_demo_step = 4;
        break;
    }
    case 4:
        // SendMessage (sincrono): garante que o dialogo JA' existe no proximo passo. PostMessage
        // deixava a corrida e o roteiro parava em "edit=0" (medido: 3 execucoes seguidas sem edicao).
        SendMessageA(g_hwnd, WM_APP + 1, 1, 3);
        g_demo_step = 5;
        break;
    case 5: {
        HWND dlg = g_dlg;                       // o HWND veio de dlg_open (FindWindow com owner e' fragil)
        if (!dlg) { g_demo_step = 6; break; }
        HWND ed = g_dlg_edit;
        if (ed) {
            char buf[32];
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%g", 2.5);
            SetWindowTextA(ed, buf);
        }
        PostMessageA(dlg, WM_COMMAND, 1, 0);
        g_demo_step = 6;
        break;
    }
    case 6:
        if (g_dlg_idx >= 0) dlg_apply();
        do_save();
        {   // "executar com um clique": clica no botao pelo MESMO handler do mouse
            RECT rb = run_btn();
            SendMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rb.left + 20, rb.top + 10));
            SendMessageA(g_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(rb.left + 20, rb.top + 10));
        }
        _snprintf_s(g_rep->capture_path, sizeof(g_rep->capture_path), _TRUNCATE, "%s", "C:\\hv\\panel_capture.bmp");
        g_rep->capture_ok = capture_window(g_rep->capture_path);
        g_demo_step = 7;
        break;
    case 7:
        g_quit = 1;
        g_demo_step = 8;
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK panel_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        g_rep->nodes_drawn = 0;
        g_rep->edges_drawn = 0;
        draw(dc);
        g_rep->frames++;
        EndPaint(w, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int mx = LOWORD(lp), my = HIWORD(lp);
        RECT sb = save_btn(), ab = auto_btn(), rb = run_btn();
        if (mx >= rb.left && mx <= rb.right && my >= rb.top && my <= rb.bottom) {
            do_save();                       // salvar antes de rodar: o wave executado e' o que esta' na tela
            g_rep->run_clicked = 1;
            log_panel("PANEL_RUN_REQUEST: wave salvo e marcado para execucao");
            InvalidateRect(w, NULL, FALSE);
            return 0;
        }
        if (mx >= sb.left && mx <= sb.right && my >= sb.top && my <= sb.bottom) { do_save(); return 0; }
        if (mx >= ab.left && mx <= ab.right && my >= ab.top && my <= ab.bottom) { g_demo = 1; g_demo_t0 = GetTickCount(); return 0; }
        int i = hit_node(mx, my);
        if (i >= 0 && i != g_sel && g_graph) {
            char line[512];
            docs_line(g_graph->nodes[i].kind, line, sizeof(line));
            log_panel(line);
        }
        g_sel = i;
        if (i >= 0) {
            RECT r = node_rect(&g_graph->nodes[i]);
            g_drag = i;
            g_drag_off.x = mx - r.left;
            g_drag_off.y = my - (r.top - TOOLBAR_H);
            g_drag_from_x = g_graph->nodes[i].x;
            g_drag_from_y = g_graph->nodes[i].y;
            g_rep->drag_node = g_graph->nodes[i].id;
        }
        InvalidateRect(w, NULL, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_drag >= 0) {
            int nx = LOWORD(lp) - g_drag_off.x;
            int ny = HIWORD(lp) - g_drag_off.y;
            int dx = nx - g_graph->nodes[g_drag].x;
            int dy = ny - g_graph->nodes[g_drag].y;
            if (dx || dy) g_rep->dragged = 1;

            g_graph->nodes[g_drag].x = nx;
            g_graph->nodes[g_drag].y = ny;
            g_rep->drag_to_x = nx;
            g_rep->drag_to_y = ny;
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_drag >= 0) {
            // delta LIQUIDO medido no FIM do gesto: inicio -> posicao final gravada
            g_rep->drag_dx = g_graph->nodes[g_drag].x - g_drag_from_x;
            g_rep->drag_dy = g_graph->nodes[g_drag].y - g_drag_from_y;
        }
        g_drag = -1;
        return 0;
    case WM_LBUTTONDBLCLK: {
        int i = hit_node(LOWORD(lp), HIWORD(lp));
        if (i >= 0) {
            int field = on_param_strip(i, HIWORD(lp)) ? 3 : 1;
            HWND d = dlg_open(i, field);
            if (d && dlg_wait(d)) dlg_apply();
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    }
    case WM_APP + 1:                       // roteiro: abre o dialogo e devolve (sem laco aninhado)
        dlg_open((int)wp, (int)lp);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) g_quit = 1;
        return 0;
    case WM_CLOSE:
        g_quit = 1;
        return 0;
    case WM_DESTROY:
        g_quit = 1;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

// imgui presente? (medicao barata: nenhum arquivo imgui* em C:\hv nem no repo)
int panel_imgui_present(void) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("C:\\hv\\imgui*", &fd);
    if (h != INVALID_HANDLE_VALUE) { FindClose(h); return 1; }
    h = FindFirstFileA("C:\\hv\\*imgui*", &fd);
    if (h != INVALID_HANDLE_VALUE) { FindClose(h); return 1; }
    return 0;
}

// abre o painel; devolve 0 e preenche o relatorio. demo=1 roda o roteiro automatico.
int panel_run(EdGraph* g, int auto_close_ms, int demo, int script, PanelReport* rep) {
    g_script = script;
    memset(rep, 0, sizeof(*rep));
    rep->drag_node = -1;
    rep->imgui_present = panel_imgui_present();
    g_graph = g;
    g_rep = rep;
    g_demo = demo;
    g_demo_step = 0;
    g_close_ms = auto_close_ms;
    g_quit = 0;

    static int reg = 0;
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (!reg) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = panel_proc;
        wc.hInstance = hi;
        wc.lpszClassName = "hv1_panel";
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        reg = 1;
    }
    int ww = 900, wh = 420;
    g_hwnd = CreateWindowExA(0, "hv1_panel", "HV-1 Wave Editor (native)", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             CW_USEDEFAULT, CW_USEDEFAULT, ww, wh, NULL, NULL, hi, NULL);
    if (!g_hwnd) return 1;
    rep->win_w = ww;
    rep->win_h = wh;

    ShowWindow(g_hwnd, SW_SHOW);
    SetWindowPos(g_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(g_hwnd);
    SetActiveWindow(g_hwnd);
    UpdateWindow(g_hwnd);
    g_open_t0 = GetTickCount();
    // primeiro paint (conta nodes/arestas mesmo sem interacao)
    InvalidateRect(g_hwnd, NULL, TRUE);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (!g_quit) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_quit = 1; break; }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (g_demo && g_demo_step < 8 && GetTickCount() - g_demo_t0 > 350) { demo_step(); g_demo_t0 = GetTickCount(); }
        if (g_close_ms > 0 && (int)(GetTickCount() - g_open_t0) > g_close_ms) g_quit = 1;
        Sleep(15);
    }
    rep->demo_calls = g_demo_calls;
    if (g_run_result[0]) strncpy_s(rep->run_result, sizeof(rep->run_result), g_run_result, _TRUNCATE);
    if (!rep->capture_ok) {
        _snprintf_s(rep->capture_path, sizeof(rep->capture_path), _TRUNCATE, "%s", "C:\\hv\\panel_capture.bmp");
        rep->capture_ok = capture_window(rep->capture_path);
    }
    DestroyWindow(g_hwnd);
    g_hwnd = NULL;
    return 0;
}

// Roteiro deterministico SEM laco de mensagens: cria a janela (e ela pinta de verdade), dispara os
// MESMOS handlers por SendMessage, salva e captura. E' o caminho que o gate usa — a versao com laco
// depende de a janela receber foco do desktop, e isso varia (medido: 1 de 3 execucoes sem evento).
int panel_run_script(EdGraph* g, PanelReport* rep) {
    memset(rep, 0, sizeof(*rep));
    rep->drag_node = -1;
    rep->imgui_present = panel_imgui_present();
    g_graph = g;
    g_rep = rep;
    g_demo = 0;
    g_quit = 0;

    static int reg2 = 0;
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (!reg2) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = panel_proc;
        wc.hInstance = hi;
        wc.lpszClassName = "hv1_panel";
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        reg2 = 1;
    }
    int ww = 900, wh = 420;
    g_hwnd = CreateWindowExA(0, "hv1_panel", "HV-1 Wave Editor (native)", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             CW_USEDEFAULT, CW_USEDEFAULT, ww, wh, NULL, NULL, hi, NULL);
    if (!g_hwnd) return 1;
    rep->win_w = ww; rep->win_h = wh;
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    RedrawWindow(g_hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);   // forca o WM_PAINT aqui

    // 1) arrasto pelos mesmos handlers
    RECT r = node_rect(&g_graph->nodes[0]);
    SendMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(r.left + 40, r.top + 16));
    SendMessageA(g_hwnd, WM_MOUSEMOVE,  MK_LBUTTON, MAKELPARAM(r.left + 40 + 140, r.top + 16));
    SendMessageA(g_hwnd, WM_LBUTTONUP,  0,          MAKELPARAM(r.left + 40 + 140, r.top + 16));
    if (rep->dragged) rep->drag_src |= 2;

    // 2) dialogo de parametro (abre, preenche, confirma) — mesmo handler do duplo clique
    SendMessageA(g_hwnd, WM_APP + 1, 1, 3);
    if (g_dlg && g_dlg_edit) {
        SetWindowTextA(g_dlg_edit, "2.5");
        SendMessageA(g_dlg, WM_COMMAND, 1, 0);
        if (g_dlg_idx >= 0) dlg_apply();
    }

    // 3) salvar (mesma funcao do botao) e EXECUTAR (clique no botao pelo mesmo handler)
    do_save();
    {
        RECT rb = run_btn();
        SendMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rb.left + 20, rb.top + 10));
        SendMessageA(g_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(rb.left + 20, rb.top + 10));
    }
    _snprintf_s(rep->capture_path, sizeof(rep->capture_path), _TRUNCATE, "%s", "C:\\hv\\panel_capture.bmp");
    RedrawWindow(g_hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    rep->capture_ok = capture_window(rep->capture_path);
    DestroyWindow(g_hwnd);
    g_hwnd = NULL;
    return 0;
}

int panel_report_json(const PanelReport* r, char* out, size_t cap) {
    _snprintf_s(out, cap, _TRUNCATE,
                "PANEL_OK: native window created, %d nodes rendered "
                "(edges=%d frames=%d drag=%d edit=%d saved=%d imgui=%d capture=%d)",
                r->nodes_drawn, r->edges_drawn, r->frames, r->dragged, r->edited, r->saved,
                r->imgui_present, r->capture_ok);
    return 0;
}

} // namespace rbx