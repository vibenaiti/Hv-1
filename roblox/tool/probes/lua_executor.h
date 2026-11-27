// lua_executor.h — execução de chunk Lua via f_call (dispatch), sem lua_pcall.
//
// Por que f_call e não lua_pcall: medido (P1.4/P1.5) — nenhum dos 12–13 nós aceita a assinatura
// de lua_pcall, e luaD_pcall não existe como corpo separado. O Pfunc do nó 0x268EC90 lê
// [rdx]=ponteiro e [rdx+8]=inteiro, que é a struct CallS{StkId func; int nresults}: f_call.
// Chamar f_call(L, &CallS) é chamar a função que está no slot, sem proteção — o que dá execução.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"
#include "abi_fault_isolator.h"
#include "production_optimizer.h"

struct LxReport {
    unsigned long long f_call_va;
    int   cal_ok;
    char  cal_reason[96];
    int   load_called;               // f_call(loadstring, src) executou
    int   loaded;                    // retornou função (tt=7)
    char  load_err[128];
    int   run_called;                // f_call(chunk) executou
    int   ran;                       // chunk devolveu algo
    int   ret_tt;
    char  test_output[320];
    unsigned long long ms;
    unsigned long long stack_top;    // top ao final (para diagnóstico)
    // derivação de ABI (opcional, --derive-abi): offsets descobertos por fault isolation
    int abi_attempted, abi_derived, abi_iterations, n_abi_offsets;
    int abi_abort;                   // 1 = execucao abortada porque o isolamento nao validou a CallS
    unsigned int abi_offsets[8];
    unsigned long long abi_ms;
    char abi_status[128];
};

// e: motor de chamada; module: nome do executável alvo; fcall_va: VA de f_call
int lx_execute(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
               unsigned long long fcall_va, const char* source, const char* log_dir, LxReport* out);
// igual, com derivação de ABI antes da execução (cada iteração é uma chamada REAL em f_call)
int lx_execute_derive(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                      unsigned long long fcall_va, const char* source, const char* log_dir,
                      int derive, LxReport* out);
// Derivar-por-sonda e executar na MESMA passada: a CallS é montada com a chamada real
// (func = slot da função), então a sonda de envenenamento só mexe em campos da struct — nunca na
// VM — e o resultado é atribuído por janela de RIP ou proveniência. abi_out recebe o laudo.
// poison_mask: bit n libera sondar ci+8n; window: tamanho do Pfunc para atribuição in-window.
int lx_execute_abi(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                   unsigned long long fcall_va, const char* source, const char* log_dir,
                   int isolate, unsigned int poison_mask, unsigned long long window,
                   AfiReport* abi_out, LxReport* out);
// igual, com cache de layout da ABI: se o cache validar na struct viva, a sonda é dispensada.
int lx_execute_abi_cached(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                          unsigned long long fcall_va, const char* source, const char* log_dir,
                          int isolate, unsigned int poison_mask, unsigned long long window,
                          PoAbiCache* abi_cache, AfiReport* abi_out, LxReport* out);

// ---------------- validação semântica OFFLINE do luau_load ----------------
// Prova que a RVA de luau_load está CERTA sem depender de DataModel/place/rede:
//   1. emite um shim de 5 argumentos (env=0) numa página RWX do PRÓPRIO alvo e chama luau_load(L,
//      chunkname, blob, size, 0) por esse shim — o 5o argumento é o que distingue a ABI do Luau da
//      ABI de container do engine (a confusão que matou o candidato 0x2691BD0);
//   2. exige rax==0 e a função empurrada na pilha (tt=7 no slot que o topo aponta);
//   3. executa o chunk pelo dispatcher (f_call) e exige o VALOR esperado (42), não só "não falhou";
//   4. exige que o host volte ao estado anterior: top igual, janela de slots abaixo do topo
//      byte-idêntica, e o cabeçalho da tabela global (tt/lsizenode/node) intacto.
// O valor esperado é comparado com tolerância 1e-9 e o relatório publica o número lido — um
// "PASS" sem número seria indistinguível de um stub que devolve qualquer coisa.

// ================== WAVE RUNTIME: ancoragem contra GC + namespace de modulos ==================
// Ancora: chave logica (L, place_id) -> ponteiro do Proto do chunk. O monitor de 100 ms confere a
// chave; se o Proto foi coletado, re-injeta o MESMO blob daquele place_id.
#define LX_ANCHOR_MAX 8
#define LX_MODULE_MAX 16
struct LxAnchor { int used; unsigned long long L, place_id, proto; int reinjections; };
struct LxModuleBlob { char name[48]; int len, bound; unsigned char* blob; };
struct LxWaveReport {
    int anchors_registered, anchors_alive, reinjections, ticks, gc_events, stable_ticks;
    unsigned long long place_id, proto_ptr, proto_ptr_first;
    int monitor_ms, modules_scanned, modules_bound, require_sites;
    char why[256];
};
int lx_wave_anchor_register(unsigned long long L, unsigned long long proto, unsigned long long place_id);
int lx_wave_anchor_verify(unsigned long long L, unsigned long long place_id, unsigned long long* proto_out);
void lx_wave_anchor_set_proto(unsigned long long L, unsigned long long place_id, unsigned long long proto);
unsigned long long lx_wave_anchor_current(unsigned long long L, unsigned long long place_id);
int lx_wave_module_scan(const unsigned char* blob, int len, LxModuleBlob* mods, int nmods, int* sites_out);
int lx_wave_anchor_reset(unsigned long long place_id);   // limpa as ancoras de um mundo (rejoin)
int lx_wave_monitor(unsigned long long L, unsigned long long place_id, int ticks, int interval_ms,
                    unsigned long long (*probe)(void*), int (*reinject)(void*), void* ctx,
                    int (*gc_event)(void*), LxWaveReport* out);

// ================== SAFE-MODE: leitura/escrita guardada + scheduler de injecao ==================
// Toda leitura/escrita critica passa por aqui: o intervalo e' validado (VirtualQueryEx) ANTES do
// ReadProcessMemory/WriteProcessMemory. Intervalo invalido -> "safe null" + MEMORY_FAULT (com VA e
// offset), nunca um AV no alvo.
struct SmFault {
    int code;                       // 0 NONE, 1 UNMAPPED, 2 NOT_COMMITTED, 3 NOACCESS, 4 READ_FAILED, 5 SHORT_READ, 6 WRITE_FAILED, 7 PTR_IMPLAUSIVEL
    unsigned long long va, bad_va, off, len;
    char why[160];
};
extern int g_sm_faults, g_sm_reads, g_sm_writes;
const char* sm_fault_name(DWORD code);
int sm_read(HANDLE hp, unsigned long long va, void* dst, size_t n, SmFault* f);
int sm_write(HANDLE hp, unsigned long long va, const void* src, size_t n, SmFault* f);
int sm_read_chain(HANDLE hp, unsigned long long base, const unsigned int* offs, int n,
                  unsigned long long* out, SmFault* f);

struct PoInjectScheduler {
    int attempts, frames_seen, busy_skips, window_frame, injected;
    unsigned long long waited_ms;
};
int po_inject_scheduled(int (*frame_busy)(void*), void* ctx, int max_frames,
                        int (*do_inject)(void*), PoInjectScheduler* st);

// Escrita fatiada com orcamento por burst (controle de rajada, medido): nada de bloco unico gigante.
struct PoBurstReport {
    int ok, chunk, gap_us, bursts;
    unsigned long long len, bytes_written, max_burst, total_ms, total_us, gaps_total_us;
    int max_burst_us;
    char why[200];
};
int po_burst_free_write(HANDLE hp, unsigned long long va, const unsigned char* src, size_t len,
                        int chunk, int gap_us, PoBurstReport* out);

// Escrita de bloco grande em chunks alinhados a pagina (4 KB) com contagem de page faults do alvo.
struct PoAlignedReport {
    int ok, chunks, head_bytes, tail_bytes, line_crossing, page_misaligned;
    unsigned long long len, faults_before, faults_after, faults_delta;
    char why[220];
};
int po_write_page_aligned(HANDLE hp, DWORD pid, unsigned long long va, const unsigned char* src, size_t len,
                          int gap_us, PoAlignedReport* out);

struct LvReport {
    int attempted, ok;
    unsigned long long load_va, shim_va, scratch_va;
    unsigned long long blob_len, load_rax, load_ex, call_rax, call_ex;
    int load_called, func_tt, func_found, call_called, ret_tt, value_ok;
    double expect, ret_num;
    unsigned long long top_before, top_after, slot_va;
    int stack_restored;        // L->top voltou ao valor anterior
    int slots_restored;        // janela de slots abaixo do topo byte-idêntica ao snapshot
    int gt_intact;             // cabeçalho da tabela global (tt/lsizenode/node) idêntico
    unsigned long long gt;
    int window_bytes;          // quantos bytes da janela foram REALMENTE lidos/restaurados
            int window_cap;            // teto pedido pelo chamador (0 -> 0x40)
            char err_msg[192];         // mensagem de erro do luau_load (string empurrada), quando houver
            unsigned long long ms;
            char status[224];
        };
    // win_cap: quantos bytes ABAIXO do topo o validador tenta cobrir (0 -> 0x40 = 4 TValues).
    // A janela termina no slot usado (top+0x10). Valores maiores medem mais pilha; o relatório publica
    // o MAIOR tamanho que foi realmente lido, porque "intacto" sem tamanho não diz nada.
    int lx_validate_luau_load_internal(RcEngine* e, unsigned long long L, unsigned long long load_va,
                                       unsigned long long fcall_va, const unsigned char* blob, int blob_len,
                                       double expect, int win_cap, LvReport* out);

    // Pipeline de arquivo: le' o blob .luac do disco e roda a MESMA validacao (load -> f_call ->
    // integridade de topo/slots/gt). `expect < 0` significa "nao exige valor especifico": o criterio
    // passa a ser o chunk ter produzido algum resultado (tt >= 0). NAO existe pcall transparente aqui:
    // erro de RUNTIME do chunk continua sem protecao (o projeto nao tem luaD_pcall separado) — o que
    // esta' coberto e' erro de LOAD (mensagem capturada em err_msg) e a restauracao da pilha.
    int lx_run_blob_file(RcEngine* e, unsigned long long L, unsigned long long load_va,
                         unsigned long long fcall_va, const char* blob_path, double expect,
                         int win_cap, LvReport* out);

    // ---------------- oraculo de dependencia de jogador (tabela de CONSTANTES, nao texto) ----------------
    // Le' o blob como o BytecodeBuilder do Luau o escreve (fonte pinada em C:\hv\luau):
    //   version(1) typesversion(1) stringTable(varint n + [varint len + bytes]*) map de userdata
    //   (byte idx + varint ref)* byte 0 -> nfunc(varint) -> [varint size + corpo]* -> main(varint)
    //   corpo  = maxstack/numparams/nups/isvararg/flags (5 bytes) + varint typeinfo + bytes
    //            + varint ninsn + 4*ninsn + varint nk + k*const + varint nprotos + 4*nprotos + debug
    // Constante STRING carrega o INDICE na string table; e' o unico lugar em que "LocalPlayer" pode
    // existir sem ser comentario. Retorno: 1 = dependencia, 0 = sem dependencia, -1 = PARSE_ERROR
    // (o chamador trata -1 como dependencia: blob que nao se deixa ler nao prova ausencia).
    struct LdScanReport {
        int dep;                      // 1 achou, 0 nao achou, -1 nao conseguiu ler
        int parse_error;
        char keys[96];                // chaves encontradas, separadas por ','
        int n_keys;
        unsigned strings, consts;      // tamanho do que foi varrido (prova de que houve varredura)
        unsigned long long us;
    };
    int lx_check_player_dependency(const unsigned char* blob, int len, LdScanReport* out);

// ---------------- oraculo de CONCATENACAO (string montada em runtime) ----------------
// "Lo" .. "calPlayer" nao aparece na string table como chave: aparecem duas constantes parciais e uma
// instrucao LOP_CONCAT. Aqui o blob e' lido NO NIVEL DO BYTECODE com um rastreador de registradores
// por proto: LOADK/MOVE alimentam o registrador com a constante, qualquer outra escrita o invalida, e
// no LOP_CONCAT os registradores B..B+C-1 sao unidos. Se o resultado for uma chave, e' dependencia.
// Roda so' quando o scanner de constantes devolveu 0 (o chamador decide), porque e' mais caro.
// Numeros de opcode: LOP_LOADK=5, LOP_MOVE=6, LOP_CONCAT=49 (Luau pinado em C:\hv\luau, build 745).
struct LdConcatReport {
    int dep;                 // 1 = a concatenacao forma uma chave
    int parse_error;
    int sites;               // quantas LOP_CONCAT foram vistas
    int matched_sites;       // quantas formaram chave
    char keys[96];
    unsigned long long us;
};
int lx_check_concat_dependency(const unsigned char* blob, int len, LdConcatReport* out);