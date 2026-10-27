// mo-launch.c — lancador ONE-SHOT sessao 0 -> sessao 1 (plano 002 REV4, fase F).
// Substitui o schtasks /it como veiculo de lancamento do mo-input.exe
// (Lei 0c suspensa pela decisao do dono: pasta System32\Tasks corrompida,
// schtasks proibido ate o chkdsk). Este exe NAO injeta input — so' spawna.
//
// Uso:
//   mo-launch.exe                          probe estatico (imprime ambiente, exit 0)
//   mo-launch.exe [--wts] [--nowin] <exe> [args...]
//   mo-launch.exe [--wts] [--nowin] @arquivo   arquivo contem a cmdline inteira
//   mo-launch.exe --svc [@arquivo]         modo servico SCM (Caminho B correto)
//
// Flags:
//   --wts   CAMINHO B: token via WTSQueryUserToken (exige SYSTEM/SeTcb).
//   --nowin [R4-1] filho com CREATE_NO_WINDOW em vez de CREATE_NEW_CONSOLE —
//           sem hWnd o emissor de input NAO compete por foreground (hipotese H1
//           do blocker F4: janela console do emissor roubava o foreground da
//           sessao 1 e a tecla caia nela, nao no alvo). Aplicada nos DOIS call
//           sites (CreateProcessAsUserW e CreateProcessWithTokenW); as flags
//           efetivas sao impressas no log (criterio 15).
//   --svc   [R4-2] roda como servico real: main chama StartServiceCtrlDispatcher
//           e o spawn acontece dentro do ServiceMain (RegisterServiceCtrlHandlerEx
//           -> SERVICE_RUNNING -> spawn -> SERVICE_STOPPED com o win32 exit code
//           do spawn). Elimina o 1053/START_PENDING do Caminho B hack. --wts e'
//           IMPLICITO sob --svc (servico roda como SYSTEM, que tem SeTcb);
//           --wts explicito e' aceito por compatibilidade. Sob --svc, stdout/
//           stderr sao redirecionados p/ C:\hv\logs\mo-launch-svc-<ts>.log
//           (append) — servico nao tem console, sem isso nao ha' evidencia.
//           binpath: C:\hv\mo-launch.exe --svc [@arquivo]
//
// CAMINHO A (default, admin elevado via wmic): duplica o token de um processo
// da console session (preferencia explorer.exe), pega o LINKED TOKEN (paridade
// com o /rl HIGHEST do schtasks) e spawna com a API decidida por privilegio:
//   SeAssignPrimaryToken presente+enabled -> CreateProcessAsUserW
//   senao, SeImpersonate presente         -> CreateProcessWithTokenW (ESPERADO)
// A paridade /rl HIGHEST vem do linked token (passo 4), INDEPENDENTE da API.
// Caminho A atualmente BLOQUEADO na bancada: caller wmic sem SeTcbPrivilege
// -> SetTokenInformation(TokenSessionId) exit 7 (ver builds/002-session-fix.md).
//
// CAMINHO B (--wts/--svc, SOMENTE sob SYSTEM): WTSQueryUserToken(consoleId).
// Exige SeTcbPrivilege; veiculo: servico temporario sc.exe (Event 7045 —
// fallback aceito). Com --svc o servico reporta estado corretamente:
// sc start exit 0, sc query STOPPED, delete limpo, launches encadeados nao
// se contaminam.
//
// Exit codes:
//   0 ok (probe ou spawn)   1 args invalidos        2 nao elevado sem --wts
//   3 sem console session   4 sem processo na console session (deslogada?)
//   5 nenhuma API de spawn viavel (sem SeImpersonate/SeAssignPrimaryToken)
//   6 API de spawn falhou (sem retry silencioso — fallback B e' do operador)
//   7 falha na obtencao/duplicacao de token      8 falha ao ler @arquivo
//   Sob --svc: o exit code do spawn vai em dwWin32ExitCode do SERVICE_STOPPED.
#include <windows.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "user32.lib")

static const char* kPrivWatch[] = {
    "SeDebugPrivilege", "SeImpersonatePrivilege", "SeAssignPrimaryTokenPrivilege",
    "SeIncreaseQuotaPrivilege", "SeTcbPrivilege"
};
#define NPRIVWATCH (sizeof(kPrivWatch) / sizeof(kPrivWatch[0]))

// estado dos privilegios do TOKEN DO PROCESSO CORRENTE (caller do spawn)
// idx = indice em kPrivWatch; -1 ausente, 0 presente-disabled, 1 enabled
static int g_privState[NPRIVWATCH];

// ---- REV4 globals -------------------------------------------------------
static int g_noWin = 0;      // R4-1: --nowin -> CREATE_NO_WINDOW
static int g_useWts = 0;     // --wts (Caminho B); forcado a 1 sob --svc
static int g_svc = 0;        // R4-2: modo servico (ServiceMain real)
static int g_argc = 0;       // M1 (review 002c): ServiceMain recebe os
static char** g_argv = NULL; // parametros via argv do MAIN (binpath), nao
static int g_arg0 = 1;       // via argv do ServiceMain — prescrevido assim.
// M1: servico own-process (default do sc create, sem type=) + Vista+: o NOME
// da entrada da tabela de dispatch e' IGNORADO pelo SCM. Um nome global unico
// mantem tabela e RegisterServiceCtrlHandlerEx coerentes e evita "conserto"
// por servico (os servicos reais tem nomes hvl-f4ct/ce/tt/te/diag, e funciona).
static WCHAR g_serviceName[] = L"hvl-run";
static SERVICE_STATUS_HANDLE g_svcHandle = NULL;
static volatile LONG g_svcStopReq = 0;  // HandlerEx STOP = flag apenas

static void probe_privileges(HANDLE hTok)
{
    DWORD need = 0;
    int i;
    for (i = 0; i < (int)NPRIVWATCH; i++) g_privState[i] = -1;
    GetTokenInformation(hTok, TokenPrivileges, NULL, 0, &need);
    if (!need) { printf("privs: GetTokenInformation size falhou err=%lu\n", GetLastError()); return; }
    {
        TOKEN_PRIVILEGES* tp = (TOKEN_PRIVILEGES*)malloc(need);
        DWORD k;
        if (!tp) return;
        if (!GetTokenInformation(hTok, TokenPrivileges, tp, need, &need)) {
            printf("privs: query falhou err=%lu\n", GetLastError());
            free(tp); return;
        }
        printf("privs (%lu no token):\n", tp->PrivilegeCount);
        for (k = 0; k < tp->PrivilegeCount; k++) {
            char name[128]; DWORD nlen = sizeof(name);
            const char* st = (tp->Privileges[k].Attributes & SE_PRIVILEGE_ENABLED) ? "enabled" : "disabled";
            if (LookupPrivilegeNameA(NULL, &tp->Privileges[k].Luid, name, &nlen)) {
                printf("  %-32s %s\n", name, st);
                for (i = 0; i < (int)NPRIVWATCH; i++)
                    if (_stricmp(name, kPrivWatch[i]) == 0)
                        g_privState[i] = (tp->Privileges[k].Attributes & SE_PRIVILEGE_ENABLED) ? 1 : 0;
            }
        }
        free(tp);
    }
    printf("privs watchlist (fail-fast F2/A1):\n");
    for (i = 0; i < (int)NPRIVWATCH; i++)
        printf("  %-32s %s\n", kPrivWatch[i],
               g_privState[i] < 0 ? "AUSENTE" : (g_privState[i] ? "enabled" : "disabled"));
}

static void probe_static(void)
{
    HANDLE hTok = NULL;
    DWORD need = 0, consoleId;
    printf("=== mo-launch probe ===\n");
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hTok)) {
        printf("OpenProcessToken falhou err=%lu\n", GetLastError());
        return;
    }
    // usuario do token
    GetTokenInformation(hTok, TokenUser, NULL, 0, &need);
    if (need) {
        TOKEN_USER* tu = (TOKEN_USER*)malloc(need);
        if (tu && GetTokenInformation(hTok, TokenUser, tu, need, &need)) {
            WCHAR nm[256], dm[256]; DWORD nl = 256, dl = 256; SID_NAME_USE use;
            if (LookupAccountSidW(NULL, tu->User.Sid, nm, &nl, dm, &dl, &use))
                printf("user: %ls\\%ls\n", dm, nm);
        }
        free(tu);
    }
    // integridade
    need = 0;
    GetTokenInformation(hTok, TokenIntegrityLevel, NULL, 0, &need);
    if (need) {
        TOKEN_MANDATORY_LABEL* tl = (TOKEN_MANDATORY_LABEL*)malloc(need);
        if (tl && GetTokenInformation(hTok, TokenIntegrityLevel, tl, need, &need)) {
            LPSTR sidStr = NULL; DWORD rid = 0; int n;
            ConvertSidToStringSidA(tl->Label.Sid, &sidStr);
            n = *GetSidSubAuthorityCount(tl->Label.Sid);
            if (n > 0) rid = *GetSidSubAuthority(tl->Label.Sid, n - 1);
            printf("integrity: %s (RID=0x%lx -> %s)\n", sidStr ? sidStr : "?", rid,
                   rid >= 0x5000 ? "System" : rid >= 0x4000 ? "High" :
                   rid >= 0x3000 ? "Medium" : rid >= 0x2000 ? "Low" : "Untrusted");
            if (sidStr) LocalFree(sidStr);
        }
        free(tl);
    }
    // elevacao
    {
        TOKEN_ELEVATION elev; DWORD rl = 0;
        if (GetTokenInformation(hTok, TokenElevation, &elev, sizeof(elev), &rl))
            printf("elevated: %lu\n", (unsigned long)elev.TokenIsElevated);
    }
    // console session
    consoleId = WTSGetActiveConsoleSessionId();
    if (consoleId == 0xFFFFFFFF)
        printf("console session: NENHUMA (0xFFFFFFFF)\n");
    else
        printf("console session: %lu\n", consoleId);
    probe_privileges(hTok);
    CloseHandle(hTok);
    printf("=== fim probe ===\n");
}

static int is_elevated(void)
{
    HANDLE hTok; TOKEN_ELEVATION elev; DWORD rl = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hTok)) return 0;
    if (!GetTokenInformation(hTok, TokenElevation, &elev, sizeof(elev), &rl)) {
        CloseHandle(hTok); return 0;
    }
    CloseHandle(hTok);
    return elev.TokenIsElevated != 0;
}

// re-probe do caller p/ decisao da API de spawn (F3 passo 6: nao confiar no log)
static int caller_priv(const char* name)
{
    int i;
    for (i = 0; i < (int)NPRIVWATCH; i++)
        if (_stricmp(kPrivWatch[i], name) == 0) return g_privState[i];
    return -1;  // -1 ausente, 0 disabled, 1 enabled
}

static int try_enable_priv(const char* name)
{
    HANDLE hTok; TOKEN_PRIVILEGES tp; LUID luid;
    if (!LookupPrivilegeValueA(NULL, name, &luid)) return 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hTok)) return 0;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), NULL, NULL);
    CloseHandle(hTok);
    return GetLastError() == ERROR_SUCCESS;
}

// escolhe e executa a API de spawn. Retorna exit code (0 ok; 5/6 falha).
// [R4-1/M2] creationFlags vem threadada do caller e e' aplicada nos DOIS
// call sites; as flags efetivas sao impressas aqui (evidencia do criterio 15).
static int spawn_with_best_api(HANDLE hPrim, LPCWSTR appName, LPWSTR cmdLine,
                               DWORD creationFlags,
                               STARTUPINFOW* si, PROCESS_INFORMATION* pi)
{
    int hasAssign, hasImpers;
    const char* cflagName =
        (creationFlags & CREATE_NO_WINDOW) ? "CREATE_NO_WINDOW" :
        (creationFlags & CREATE_NEW_CONSOLE) ? "CREATE_NEW_CONSOLE" : "(custom)";
    printf("creation flags efetivas: 0x%08lX %s\n", (unsigned long)creationFlags, cflagName);
    {   // re-probe UMA vez do token do caller (autodocumenta o log do spawn)
        HANDLE hTok;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hTok)) {
            probe_privileges(hTok);
            CloseHandle(hTok);
        }
    }
    hasAssign = caller_priv("SeAssignPrimaryTokenPrivilege");
    hasImpers = caller_priv("SeImpersonatePrivilege");

    if (hasAssign == 0) {
        printf("SeAssignPrimaryToken disabled: tentando AdjustTokenPrivileges...\n");
        if (try_enable_priv("SeAssignPrimaryTokenPrivilege")) hasAssign = 1;
    }
    if (hasImpers == 0) {
        printf("SeImpersonate disabled: tentando AdjustTokenPrivileges...\n");
        if (try_enable_priv("SeImpersonatePrivilege")) hasImpers = 1;
    }

    if (hasAssign == 1) {
        printf("SPAWN API: CreateProcessAsUserW (motivo: SeAssignPrimaryToken presente+enabled)\n");
        if (CreateProcessAsUserW(hPrim, appName, cmdLine, NULL, NULL, FALSE,
                                 creationFlags, NULL, NULL, si, pi))
            return 0;
        printf("CreateProcessAsUserW FALHOU err=%lu — SEM retry silencioso (exit 6)\n", GetLastError());
        return 6;
    }
    if (hasImpers == 1) {
        printf("SPAWN API: CreateProcessWithTokenW (motivo: sem SeAssignPrimaryToken; "
               "admin elevado tem SeImpersonate — caso esperado via wmic)\n");
        if (CreateProcessWithTokenW(hPrim, LOGON_WITH_PROFILE, appName, cmdLine,
                                    creationFlags, NULL, NULL, si, pi))
            return 0;
        printf("CreateProcessWithTokenW FALHOU err=%lu — SEM retry silencioso (exit 6)\n", GetLastError());
        return 6;
    }
    printf("FATAL: token sem nenhuma API de spawn viavel (SeAssignPrimaryToken E "
           "SeImpersonate ausentes) — exit 5\n");
    return 5;
}

// achar processo da console session (preferencia explorer.exe)
// NB: SDK 10.0.28000 so' expoe as variantes W do toolhelp32.
static DWORD find_console_process(DWORD consoleId, WCHAR* chosenName, size_t nameSz)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    DWORD pid = 0, explorerPid = 0;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            DWORD sid = 0xFFFFFFFF;
            ProcessIdToSessionId(pe.th32ProcessID, &sid);
            if (sid != consoleId) continue;
            if (!pid) { pid = pe.th32ProcessID; wcscpy_s(chosenName, nameSz, pe.szExeFile); }
            if (_wcsicmp(pe.szExeFile, L"explorer.exe") == 0) {
                explorerPid = pe.th32ProcessID;
                wcscpy_s(chosenName, nameSz, pe.szExeFile);
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return explorerPid ? explorerPid : pid;
}

static char* read_file_heap(const char* path)
{
    FILE* f = fopen(path, "rb");
    long sz; char* buf;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { fclose(f); return NULL; }
    buf = (char*)malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    fclose(f);
    buf[sz] = 0;
    while (sz > 0 && (buf[sz - 1] == '\r' || buf[sz - 1] == '\n')) buf[--sz] = 0;  // strip CRLF final
    return buf;
}

// monta cmdline wide (gravavel, exigido pela CreateProcess*) a partir de argv
static LPWSTR build_cmdline(int argc, char** argv, int start)
{
    // tamanho: soma + quotes + espacos
    size_t sz = 1; int i;
    LPSTR a; LPWSTR w; int wlen;
    for (i = start; i < argc; i++) sz += strlen(argv[i]) + 3;
    a = (LPSTR)malloc(sz); if (!a) return NULL;
    a[0] = 0;
    for (i = start; i < argc; i++) {
        int quote = strchr(argv[i], ' ') != NULL;
        if (i > start) strcat_s(a, sz, " ");
        if (quote) strcat_s(a, sz, "\"");
        strcat_s(a, sz, argv[i]);
        if (quote) strcat_s(a, sz, "\"");
    }
    wlen = MultiByteToWideChar(CP_UTF8, 0, a, -1, NULL, 0);
    w = (LPWSTR)malloc(wlen * sizeof(WCHAR));
    if (w) MultiByteToWideChar(CP_UTF8, 0, a, -1, w, wlen);
    free(a);
    return w;
}

// ---- R4-2: plumbing de servico -------------------------------------------

static void svc_report(DWORD state, DWORD win32Exit)
{
    SERVICE_STATUS ss;
    if (!g_svcHandle) return;
    memset(&ss, 0, sizeof(ss));
    ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    ss.dwCurrentState = state;
    ss.dwControlsAccepted = (state == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    ss.dwWin32ExitCode = (state == SERVICE_STOPPED) ? win32Exit : NO_ERROR;
    SetServiceStatus(g_svcHandle, &ss);
}

static DWORD WINAPI svc_handler_ex(DWORD control, DWORD eventType,
                                   LPVOID eventData, LPVOID context)
{
    (void)eventType; (void)eventData; (void)context;
    if (control == SERVICE_CONTROL_STOP) {
        // flag apenas: o spawn e' one-shot (segundos); ServiceMain termina
        // por conta propria e reporta SERVICE_STOPPED com o rc do spawn.
        InterlockedExchange(&g_svcStopReq, 1);
    }
    return NO_ERROR;
}

// forward: fluxo de spawn existente (usado por main direto e por ServiceMain)
static int run_launch(void);

static void WINAPI svc_main(DWORD argc, LPWSTR* argv)
{
    int rc;
    (void)argc; (void)argv;  // M1: parametros vem do argv do MAIN (binpath)
    g_svcHandle = RegisterServiceCtrlHandlerExW(g_serviceName, svc_handler_ex, NULL);
    if (!g_svcHandle) {
        printf("FATAL: RegisterServiceCtrlHandlerEx err=%lu\n", GetLastError());
        return;
    }
    svc_report(SERVICE_RUNNING, 0);
    printf("ServiceMain RUNNING (servico '%S'; nome da entrada ignorado pelo SCM em own-process)\n",
           g_serviceName);
    if (g_argc <= g_arg0) {
        printf("FATAL: --svc sem @arquivo/cmdline — nada a lancar (rc=1)\n");
        rc = 1;
    } else {
        g_useWts = 1;  // --wts IMPLICITO sob --svc (SYSTEM tem SeTcb);
                       // --wts explicito no binpath e' aceito (idempotente)
        rc = run_launch();
    }
    printf("ServiceMain: spawn rc=%d -> SERVICE_STOPPED(dwWin32ExitCode=%d)\n", rc, rc);
    svc_report(SERVICE_STOPPED, rc);
}

// sob --svc nao ha' console: stdout/stderr -> C:\hv\logs\mo-launch-svc-<ts>.log
// (append). Sem isso nao ha' evidencia de log do spawn do servico.
static void svc_redirect_stdio(void)
{
    char path[MAX_PATH];
    SYSTEMTIME st;
    FILE* f;
    GetLocalTime(&st);
    CreateDirectoryA("C:\\hv\\logs", NULL);  // defensivo; existe na bancada
    _snprintf_s(path, sizeof(path), _TRUNCATE,
                "C:\\hv\\logs\\mo-launch-svc-%04d%02d%02d-%02d%02d%02d.log",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    f = freopen(path, "a", stdout);
    freopen(path, "a", stderr);
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (!f) return;
    printf("=== svc log start %04d-%02d-%02d %02d:%02d:%02d (append) ===\n",
           st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// ---- fim plumbing de servico ----------------------------------------------

static void usage(void)
{
    printf("uso:\n"
           "  mo-launch.exe                            probe estatico (imprime ambiente, exit 0)\n"
           "  mo-launch.exe [--wts] [--nowin] <exe> [args...]\n"
           "  mo-launch.exe [--wts] [--nowin] @arquivo   cmdline inteira num arquivo\n"
           "  mo-launch.exe --svc [@arquivo]             modo servico SCM (Caminho B; --wts implicito)\n"
           "flags:\n"
           "  --wts    token via WTSQueryUserToken (exige SYSTEM/SeTcb)\n"
           "  --nowin  filho com CREATE_NO_WINDOW (sem janela -> nao rouba foreground)\n"
           "  --svc    ServiceMain real; log em C:\\hv\\logs\\mo-launch-svc-<ts>.log\n");
}

// consome flags iniciais --wts/--nowin/--svc; retorna indice do 1o arg
// posicional ou -1 em flag desconhecida (usage ja' impresso).
static int parse_flags(int argc, char** argv)
{
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] == '-') {
        if (_stricmp(argv[i], "--wts") == 0) g_useWts = 1;
        else if (_stricmp(argv[i], "--nowin") == 0) g_noWin = 1;
        else if (_stricmp(argv[i], "--svc") == 0) g_svc = 1;
        else { printf("FATAL: flag desconhecida '%s'\n", argv[i]); usage(); return -1; }
        i++;
    }
    return i;
}

// fluxo de spawn (REV3 + fix F4 de session + REV4 creation flags).
// Usa os globals g_argc/g_argv/g_arg0/g_useWts/g_noWin. Retorna exit code.
static int run_launch(void)
{
    DWORD consoleId, srcPid;
    WCHAR srcName[64] = {0};
    HANDLE hProc = NULL, hUserTok = NULL, hLinked = NULL, hSrc = NULL, hPrim = NULL;
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    LPWSTR cmdLine = NULL; LPWSTR appW = NULL;
    DWORD creationFlags = g_noWin ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE;
    int rc;
    int argc = g_argc; char** argv = g_argv; int arg0 = g_arg0;

    // fail-fast: sem elevacao e sem --wts -> exit 2
    if (!g_useWts && !is_elevated()) {
        printf("FATAL: nao elevado e sem --wts — exit 2\n");
        return 2;
    }

    // monta cmdline (heap gravavel; CreateProcess* exige buffer gravavel)
    if (argv[arg0][0] == '@') {
        char* content = read_file_heap(argv[arg0] + 1);
        int wlen;
        if (!content) { printf("FATAL: nao li %s — exit 8\n", argv[arg0] + 1); return 8; }
        printf("cmdline(@%s): %s\n", argv[arg0] + 1, content);
        wlen = MultiByteToWideChar(CP_UTF8, 0, content, -1, NULL, 0);
        cmdLine = (LPWSTR)malloc(wlen * sizeof(WCHAR));
        MultiByteToWideChar(CP_UTF8, 0, content, -1, cmdLine, wlen);
        free(content);
        appW = NULL;  // @arquivo: cmdline inteira, sem appName separado
    } else {
        int wlen;
        cmdLine = build_cmdline(argc, argv, arg0);
        printf("cmdline(argv): %S\n", cmdLine);
        wlen = MultiByteToWideChar(CP_UTF8, 0, argv[arg0], -1, NULL, 0);
        appW = (LPWSTR)malloc(wlen * sizeof(WCHAR));
        MultiByteToWideChar(CP_UTF8, 0, argv[arg0], -1, appW, wlen);
    }
    if (!cmdLine) { printf("FATAL: sem memoria p/ cmdline — exit 8\n"); return 8; }

    consoleId = WTSGetActiveConsoleSessionId();
    if (consoleId == 0xFFFFFFFF) {
        printf("FATAL: sem console session ativa — exit 3\n");
        return 3;
    }
    printf("console session id: %lu\n", consoleId);

    if (g_useWts) {
        // CAMINHO B: exige SYSTEM + SeTcbPrivilege (servico temporario sc.exe)
        printf("CAMINHO B (--wts%s): WTSQueryUserToken(%lu)\n",
               g_svc ? " implicito via --svc" : "", consoleId);
        if (!WTSQueryUserToken(consoleId, &hSrc)) {
            printf("FATAL: WTSQueryUserToken err=%lu (exige SYSTEM/SeTcb) — exit 7\n", GetLastError());
            return 7;
        }
    } else {
        // CAMINHO A: duplicar token de processo da console session
        srcPid = find_console_process(consoleId, srcName, sizeof(srcName));
        if (!srcPid) {
            printf("FATAL: no process in console session %lu; console logged off? — exit 4\n", consoleId);
            return 4;
        }
        printf("processo fonte: %S PID=%lu\n", srcName, srcPid);
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, srcPid);
        if (!hProc) {
            printf("FATAL: OpenProcess(%lu) err=%lu — exit 7\n", srcPid, GetLastError());
            return 7;
        }
        if (!OpenProcessToken(hProc, TOKEN_QUERY | TOKEN_DUPLICATE, &hUserTok)) {
            printf("FATAL: OpenProcessToken err=%lu — exit 7\n", GetLastError());
            return 7;
        }
        {
            DWORD sid = 0xFFFFFFFF, need = sizeof(sid);
            if (GetTokenInformation(hUserTok, TokenSessionId, &sid, sizeof(sid), &need))
                printf("src token session: %lu\n", sid);
            else
                printf("src token session: query err=%lu\n", GetLastError());
        }
        // passo 4: LINKED TOKEN = paridade com /rl HIGHEST (independente da API de spawn)
        {
            DWORD need = 0;
            GetTokenInformation(hUserTok, TokenLinkedToken, NULL, 0, &need);
            if (need && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
                TOKEN_LINKED_TOKEN lt;
                if (GetTokenInformation(hUserTok, TokenLinkedToken, &lt, sizeof(lt), &need)) {
                    hLinked = lt.LinkedToken;
                    printf("linked token: OK (token FULL do usuario)\n");
                }
            }
        }
        hSrc = hLinked ? hLinked : hUserTok;
        if (!hLinked) printf("AVISO: linked token indisponivel — usando o proprio token do processo\n");
    }

    // MAXIMUM_ALLOWED: amostra MSDN "Starting an Interactive Client Process".
    // Mascara explicita enxuta (QUERY|ASSIGN_PRIMARY|DUPLICATE) provocou
    // ERROR_ACCESS_DENIED (5) no CreateProcessWithTokenW — o seclogon re-query/
    // ajusta o token e precisa de mais direitos no handle.
    if (!DuplicateTokenEx(hSrc, MAXIMUM_ALLOWED, NULL,
                          SecurityImpersonation, TokenPrimary, &hPrim)) {
        printf("FATAL: DuplicateTokenEx err=%lu — exit 7\n", GetLastError());
        return 7;
    }
    {
        DWORD sid = 0xFFFFFFFF, need = sizeof(sid);
        if (GetTokenInformation(hPrim, TokenSessionId, &sid, sizeof(sid), &need))
            printf("dup token session: %lu\n", sid);
        else
            printf("dup token session: query err=%lu\n", GetLastError());
    }

    // FIX F4 (smoke 2026-10-25): token duplicado reportava session 1 mas o
    // filho nascia na session 0 — CreateProcessWithTokenW/seclogon honra a
    // session do CALLER. Forcar TokenSessionId=consoleId no token primario
    // (exige SeTcbPrivilege — SYSTEM/wmic tem; fail-loud se nao conseguir).
    if (try_enable_priv("SeTcbPrivilege")) {
        DWORD cs = consoleId;
        if (SetTokenInformation(hPrim, TokenSessionId, &cs, sizeof(cs)))
            printf("TokenSessionId forcado p/ %lu (fix F4)\n", cs);
        else {
            printf("FATAL: SetTokenInformation(TokenSessionId) err=%lu — exit 7\n", GetLastError());
            return 7;
        }
    } else {
        printf("FATAL: sem SeTcbPrivilege p/ forcar session (fix F4) — exit 7\n");
        return 7;
    }

    memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    si.lpDesktop = L"winsta0\\default";
    memset(&pi, 0, sizeof(pi));

    rc = spawn_with_best_api(hPrim, appW, cmdLine, creationFlags, &si, &pi);
    if (rc != 0) return rc;

    {
        DWORD childSid = 0xFFFFFFFF;
        DWORD need = 0;
        GetTokenInformation(hPrim, TokenSessionId, NULL, 0, &need);
        if (need) {
            DWORD sid = 0;
            if (GetTokenInformation(hPrim, TokenSessionId, &sid, sizeof(sid), &need)) childSid = sid;
        }
        printf("CHILD_PID=%lu CHILD_TOKEN_SESSION=%lu\n", pi.dwProcessId, childSid);
    }
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    CloseHandle(hPrim);
    if (hLinked) CloseHandle(hLinked);
    if (hUserTok) CloseHandle(hUserTok);
    if (g_useWts && hSrc) CloseHandle(hSrc);
    if (hProc) CloseHandle(hProc);
    free(cmdLine); free(appW);
    printf("mo-launch: spawn ok, saindo (one-shot)\n");
    return 0;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);

    g_argc = argc; g_argv = argv;
    g_arg0 = parse_flags(argc, argv);
    if (g_arg0 < 0) return 1;

    if (g_svc) {
        // R4-2: modo servico — dispatcher primeiro (SCM exige resposta em ~30s),
        // spawn acontece dentro do ServiceMain. Sem --svc, nada aqui muda.
        SERVICE_TABLE_ENTRYW dt[] = {
            { g_serviceName, svc_main },
            { NULL, NULL }
        };
        svc_redirect_stdio();
        printf("mo-launch --svc: entrando no dispatcher (tabela '%S')...\n", g_serviceName);
        if (!StartServiceCtrlDispatcherW(dt)) {
            printf("FATAL: StartServiceCtrlDispatcher err=%lu\n", GetLastError());
            return 1;
        }
        return 0;  // ServiceMain ja' reportou STOPPED com o win32 exit code do spawn
    }

    if (argc <= g_arg0) {   // sem alvo: probe estatico e sai (F2)
        probe_static();
        return 0;
    }

    return run_launch();
}
