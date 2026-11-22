// rbx_core.h — HV-2 / MO 2.0 core: canal, memoria, log, scheduler, registro de modulos.
// Sem dependencia de UI: o mesmo core serve a mo-rbx-ui (overlay) e a mo-rbx-host (CLI/selftest).
#pragma once

#include <stdint.h>
#include <stddef.h>

#include "rbx_version.h"

#include "lua.h"
#include "lualib.h"

#define RBX_VERSION      "2.9.0"
#define RBX_FS_ROOT      "C:\\hv\\rbx-fs"
#define RBX_SCRIPTS_ROOT "C:\\hv\\rbx-scripts"

// estado de cada modulo no manifesto. ABSENT e' declarado explicitamente:
// release sem lista de limites e' proibida pelo esquema de versionamento.
enum RbxModState {
    RBX_MOD_FULL    = 1,   // implementado e exercitado no selftest
    RBX_MOD_PARTIAL = 2,   // implementado com limite conhecido (ver note)
    RBX_MOD_ABSENT  = 3    // impossivel neste desenho (fora de processo)
};

typedef struct RbxModule {
    const char*        name;
    const char*        category;
    const char* const* funcs;   // lista terminada em NULL
    void             (*reg)(lua_State* L);
    int                state;
    const char*        note;
} RbxModule;

namespace rbx {

enum ChanKind { CHAN_NULL = 0, CHAN_HV = 1, CHAN_UM = 2 };

// ---- canal ----
bool     chan_open(ChanKind kind, uint32_t pid);
void     chan_close();
bool     attached();
uint32_t pid();
uint64_t base();
const char* last_error();

// ---- v1.12: modo NATIVO (in-process) ----
// Quando o Core Runtime roda DENTRO do processo alvo (hv1_native.dll), nao existe canal: a leitura e'
// ponteiro direto. set_local_base() liga esse modo — mem_read/mem_write passam a ler/escrever NESTE
// processo e `attached()` fica verdadeiro, o que faz as rotas "vivas" da Ponte (DataModel, service,
// CFrame) funcionarem sem canal nenhum.
void     set_local_base(uint64_t image_base);
uint64_t local_base();

// ---- memoria (fail-closed: leitura que falha retorna false, nunca zero falso) ----
bool     mem_read(uint64_t va, void* out, uint32_t n);
bool     mem_write(uint64_t va, const void* in, uint32_t n);
uint64_t r64(uint64_t va);
uint32_t r32(uint64_t va);
float    rf(uint64_t va);
bool     is_ptr(uint64_t v);
bool     read_str(uint64_t addr, char* out, int maxn);
bool     read_classname(uint64_t inst, char* out, int maxn);
// W2S via ViewMatrix do VisualEngine: 1 = dentro da tela; preenche sx/sy e o depth (w da view)
bool     world_to_screen(float wx, float wy, float wz, float* sx, float* sy, float* depth);
uint64_t datamodel();
// v1.46: DataModel JA RESOLVIDO nesta sessao (0 se ainda nao). Nao dispara a varredura ancorada
// de ~199 s: o envelope de sessao das primitivas usa este caminho barato.
uint64_t datamodel_cached();
// v1.65: ancora persistente do DataModel (hv2ctl dm) - seta o cache explicito sem refazer a cadeia.
void     set_datamodel_cached(uint64_t dm);
// v1.65: leitura por ReadProcessMemory (faz page-in); fallback do caminho fisico (CR3-walk).
bool     rpm_read(uint64_t va, void* out, uint32_t n);
// v1.66: place/universe do ultimo GameJoinLoadTime do log do cliente (fonte do anchored scan).
bool     log_ids(uint64_t* place, uint64_t* game);

// ---- log ----
typedef void (*LogFn)(const char* line);
void set_log(LogFn fn);
void log(const char* fmt, ...);

// ---- execucao de script (Luau: texto -> bytecode -> load) ----
// compila texto em bytecode; devolve 0 e preenche blob (malloc) ou erro negativo.
// Blob CRU: e' este que a NOSSA VM consome (o Luau open-source pinado nao decodifica opcode).
int  compile_source(const char* src, size_t len, char** blob, size_t* bloblen);
// Blob CODIFICADO pela lei do cliente (WordScopeEncoder: byte baixo de cada palavra). E' o que o
// luau_load do cliente espera (P1.2b). Nao carregar isto na nossa VM. Equivalencia com o encoder
// cego (RbxEncoder) e' verificada no --selftest por test_encoding_client_path_equals_blind_encoder.
int  compile_source_client(const char* src, size_t len, char** blob, size_t* bloblen);
// Encoder SELETIVO (P1.2b): o A/B que decide a que palavras o decoder do cliente aplica D.
// variant: 0 = raw, 1 = W (toda palavra; producao), 2 = O (so posicoes de opcode, AUX intacta),
// 3 = a (so palavras AUX; controle negativo do mundo "decoder ignora AUX").
// Se inst_words/aux_words nao forem NULL, devolve o censo medido DENTRO do encoder (palavras de
// instrucao e palavras AUX pelo comprimento de opcode do proprio Luau). O lado Python
// (roblox/tool/gen_canary.py) NAO parseia o container: ele classifica posicoes por DIFERENCA entre
// as variantes (W-O = AUX, O = opcode) e cruza a contagem com este censo.
int  compile_source_variant(const char* src, size_t len, int variant, char** blob, size_t* bloblen,
                            size_t* inst_words, size_t* aux_words);
// lei por palavra (byte baixo = opcode). Tabelas geradas em rbx_bytecode_enc.h.
uint32_t rbx_encode_word(uint32_t w);
uint32_t rbx_decode_word(uint32_t w);
// selftest do encoder: roda DENTRO do binario (--selftest) e soma pass/fail ao total da suite.
int  enc_selftest(int* pass, int* fail);
// retorna 0 em sucesso; em erro, a mensagem fica no topo da pilha.
int  exec_source(lua_State* L, const char* src, size_t len, const char* chunkname);
// apenas compila (nao executa): 0 = sintaxe ok. Usado por `--check`.
int  check_source(lua_State* L, const char* src, size_t len, const char* chunkname);

// ---- debugger (v1.1): interceptacao de erro + mapeamento linha -> fonte ----
// Registra o fonte de um chunk para o mapeamento bytecode->linha. Chamado por exec_source/require.
void debugger_register_chunk(const char* chunkname, const char* src, size_t len);
// Message handler do Luau: registra o erro (com traceback) e devolve o objeto de erro INTACTO.
int  debugger_msgh(lua_State* L);

// ---- compilacao com nivel de debug explicito (prova de que a linha vem do bytecode) ----
// debug_level 0 = sem tabela de linhas; 1 = linhas/funcao mantidas (default de producao).
int  compile_source_level(const char* src, size_t len, int debug_level, char** blob, size_t* bloblen);
// sha256 hex (64 chars) de um buffer; usado pelo encoder selftest e pelo marketplace.
bool sha256_hex(const void* data, size_t n, char out[65]);
// Localiza erro de sintaxe (Parser do Luau): 0 = sem erro | 1 = localizado | -1 = excecao.
int  compile_syntax_error(const char* src, size_t len, int* err_line, int* err_col,
                          char* errmsg, size_t errcap);

// ---- profiler (v1.2): custo de CPU DENTRO de cada hook, com QueryPerformanceCounter ----
// GetTickCount64 tem passo de 15,6 ms: mediria zero em tudo que este profiler mede.
enum { PROF_SLOT_PCALL = 0, PROF_SLOT_XPCALL = 1, PROF_SLOT_REQUIRE = 2, PROF_SLOT_TICK = 3, PROF_SLOT_N };
unsigned long long prof_now();                    // QPC cru (ticks)
void  prof_add(int slot, unsigned long long ns);  // soma ns no slot
int   prof_slot(const char* name);                // -1 se nao existe
unsigned long long prof_ns_since(unsigned long long t0);   // ns entre t0 e agora
int   prof_hook_enter();                                   // 1 = hook mais externo
void  prof_hook_leave(int outer, int slot, unsigned long long t0);
double prof_frame_mark();                         // fecha o frame; devolve frame_ms

// ---- integrity (v1.3): SHA256 do proprio binario x baseline da build ----
int  integrity_self_ok(char* why, size_t cap);   // 1 = confere; `why` traz o veredito em 1 linha
int  integrity_write_baseline(const char* path_opt);   // NULL = C:\hv\hv1_baseline.json
int  integrity_write_baseline_for(const char* target, const char* path_opt);  // registra outro binario do produto

// ---- telemetria (v1.3): uso por primitiva ----
unsigned long long telemetry_record(const char* kind);
void  telemetry_reset();
unsigned long long telemetry_total();
const char* telemetry_hud(char* out, size_t cap);
void  push_telemetry_api(lua_State* L);
void  telemetry_wave(const char* name);
int   telemetry_publish(const char* path, const char* user);
double prof_last_cpu_ms();

// ---- sandbox (v1.3) ----
int   sandbox_child_main(const char* srcfile, const char* outfile, int budget_ms);

// executa um wave composto (mesmo caminho de hv1.composer.load); usado pelo callback do painel
int composer_load_lua(lua_State* L);

// ultima fonte composta por nome (v1.6b): o publish de 2 argumentos depende disto
const char* composer_last_source(const char* name, size_t* len);

// ---- wavedbg (v1.6) ----
void wavedbg_reset();

// ---- scheduler (task.*) ----
void task_init(lua_State* L);
int  task_step(double now_s);   // threads retomadas neste passo
void push_ref_value(lua_State* L, int ref);  // empilha o valor de um ref do scheduler
int  task_pending();

// ---- thread safety: uma unica VM, acesso serializado entre UI e worker ----
void lock();
void unlock();

// ---- registro ----
void register_all(lua_State* L);
// hook chamado a cada passo do scheduler (UI e CLI ja tem loop); usado por mod_instance p/ sinais
void set_tick_hook(void (*fn)(void));   // registra todos os modulos
void add_tick_hook(void (*fn)(void));   // 2o tick hook (nao sobrescreve o primeiro)
void push_status(lua_State* L);    // tabela {modulo = {state, note, funcs}}
int  module_count();
int  func_count();

} // namespace rbx

// helper: Luau exige debugname em lua_pushcclosurek
#define RBX_CFN(L, f) lua_pushcclosurek((L), (f), #f, 0, NULL)
#define RBX_REG(L, n, f) (lua_pushcclosurek((L), (f), (n), 0, NULL), lua_setfield((L), -2, (n)))
#define RBX_GLOBAL(L, n, f) (lua_pushcclosurek((L), (f), (n), 0, NULL), lua_setglobal((L), (n)))

// Luau: luaL_error e' `l_noret void`; RBX_ERR mantem o tipo int das funcoes C.
#define RBX_ERR(L, ...) (luaL_error((L), __VA_ARGS__), 0)

#ifndef lua_pushglobaltable
#define lua_pushglobaltable(L) lua_pushvalue((L), LUA_GLOBALSINDEX)
#endif

// Luau: lua_pushcfunction exige debugname; Shim unico para UI/CLI/modulos.
#ifndef RBX_PUSHCFN_SHIM
#define RBX_PUSHCFN_SHIM
#ifdef lua_pushcfunction
#undef lua_pushcfunction
#endif
#define lua_pushcfunction(L, f) lua_pushcclosurek((L), (f), #f, 0, NULL)
#endif
