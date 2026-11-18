// rbx_panel.h — Native UI (janela Win32/GDI) do editor de nodes. Sem dependencia de Lua, sem ImGui
// (medido: nenhum arquivo imgui* no repo/bancada). O hv_dr linka este modulo para `--panel`.
#pragma once
#include <stddef.h>
#include "rbx_editor.h"

namespace rbx {

struct PanelReport {
    int  nodes_drawn, edges_drawn, frames;
    int  dragged, edited, saved;
    int  win_w, win_h;
    int  imgui_present;
    char save_path[512];
    char capture_path[512];
    int  capture_ok;
    int  edit_field;
    double edit_from, edit_to;
    int  drag_node;
    int  drag_dx, drag_dy;
    int  drag_to_x, drag_to_y;
    int  drag_src;            // 1 = SendInput (mouse real) | 2 = PostMessage (mesmos handlers)
    int  demo_calls;          // quantas vezes o roteiro rodou (diagnostico do gate)
    int  run_clicked;         // o botao [Executar wave] foi clicado
    int  ran;                 // o callback de execucao rodou (ha VM)
    char run_result[256];     // o que a execucao reportou
};

// auto_close_ms = 0 -> so' fecha com ESC/fechar; demo = 1 roda o roteiro (arrasto+edicao+salvar).
// script = 1 -> roteiro determinista (sem mouse real); 0 -> tenta o mouse real antes.
int panel_run(EdGraph* g, int auto_close_ms, int demo, int script, PanelReport* rep);
int panel_run_script(EdGraph* g, PanelReport* rep);
// o painel sinaliza (run_clicked) e quem tem VM executa depois, fora do WndProc
void panel_set_run_result(const char* txt);
int panel_report_json(const PanelReport* r, char* out, size_t cap);
int panel_imgui_present(void);

} // namespace rbx
