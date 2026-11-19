// bridge_target.cpp — ALVO DE BANCADA da Ponte In-Process (hv-1 v1.9).
//
// Papel: ser o "processo hospedeiro do jogo" do teste SEM o RobloxPlayerBeta (que e' protegido e nao
// aceita execucao de codigo estrangeiro — ver docs/analysis/inprocess-primitive.md). Este alvo monta
// uma arvore de instancias FALSA, no MESMO LAYOUT DE OFFSETS do cliente (rbx_offsets.h), e a mantem
// viva em memoria. Assim a Ponte e' medida de verdade: o canal UM abre, o DataModel e' encontrado, o
// Service Router resolve `Players`, o HumanoidRootPart e' localizado e o CFrame e' lido/escrito por
// offset COM READBACK sobre a memoria de OUTRO processo.
//
// Prova independente: o proprio alvo imprime a posicao do HRP antes e depois. Nao se trata de
// "confiar no log do escritor" — o alvo relata o que esta' na memoria dele.
//
// Uso: bridge_target.exe [late_ms]
//   late_ms > 0: adiciona um SEGUNDO Player depois de late_ms (exercita o Event Bus no caminho vivo,
//                sem depender de tempo de rede).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "rbx_offsets.h"

static char g_dir[MAX_PATH] = "C:\\hv\\native";

// ---------------- std::string do MSVC (leiaute usado por read_str/read_msvc_str) ----------------
// +0x00 ptr (ou SSO) | +0x10 len | +0x18 cap
struct MStr { char buf[16]; unsigned long long len, cap; };
static void mset(MStr* s, const char* v) {
    memset(s, 0, sizeof(*s));
    size_t n = strlen(v);
    if (n < 16) { memcpy(s->buf, v, n); s->len = n; s->cap = 15; }
    else {
        char* p = (char*)malloc(n + 1);
        memcpy(p, v, n + 1);
        *(char**)s = p;
        s->len = n; s->cap = n;
    }
}

#define INST_SIZE 0x300
struct Children  { unsigned long long begin, end; };
struct ClassDesc { unsigned long long pad0; MStr* name; };

static unsigned char* new_inst(ClassDesc* cd, MStr* nm) {
    unsigned char* p = (unsigned char*)calloc(1, INST_SIZE);
    *(unsigned long long*)(p + OFF_INST_CLASSDESC) = (unsigned long long)cd;
    *(unsigned long long*)(p + OFF_INST_NAME)      = (unsigned long long)nm;
    return p;
}
static void set_parent(unsigned char* p, unsigned char* par)     { *(unsigned long long*)(p + OFF_INST_PARENT) = (unsigned long long)par; }
static void set_children(unsigned char* p, unsigned char** kids, int n, int cap) {
    Children* c = (Children*)malloc(sizeof(Children));
    unsigned char** arr = (unsigned char**)calloc((size_t)(cap > 0 ? cap : 1), sizeof(void*));
    for (int i = 0; i < n; i++) arr[i] = kids[i];
    c->begin = (unsigned long long)arr;
    c->end   = (unsigned long long)(arr + n);
    *(unsigned long long*)(p + OFF_INST_CHILDREN) = (unsigned long long)c;
}
static void grow_children(unsigned char* p, unsigned char* extra) {
    Children* c = (Children*)*(unsigned long long*)(p + OFF_INST_CHILDREN);
    if (!c) return;
    unsigned char** arr = (unsigned char**)c->begin;
    unsigned long long n = (c->end - c->begin) / 8;
    arr[n] = extra;
    c->end = c->begin + (n + 1) * 8;
}
// v1.18: tira um filho da lista (o "jogador saiu"). O engine nao tem sinal de remocao — a Ponte detecta
// por DIFF, entao a bancada precisa saber SIMULAR a saida para o gate medir o PlayerRemoving.
static void shrink_children_to(unsigned char* p, int keep) {
    Children* c = (Children*)*(unsigned long long*)(p + OFF_INST_CHILDREN);
    if (!c) return;
    if (keep < 0) keep = 0;
    c->end = c->begin + (unsigned long long)keep * 8;
}

static ClassDesc* mkclass(const char* name) {
    static MStr pool[64]; static int np = 0;
    static ClassDesc cdp[64]; static int nc = 0;
    MStr* s = &pool[np++];
    mset(s, name);
    ClassDesc* cd = &cdp[nc++];
    cd->pad0 = 0; cd->name = s;
    return cd;
}
static MStr* mkname(const char* name) {
    static MStr pool[64]; static int np = 0;
    MStr* s = &pool[np++];
    mset(s, name);
    return s;
}

static unsigned char* g_hrp;
static float* g_pos = NULL;      // 3 floats em OFF_PRIM_POS do primitivo
static float* g_rot = NULL;      // 9 floats em OFF_PRIM_ROT
static unsigned char* g_players;

static void show_pos(const char* tag) {
    if (!g_pos) return;
    printf("%s pos=%.2f,%.2f,%.2f\n", tag, g_pos[0], g_pos[1], g_pos[2]);
    fflush(stdout);
}

// ---- v1.12: "RenderLoop" do hospedeiro de bancada ---------------------------------------------
// Este e' o tick que o modulo nativo hooka (MinHook): o pump da Ponte passa a rodar DENTRO do loop
// do alvo, no mesmo processo. O endereco e' publicado em <dir>\tick.addr para o DLL encontrar a
// funcao sem depender de tabela de export do executavel.
static volatile long g_render_frames = 0;
static volatile unsigned int g_render_acc = 0;
// __declspec(noinline): MEDIDO — sem isso o MSVC inlina esta funcao no laco e o endereco que o
// modulo nativo hooka deixa de ser o que o laco chama (ticks=0 no DLL com o hook "armado").
__declspec(noinline) unsigned int __stdcall HvRenderTick(unsigned int frame) {
    g_render_frames++;
    g_render_acc = g_render_acc + frame;
    return frame + 1;
}
static int g_pos_changed = 0;
static void publish_tick_addr(const char* dir) {
    CreateDirectoryA(dir, NULL);
    char p[MAX_PATH];
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s/tick.addr", dir);
    FILE* f = NULL;
    if (fopen_s(&f, p, "wb") == 0 && f) {
        fprintf(f, "tick=0x%llX\nbase=0x%llX\n", (unsigned long long)(uintptr_t)&HvRenderTick,
                (unsigned long long)(uintptr_t)GetModuleHandleA(NULL));
        fclose(f);
    }
    printf("TARGET RENDERLOOP addr=0x%llX dir=%s\n", (unsigned long long)(uintptr_t)&HvRenderTick, dir);
    fflush(stdout);
}

int main(int argc, char** argv) {
    int late_ms = (argc > 1) ? atoi(argv[1]) : 0;
    if (argc > 2 && argv[2][0]) strncpy_s(g_dir, sizeof(g_dir), argv[2], _TRUNCATE);
    unsigned long long base = (unsigned long long)GetModuleHandleA(NULL);

    // ---- instancias ----
    unsigned char* dm    = new_inst(mkclass("DataModel"), mkname("Game"));
    unsigned char* ws    = new_inst(mkclass("Workspace"), mkname("Workspace"));
    unsigned char* plsvc = new_inst(mkclass("Players"),   mkname("Players"));
    // v1.30: um DataModel real tem os 4 servicos; a bancada so' criava 2 e o fallback do roteador para
    // heap=host era CORRETO para um alvo pobre (medido: 2/4 no bait v129). Fixture passa a refletir o real.
    unsigned char* rsvc  = new_inst(mkclass("ReplicatedStorage"), mkname("ReplicatedStorage"));
    unsigned char* runsvc= new_inst(mkclass("RunService"),        mkname("RunService"));
    unsigned char* p1    = new_inst(mkclass("Player"),    mkname("Jogador1"));
    unsigned char* p2    = new_inst(mkclass("Player"),    mkname("Jogador2"));
    unsigned char* chr   = new_inst(mkclass("Model"),     mkname("Character"));
    unsigned char* hrp   = new_inst(mkclass("Part"),      mkname("HumanoidRootPart"));
    unsigned char* cam   = new_inst(mkclass("Camera"),    mkname("Camera"));

    // Camera (v1.13: o smoke move workspace.CurrentCamera; o engine guarda a posicao em OFF_CAM_POS)
    float* campos = (float*)(cam + OFF_CAM_POS);
    campos[0] = 5.0f; campos[1] = 5.0f; campos[2] = 5.0f;

    // primitivo do HRP: rot (9 floats @OFF_PRIM_ROT) + pos (3 floats @OFF_PRIM_POS)
    unsigned char* prim = (unsigned char*)calloc(1, 0x200);
    *(unsigned long long*)(hrp + OFF_PART_PRIM) = (unsigned long long)prim;
    g_rot = (float*)(prim + OFF_PRIM_ROT);
    g_pos = (float*)(prim + OFF_PRIM_POS);
    g_rot[0] = 1; g_rot[4] = 1; g_rot[8] = 1;
    g_pos[0] = 12.0f; g_pos[1] = 3.0f; g_pos[2] = -7.0f;

    // parentesco / filhos
    unsigned char* dmkids[4]   = { plsvc, ws, rsvc, runsvc };
    unsigned char* plkids[2]   = { p1, NULL };
    unsigned char* chkkids[1]  = { hrp };
    unsigned char* wskids[1]   = { cam };
    set_children(&dm[0], dmkids, 4, 4);
    set_children(&plsvc[0], plkids, 1, 2);        // capacidade 2: o 2o jogador entra depois
    set_children(&chr[0], chkkids, 1, 1);
    set_children(&ws[0], wskids, 1, 1);
    set_parent(plsvc, dm); set_parent(ws, dm); set_parent(cam, ws);
    set_parent(rsvc, dm); set_parent(runsvc, dm);
    *(unsigned long long*)(ws + OFF_WS_CAMERA) = (unsigned long long)cam;   // workspace.CurrentCamera
    set_parent(p1, plsvc); set_parent(p2, plsvc);
    set_parent(chr, p1);   set_parent(hrp, chr);
    *(unsigned long long*)(dm + OFF_DM_WORKSPACE)   = (unsigned long long)ws;
    *(unsigned long long*)(plsvc + OFF_PLAYERS_LOCAL) = (unsigned long long)p1;
    *(unsigned long long*)(p1 + OFF_PLAYER_CHAR)    = (unsigned long long)chr;
    *(unsigned long long*)(p1 + OFF_PLAYER_USERID)  = 4960247074ULL;
    *(unsigned long long*)(p2 + OFF_PLAYER_CHAR)    = 0;   // 2o jogador ainda sem personagem
    g_hrp = hrp; g_players = plsvc;

    // ---- cadeia do DataModel: base+OFF_FDM_PTR -> +OFF_FDM_REALDM ----
    // O offset e' relativo ao IMAGE BASE do modulo (0x8f8e968 = ~150 MB). Reservamos a regiao e
    // ancoramos a cadeia nela: e' o unico jeito de exercitar o caminho real de `datamodel()`.
    // ATENCAO MEDIDA: VirtualAlloc arredonda o endereco pedido para BAIXO ate' a granularidade de
    // alocacao (64 KiB) e devolve o inicio da reserva — a 1a versao reservava 0x1000 bytes e escrevia
    // o ponteiro no ENDERECO DEVOLVIDO, que nao era base+OFF_FDM_PTR (a leitura lia pagina limpa e o
    // DataModel saia 0). Correcao: reservar 64 KiB + 1 pagina e escrever no endereco EXATO.
    unsigned char* want = (unsigned char*)(base + OFF_FDM_PTR);
    unsigned char* holder = (unsigned char*)VirtualAlloc((LPVOID)want, 0x10000 + 0x1000,
                                                        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!holder) {
        printf("TARGET_FAIL: VirtualAlloc em base+0x%X falhou (err=%lu)\n", (unsigned)OFF_FDM_PTR, GetLastError());
        return 2;
    }
    unsigned char* fdm = (unsigned char*)calloc(1, 0x400);
    *(unsigned long long*)want = (unsigned long long)fdm;       // endereco EXATO, nao o devolvido
    *(unsigned long long*)(fdm + OFF_FDM_REALDM) = (unsigned long long)dm;

    printf("TARGET pid=%lu\n", GetCurrentProcessId());
    printf("TARGET base=0x%llX\n", base);
    printf("TARGET dm=0x%llX players=0x%llX lp=0x%llX character=0x%llX hrp=0x%llX prim=0x%llX\n",
           (unsigned long long)dm, (unsigned long long)plsvc, (unsigned long long)p1,
           (unsigned long long)chr, (unsigned long long)hrp, (unsigned long long)prim);
    printf("TARGET fdm_slot=0x%llX (reserva=0x%llX)\n", (unsigned long long)want, (unsigned long long)holder);
    show_pos("TARGET BEFORE");
    fflush(stdout);

    // ---- v1.12/v1.13: publica o endereco do tick e entra no "RenderLoop" ----
    // O laco roda DESDE O INICIO (60 fps); o 2o jogador entra quando o tempo pedido em late_ms passa.
    // Antes o alvo dormia late_ms ANTES de entrar no laco: o ace escrevia cedo, mas o alvo so' comecava
    // a relatar a posicao 8 s depois — corrida medida no gate do v1.9 (NOW/PLAYER_ADDED ausentes).
    publish_tick_addr(g_dir);
    printf("TARGET NOW READY\n");
    fflush(stdout);
    int late_added = (late_ms <= 0);
    int leave_at = 0;                              // v1.18: instante em que o 2o jogador "sai"
    for (int i = 0; i < 4000; i++) {
        HvRenderTick((unsigned int)i);
        if (!late_added && (long long)i * 16 >= (long long)late_ms) {
            grow_children(plsvc, p2);
            printf("TARGET PLAYER_ADDED name=Jogador2 ref=0x%llX\n", (unsigned long long)p2);
            fflush(stdout);
            late_added = 1;
            leave_at = i + 120;                     // v1.18: ~2 s depois, Jogador2 "sai"
        }
        if (leave_at > 0 && i >= leave_at) {
            shrink_children_to(plsvc, 1);            // so' o Jogador1 fica na lista
            printf("TARGET PLAYER_REMOVED name=Jogador2 ref=0x%llX\n", (unsigned long long)p2);
            fflush(stdout);
            leave_at = 0;
        }
        if ((i % 16) == 0) {                       // ~4 Hz: relata a posicao DEPOIS que ela mudou
            if (!g_pos_changed && g_pos &&
                (fabs(g_pos[0] - 12.0f) > 0.01f || fabs(g_pos[1] - 3.0f) > 0.01f || fabs(g_pos[2] + 7.0f) > 0.01f))
                g_pos_changed = 1;
            if (g_pos_changed) show_pos("TARGET NOW");
        }
        if (GetAsyncKeyState(VK_F10) & 1) break;
        Sleep(16);
    }
    printf("TARGET RENDERLOOP frames=%ld\n", g_render_frames);
    fflush(stdout);
    return 0;
}
