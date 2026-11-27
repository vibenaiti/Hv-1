// scenario_handler.h — classifica o cenário de produção a partir de fatos MEDIDOS.
//
// Não há adivinhação: cada cenário vem de uma medida já feita no pipeline
//   DM_PRESENT        DataModel detectado (cadeia do gt com a chave "game" tt=8, ou TObject validado)
//   DM_ABSENT         build conhecida, sem DM e sem rede instável -> espera (BootstrapWaiter)
//   UNKNOWN_BUILD     sem RVA calibrada e sem entrada de tabela para a build -> aborta
//   UNSTABLE_NETWORK  erros de transporte recentes no log do CLIENTE (HttpTraceError/WebSocketTraceError)
//
// A rede é lida do próprio log do cliente (é a fonte que o cliente oferece): conta linhas de erro
// com timestamp dentro da janela pedida, usando o timestamp da ÚLTIMA linha como referência — assim
// o relógio da máquina não entra na conta.
#pragma once
#include <windows.h>

#define SH_LOG_PATH 512

struct ShNet {
    int unstable;                        // 1 = taxa de erro recente >= limiar
    int errors_recent;
    int lines_scanned;
    unsigned long long window_ms;
    unsigned long long newest_age_ms;    // idade do log (0 = acabou de ser escrito)
    unsigned long long ms;               // custo da leitura
    char log_path[SH_LOG_PATH];
    char reason[192];
};

struct ShReport {
    char scenario[24];                   // DM_PRESENT | DM_ABSENT | UNKNOWN_BUILD | UNSTABLE_NETWORK | UNKNOWN
    char status[16];                     // SUCCESS | WAIT | FAILED
    char reason[224];
    ShNet net;
    unsigned long long ms;
};

// log_dir = %LOCALAPPDATA%\Roblox\logs (NULL -> usa o LOCALAPPDATA)
int  sh_net_probe(const char* log_dir, unsigned long long window_ms, int threshold, ShNet* out);
// espera a rede estabilizar (erros na janela < limiar) até max_wait_ms; devolve 1 se estabilizou
int  sh_wait_net_stable(const char* log_dir, unsigned long long window_ms, int threshold,
                        unsigned long long max_wait_ms, unsigned long long poll_ms, ShNet* out);
// classifica o cenário com os fatos já medidos
int  sh_detect(int build_known, int dm_present, const ShNet* net, ShReport* out);