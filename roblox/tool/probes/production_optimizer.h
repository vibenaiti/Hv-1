// production_optimizer.h — cache de RVAs e de estado (gt/lua_State) entre execuções.
//
// REGRA DURA (sem chutes): um cache só é usado depois de RE-VALIDAR as mesmas propriedades que o
// fizeram funcionar, por leitura de memória no processo vivo:
//   - RVA: a AOB de luaD_throw tem de casar byte a byte na RVA da âncora e o perfil CallS tem de
//     re-classificar em f_call. Se qualquer uma falhar, o cache é descartado (reason nomeado).
//   - Estado: pid + hora de criação do processo + base do módulo têm de casar, e o ponteiro tem de
//     ainda apontar para uma LuaTable que contenha a chave "typeof". Ponteiro de heap não sobrevive
//     a um processo novo, então o pid/create_time é parte da CHAVE, não uma checagem opcional.
//
// O que NÃO está implementado (declarado no JSON): pré-compilação de snippets em bytecode. O repo
// tem o compilador (rbx_compiler.cpp, `compile_source_client()`), mas o cliente tem de consumir o
// blob pelo PRÓPRIO `luau_load`, cuja RVA não está na tabela (e o candidato já medido, 0x2691BD0,
// foi refutado por dump). Sem essa RVA não há como carregar bytecode — e no estado de bootstrapping
// nem `loadstring` existe. Do snippet o otimizador registra só (fonte, digest) e isso é publicado.
#pragma once
#include <windows.h>
#include "rva_calibrator.h"
#include "build_detector.h"
#include "abi_fault_isolator.h"

#define PO_PATH_RVA   "C:\\hv\\rva_cache.json"
#define PO_PATH_STATE "C:\\hv\\gt_cache.json"
#define PO_PATH_ABI   "C:\\hv\\abi_cache.json"

struct PoRvaCache {
    int loaded, valid, used;
    char path[512];
    char module[64], version[48], hash[64];
    unsigned long long text_size, throw_rva, rawrun_rva, f_call_rva, luau_load_rva;
    unsigned long long base_address, ms_load, ms_validate;
    char build_version[48];
    int anchor_ok, profile_ok, prologue_ok, base_ok, version_ok;
    char reason[192];
};

struct PoStateCache {
    int loaded, valid, used;
    char path[512];
    unsigned long long pid, create_time, base, state, gt;
    char module[64], version[48];
    unsigned long long ms_load, ms_validate;
    int key_typeof_ok, tt_ok, gt_field_ok;
    char reason[192];
};

// ---- RVAs
int  po_rva_cache_load(const char* path, PoRvaCache* out);
int  po_rva_cache_validate(DWORD pid, const char* module, PoRvaCache* c);
int  po_rva_cache_save(const char* path, const RvaCalReport* cal, const BdReport* bd, const char* module,
                       unsigned long long base, unsigned long long luau_load_rva);
// marca se a RVA do carregador de bytecode foi resolvida (o que libera o caminho de bytecode)
void po_set_luau_load(unsigned long long rva);
// resolve o carregador de bytecode pela cadeia global loadstring -> CClosure -> XREF (0 = não fechou)
unsigned long long po_resolve_luau_load(DWORD pid, const char* module, unsigned long long gt,
                                        char* why, size_t cap);
unsigned long long po_get_luau_load(void);

// ---- estado (gt + lua_State)
int  po_state_cache_load(const char* path, PoStateCache* out);
int  po_state_cache_validate(DWORD pid, const char* module, PoStateCache* c);
int  po_state_cache_save(const char* path, DWORD pid, const char* module, const char* version,
                         unsigned long long base, unsigned long long state, unsigned long long gt);

// ---- layout da ABI (CallInfo/CallS): cache do que a sonda de falha derivou
struct PoAbiCache {
    int loaded, valid, used;
    char path[512];
    unsigned long long struct_va, struct_size;
    int n_field;
    // kind: 1 = ponteiro mapeado (o valor TEM de ser legível), 2 = inteiro pequeno (<0x10000),
    // 3 = igualdade exata. O valor em CallS.func muda a cada execução (endereço de pilha), então a
    // validação só pode ser por CLASSE — medida no save e re-conferida no load.
    struct { unsigned int offset; int kind; unsigned long long expect; } field[8];
    int n_probe;                              // sondas que a derivação levou
    unsigned long long ms_load, ms_validate;
    char reason[192];
};
int  po_abi_cache_load(const char* path, PoAbiCache* out);
int  po_abi_cache_save(const char* path, const AfiReport* rep, unsigned long long ci_va,
                       unsigned long long size, HANDLE hp);
// valida relendo a struct semeada: cada campo do cache tem de ter o valor esperado
int  po_abi_cache_validate(const PoAbiCache* c, HANDLE hp, unsigned long long ci_va);

// ---- snippet (fonte, digest): registro para telemetria; bytecode fica marcado como indisponivel
struct PoSnippet {
    char name[64];
    unsigned long long src_len;
    char digest[80];      // FNV-1a de 128 bits (nao e' sha256: o nome diz o que e')
    int bytecode_available;      // sempre 0 nesta build, com motivo medido
    char why[160];
};
int  po_snippet_register(const char* name, const char* source, PoSnippet* out);

// ---- LOCAL_BOOTSTRAP: sondagem do carregador interno de place, sem rede e sem sessao ----
// O que da' para medir sem inventar: procurar no .text VIVO as strings que um loader de place usa
// ("LoadPlace", "JoinPlace", "RequestGameJob") e publicar os RVAs dos hits. Um hit de STRING nao e'
// um endereco chamavel — sem assinatura provada a fase NAO chama nada (fail-closed) e o status diz
// por que. READY so' existe quando alguem fornecer uma RVA validada por prologo/ABI; este build
// nunca a fornece, e o JSON publica isso em vez de fingir um bootstrap.
#define PO_LB_NO_SYMBOL      "NO_SYMBOL"
#define PO_LB_STRINGS_ONLY   "STRINGS_ONLY"
#define PO_LB_REF_ORPHAN     "REF_ORPHAN"        // string existe e NENHUMA referencia em memoria legivel
#define PO_LB_REF_UNVALID    "REF_UNVALIDATED"   // ha referencia, mas sem ABI/prologo provados
#define PO_LB_SYMBOL_UNVALID "SYMBOL_UNVALIDATED"
#define PO_LB_READY          "READY"

struct PoLocalBootstrap {
    int attempted, ready;
    char status[24];
    char place_path[260];
    unsigned hits_ascii, hits_utf16, regions_scanned;
    unsigned long long bytes_scanned, ms;
    unsigned long long string_rva[4];
    int n_string_hits;
    int place_file_ok;
    char needle_dump[48];        // 24 B no primeiro hit (prova de que aquilo E' o texto procurado)
    char target[40];             // alvo especifico reconhecido (ex.: o campo LoadPlaceStreamSize)
    unsigned xref_lea, xref_qword;          // referencias ao texto: RIP-rel em .text e qword absoluto
    unsigned long long xref_rva[4];         // RVAs das referencias (0 = nenhuma)
    int n_xref;
    char role[28];               // "DATA_FIELD_SEM_REF" | "TEM_REF" | "INDETERMINADO"
    char why[192];
};
int po_local_bootstrap_probe(DWORD pid, const char* module, const char* place_path, PoLocalBootstrap* out);