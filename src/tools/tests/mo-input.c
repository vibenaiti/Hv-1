// mo-input.c — simulacao de input no nivel do OS (SendInput) p/ anti-AFK e
// movimento acionado por gatilho (T1). Lei 6: input simulado e' o UNICO
// caminho aceito; NUNCA write de memoria do jogo.
// Decisao (A3): SendInput > keybd_event/mouse_event (superset, batching,
// recomendado MS) e > Interception (driver kernel = superficie AC, sem ganho
// p/ WASD+click). Avaliacao completa em builds/001-build.md.
// AttachThreadInput/SetForegroundWindow NAO usados nesta versao — so' entram
// se o smoke A5 falhar sem eles (A8.ii); registrar no build se ocorrer.
// Uso:
//   mo-input key <vk> [hold_ms]              tecla unica (vk: 0x41 ou 65)
//   mo-input seq <vk:ms,vk:ms,...>           sequencia com hold por item
//   mo-input wasd <w|a|s|d> <hold_ms>        wrapper WASD
//   mo-input mouse <dx> <dy>                 movimento relativo
//   mo-input click [left|right] [n]          click/gatilho
//   mo-input antiafk <intervalo_s> <duracao_min>
//       loop anti-AFK COM JITTER OBRIGATORIO (spec A2): intervalo base +-20%
//       aleatorio, holds variados por iteracao (W 240-360ms, A/D 160-240ms
//       alternando direcao), jiggle de mouse nao-linear (1-2 eventos,
//       dx/dy em +/-3px), heartbeat com timestamp + parametros sorteados.
// Destacar via WMI p/ sobreviver ao SSH:
//   wmic process call create "cmd /c C:\hv\mo-input.exe antiafk 120 20"
// CLEANUP OBRIGATORIO ao fim da janela (A9/E1): taskkill /F /IM mo-input.exe
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <tlhelp32.h>
#include <process.h>

// RNG xorshift32 (nao cripto; so' p/ jitter anti-periodicidade)
static uint32_t g_rng;
static void rng_seed(void)
{
    uint64_t t = GetTickCount64();
    g_rng = (uint32_t)(t ^ (t >> 32)) ^ (GetCurrentProcessId() * 2654435761u);
    if (!g_rng) g_rng = 0x9E3779B9u;
}
static uint32_t rng_next(void)
{
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return x;
}
static int rng_range(int lo, int hi)   // [lo, hi] inclusive
{
    if (hi <= lo) return lo;
    return lo + (int)(rng_next() % (uint32_t)(hi - lo + 1));
}

static int send_key(uint16_t vk, int hold_ms)
{
    INPUT dn, up;
    memset(&dn, 0, sizeof(dn));
    memset(&up, 0, sizeof(up));
    dn.type = INPUT_KEYBOARD; dn.ki.wVk = vk;
    up.type = INPUT_KEYBOARD; up.ki.wVk = vk; up.ki.dwFlags = KEYEVENTF_KEYUP;
    if (SendInput(1, &dn, sizeof(INPUT)) != 1) {
        fprintf(stderr, "SendInput keydown vk=0x%02X falhou err=%lu\n", vk, GetLastError());
        return 0;
    }
    if (hold_ms > 0) Sleep((DWORD)hold_ms);
    if (SendInput(1, &up, sizeof(INPUT)) != 1) {
        fprintf(stderr, "SendInput keyup vk=0x%02X falhou err=%lu\n", vk, GetLastError());
        return 0;
    }
    return 1;
}

static int send_mouse_move(int dx, int dy)
{
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx; in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;   // relativo
    if (SendInput(1, &in, sizeof(INPUT)) != 1) {
        fprintf(stderr, "SendInput mouse falhou err=%lu\n", GetLastError());
        return 0;
    }
    return 1;
}

static int send_click(int right, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        INPUT ev[2];
        memset(ev, 0, sizeof(ev));
        ev[0].type = INPUT_MOUSE;
        ev[0].mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        ev[1].type = INPUT_MOUSE;
        ev[1].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        if (SendInput(2, ev, sizeof(INPUT)) != 2) {
            fprintf(stderr, "SendInput click falhou err=%lu\n", GetLastError());
            return 0;
        }
        if (i + 1 < n) Sleep((DWORD)rng_range(60, 140));
    }
    return 1;
}

static uint16_t vk_of_dir(char c)
{
    switch (c) {
    case 'w': case 'W': return 0x57;
    case 'a': case 'A': return 0x41;
    case 's': case 'S': return 0x53;
    case 'd': case 'D': return 0x44;
    }
    return 0;
}

static int antiafk(int interval_s, int dur_min)
{
    uint64_t t_end = GetTickCount64() + (uint64_t)dur_min * 60ULL * 1000ULL;
    int iter = 0, strafe = 0, jig_ok = 1;   // REV5/R5-1: jiggle degrade; estado no escopo da funcao (persiste entre iteracoes)
    printf("antiafk: base=%ds jitter=+-20%% duracao=%dmin (W 240-360ms, A/D 160-240ms, jig 1-2x +/-3px)\n",
           interval_s, dur_min);
    while (GetTickCount64() < t_end) {
        int wait_s  = rng_range(interval_s * 80 / 100, interval_s * 120 / 100);
        int hold_w  = rng_range(240, 360);
        int hold_ad = rng_range(160, 240);
        int njig    = rng_range(1, 2);
        char dir    = (strafe++ & 1) ? 'D' : 'A';
        int j;
        SYSTEMTIME st;
        Sleep((DWORD)wait_s * 1000);
        if (GetTickCount64() >= t_end) break;
        GetLocalTime(&st);
        printf("[%02d:%02d:%02d] iter=%d wait=%ds W(%dms) %c(%dms) jig=",
               st.wHour, st.wMinute, st.wSecond, iter, wait_s, hold_w, dir, hold_ad);
        if (jig_ok) printf("%dx", njig); else printf("off");
        if (!send_key(0x57, hold_w)) return 1;
        Sleep((DWORD)rng_range(80, 200));
        if (!send_key(vk_of_dir(dir), hold_ad)) return 1;
        Sleep((DWORD)rng_range(60, 160));
        if (jig_ok) {
            for (j = 0; j < njig; j++) {
                int dx = rng_range(-3, 3); if (!dx) dx = 1;
                int dy = rng_range(-3, 3); if (!dy) dy = -1;
                if (!send_mouse_move(dx, dy)) {
                    // REV5/R5-2: err real ja' logado por send_mouse_move; NAO reler GetLastError
                    fprintf(stderr, "antiafk: jiggle desativado; teclado continua (1x)\n");
                    jig_ok = 0;
                    break;
                }
                Sleep((DWORD)rng_range(30, 90));
            }
        }
        printf(" ok\n");
        iter++;
    }
    printf("antiafk: fim (%d iteracoes)\n", iter);
    return 0;
}

// [plano 002 REV5] Resolucao LAZY do processo: so' nome/imagem, NUNCA handle,
// sem OpenProcess no alvo. Kill so' do heartbeat (PID proprio) no cleanup.
static uint32_t pid_from_name(const char* name)
{
    uint32_t pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 pe;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}
static int heartbeat_mode(uint32_t target_pid)
{
    printf("heartbeat: watch PID=%u (snapshot apenas, sem handle no alvo)\n", target_pid);
    for (;;) {
        Sleep(1000);
        if (pid_from_name("VALORANT-Win64-Shipping.exe") != target_pid) {
            printf("heartbeat: alvo saiu -> fim\n");
            break;
        }
    }
    return 0;
}
static int afk_mode(uint32_t target_pid, int minutes, const char* mode, int count, int rest_s)
{
    uint64_t t_end = GetTickCount64() + (uint64_t)minutes * 60ULL * 1000ULL;
    int iter = 0, jig_ok = 1, rc = 0;
    char pid_text[16];
    HANDLE hb;
    snprintf(pid_text, sizeof(pid_text), "%u", target_pid);
    hb = (HANDLE)_spawnl(_P_NOWAIT, "C:\\hv\\mo-input.exe", "mo-input.exe", "heartbeat", pid_text, NULL);
    if (hb == (HANDLE)-1) { fprintf(stderr, "afk: heartbeat spawn falhou\n"); return 1; }
    printf("afk: PID=%u dur=%dmin modo=%s count=%d rest=%ds\n", target_pid, minutes, mode, count, rest_s);
    while (GetTickCount64() < t_end) {
        int wait_s = rng_range(rest_s * 80 / 100, rest_s * 120 / 100);
        int j;
        SYSTEMTIME st;
        Sleep((DWORD)wait_s * 1000);
        if (GetTickCount64() >= t_end) break;
        if (WaitForSingleObject(hb, 0) == WAIT_OBJECT_0) {
            printf("afk: heartbeat morreu (alvo saiu)\n");
            rc = 1;
            break;
        }
        GetLocalTime(&st);
        printf("[%02d:%02d:%02d] iter=%d wait=%ds ", st.wHour, st.wMinute, st.wSecond, iter, wait_s);
        {
            int action_ok = 1;
            if (!_stricmp(mode, "mouse")) {
                if (jig_ok) {
                    for (j = 0; j < count; j++) {
                        int dx = rng_range(-6, 6); if (!dx) dx = 3;
                        int dy = rng_range(-4, 4); if (!dy) dy = -2;
                        printf("mouse(%d,%d) ", dx, dy);
                        if (!send_mouse_move(dx, dy)) {
                            fprintf(stderr, "afk: mouse falhou -> teclado W continua\n");
                            jig_ok = 0;
                            break;
                        }
                        Sleep((DWORD)rng_range(40, 120));
                    }
                } else printf("mouse=off ");
                printf("W/A ");
                action_ok = send_key(0x57, 300);
                Sleep((DWORD)rng_range(120, 260));
                if (!send_key(vk_of_dir('a'), 200)) action_ok = 0;
            } else if (!_stricmp(mode, "wasd")) {
                printf("W/Ax%d ", count);
                for (j = 0; j < count && action_ok; j++) {
                    action_ok = send_key(0x57, rng_range(240, 360));
                    Sleep((DWORD)rng_range(100, 220));
                    if (!send_key(vk_of_dir((j & 1) ? 'd' : 'a'), rng_range(160, 240))) action_ok = 0;
                }
            } else if (!_stricmp(mode, "key")) {
                printf("SPACEx%d ", count);
                for (j = 0; j < count && action_ok; j++)
                    action_ok = send_key(0x20, rng_range(40, 90));
            } else {
                printf("clickx%d ", count);
                action_ok = send_click(0, count);
            }
            if (!action_ok) {
                fprintf(stderr, "afk: acao de input falhou; encerrando sem declarar sucesso\n");
                rc = 1;
                break;
            }
        }
        printf(" ok\n");
        iter++;
    }
    printf("afk: fim (%d iteracoes)\n", iter);
    if (WaitForSingleObject(hb, 0) == WAIT_TIMEOUT) {
        DWORD hb_pid = GetProcessId(hb);
        if (hb_pid) {
            char kill[64];
            snprintf(kill, sizeof(kill), "taskkill /PID %lu /F", hb_pid);
            system(kill);
        }
    }
    CloseHandle(hb);
    return rc;
}

static void usage(void)
{
    fprintf(stderr,
        "uso: mo-input key <vk> [hold_ms]            tecla unica (vk: 0x41 ou 65)\n"
        "     mo-input seq <vk:ms,vk:ms,...>          sequencia com hold por item\n"
        "     mo-input wasd <w|a|s|d> <hold_ms>       wrapper WASD\n"
        "     mo-input mouse <dx> <dy>               movimento relativo\n"
        "     mo-input click [left|right] [n]        click/gatilho\n"
        "     mo-input mouseabs <x> <y> [click]      SetCursorPos abs (+click atomico)\n"
        "     mo-input antiafk <intervalo_s> <duracao_min>   loop COM JITTER\n"
        "     mo-input <pid> afk <min> <mouse|wasd|key|click> [count] [rest_s]  anti-AFK sessao 1\n"
        "     mo-input heartbeat <pid>                          encerra quando o PID sair\n");
}

int main(int argc, char** argv)
{
    rng_seed();
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { usage(); return 1; }

    if (_stricmp(argv[1], "key") == 0 && argc >= 3) {
        uint16_t vk = (uint16_t)strtoul(argv[2], NULL, 0);
        int hold = (argc > 3) ? atoi(argv[3]) : 50;
        if (!vk) { usage(); return 1; }
        printf("key vk=0x%02X hold=%dms\n", vk, hold);
        return send_key(vk, hold) ? 0 : 1;
    }

    if (_stricmp(argv[1], "seq") == 0 && argc >= 3) {
        // vk:ms,vk:ms,... — hold por item; sem delay extra entre itens
        char* copy = _strdup(argv[2]);
        char* tok, * ctx = NULL;
        int ok = 1;
        if (!copy) return 1;
        for (tok = strtok_s(copy, ",", &ctx); tok; tok = strtok_s(NULL, ",", &ctx)) {
            char* colon = strchr(tok, ':');
            uint16_t vk; int hold;
            if (!colon) { fprintf(stderr, "item invalido: %s\n", tok); ok = 0; break; }
            *colon = 0;
            vk = (uint16_t)strtoul(tok, NULL, 0);
            hold = atoi(colon + 1);
            printf("seq: vk=0x%02X hold=%dms\n", vk, hold);
            if (!send_key(vk, hold)) { ok = 0; break; }
        }
        free(copy);
        return ok ? 0 : 1;
    }

    if (_stricmp(argv[1], "wasd") == 0 && argc >= 4) {
        uint16_t vk = vk_of_dir(argv[2][0]);
        int hold = atoi(argv[3]);
        if (!vk || hold <= 0) { usage(); return 1; }
        printf("wasd %c hold=%dms\n", argv[2][0], hold);
        return send_key(vk, hold) ? 0 : 1;
    }

    if (_stricmp(argv[1], "mouse") == 0 && argc >= 4) {
        int dx = atoi(argv[2]), dy = atoi(argv[3]);
        printf("mouse dx=%d dy=%d\n", dx, dy);
        return send_mouse_move(dx, dy) ? 0 : 1;
    }

    if (_stricmp(argv[1], "click") == 0) {
        int right = (argc > 2 && _stricmp(argv[2], "right") == 0);
        int n = (argc > 3) ? atoi(argv[3]) : 1;
        if (n < 1) n = 1;
        printf("click %s n=%d\n", right ? "right" : "left", n);
        return send_click(right, n) ? 0 : 1;
    }

    if (_stricmp(argv[1], "mouseabs") == 0 && argc >= 4) {
        // [plano 002 REV3/Fase H-I] move ABSOLUTO via SetCursorPos — NAO passa
        // pela fila de input injetado (sem LLMHF_INJECTED no move); o click
        // opcional vai por SendInput na MESMA invocacao (atomico, sem corrida
        // entre processos — click cai exatamente onde o cursor foi posto).
        int x = atoi(argv[2]), y = atoi(argv[3]);
        int do_click = (argc > 4 && _stricmp(argv[4], "click") == 0);
        printf("mouseabs x=%d y=%d%s\n", x, y, do_click ? " click" : "");
        if (!SetCursorPos(x, y)) {
            fprintf(stderr, "SetCursorPos(%d,%d) falhou err=%lu\n", x, y, GetLastError());
            return 1;
        }
        if (do_click) {
            Sleep((DWORD)rng_range(40, 90));  // cursor aterrissa antes do click
            return send_click(0, 1) ? 0 : 1;
        }
        return 0;
    }

    if (_stricmp(argv[1], "antiafk") == 0 && argc >= 4) {
        int interval_s = atoi(argv[2]);
        int dur_min = atoi(argv[3]);
        if (interval_s < 5 || dur_min < 1) { usage(); return 1; }
        return antiafk(interval_s, dur_min);
    }

    if (_stricmp(argv[1], "heartbeat") == 0 && argc >= 3) {
        uint32_t pid = (uint32_t)strtoul(argv[2], NULL, 0);
        if (!pid) { usage(); return 1; }
        return heartbeat_mode(pid);
    }

    if (argc >= 6 && _stricmp(argv[2], "afk") == 0) {
        uint32_t pid = (uint32_t)strtoul(argv[1], NULL, 0);
        int minutes = atoi(argv[3]);
        const char* mode = argv[4];
        int count = (argc > 5) ? atoi(argv[5]) : 1;
        int rest_s = (argc > 6) ? atoi(argv[6]) : 25;
        if (!pid || minutes < 1 || minutes > 480 || count < 1 || count > 100 ||
            rest_s < 5 || rest_s > 3600 ||
            (_stricmp(mode, "mouse") && _stricmp(mode, "wasd") &&
             _stricmp(mode, "key") && _stricmp(mode, "click"))) {
            usage();
            return 1;
        }
        return afk_mode(pid, minutes, mode, count, rest_s);
    }

    usage();
    return 1;
}
