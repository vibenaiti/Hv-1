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

#define PO_PATH_RVA   "C:\\hv\\rva_cache.json"
#define PO_PATH_STATE "C:\\hv\\gt_cache.json"

struct PoRvaCache {
    int loaded, valid, used;
    char path[512];
    char module[64], version[48], hash[64];
    unsigned long long text_size, throw_rva, rawrun_rva, f_call_rva;
    unsigned long long ms_load, ms_validate;
    int anchor_ok, profile_ok;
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
int  po_rva_cache_save(const char* path, const RvaCalReport* cal, const BdReport* bd, const char* module);

// ---- estado (gt + lua_State)
int  po_state_cache_load(const char* path, PoStateCache* out);
int  po_state_cache_validate(DWORD pid, const char* module, PoStateCache* c);
int  po_state_cache_save(const char* path, DWORD pid, const char* module, const char* version,
                         unsigned long long base, unsigned long long state, unsigned long long gt);

// ---- snippet (fonte, digest): registro para telemetria; bytecode fica marcado como indisponivel
struct PoSnippet {
    char name[64];
    unsigned long long src_len;
    char digest[80];      // FNV-1a de 128 bits (nao e' sha256: o nome diz o que e')
    int bytecode_available;      // sempre 0 nesta build, com motivo medido
    char why[160];
};
int  po_snippet_register(const char* name, const char* source, PoSnippet* out);