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

// ---- censo de strings de SERVICO (READ-ONLY, diagnostico de contexto) ----
// O que isto prova: onde no .text vivo existem os nomes de servico que um script de wave usa, e
// quantas referencias de codigo apontam para cada um. O que NAO prova: que exista um DataModel, nem
// que exista entrada chamavel para "criar servico" — nome de servico e' string de reflexao, e o
// cliente carrega todos eles na tabela de classes mesmo na tela inicial (medido).
#define PO_SVC_MAX 6
struct PoSvcHit {
    char name[24];
    unsigned hits;                     // ocorrencias do texto (ASCII)
    unsigned xref_lea, xref_qword;     // referencias de codigo ao texto
    unsigned long long rva0, xref_rva0;
    char ctx[33];                      // 32 B no primeiro hit
};
struct PoSvcCensus {
    int n;
    PoSvcHit h[PO_SVC_MAX];
    unsigned long long bytes_scanned, ms;
    char note[128];
};
int po_service_census(DWORD pid, const char* module, PoSvcCensus* out);

// ---------------- CENSUS_VALIDATION: DataModel -> Players -> LocalPlayer (READ-ONLY) ----------------
// Caminho: lua_State validado -> gt -> chave "game" (tt=8) -> TObject do DataModel -> filho "Players"
// -> filho de classe "Player" -> LocalPlayer. Cada passo FALHA FECHADO com nome e numero; nada e'
// assumido por offset de dumper. O veredito GO exige as duas provas de identidade pedidas:
//   (a) o LocalPlayer tem um campo (dentro dos primeiros 0x400 B) igual ao endereco de Players, e o
//       offset desse campo e' publicado como MEDIDO (nao herdado);
//   (b) esse campo e' UNICO na janela (dois campos iguais = nao e' ponteiro de pai, e' outra coisa);
//   (c) o UserId da sessao (vindo do log do cliente) aparece na mesma janela.
// Sem userId conhecido o veredito NAO e' GO: fica LOCALPLAYER_UNVERIFIED.
#define PO_CENSUS_NO_STATE    "NO_STATE"
#define PO_CENSUS_NO_GT       "NO_GT"
#define PO_CENSUS_NO_GAME     "NO_GAME_TVALUE"
#define PO_CENSUS_NO_DM       "NO_DATAMODEL"
#define PO_CENSUS_NO_PLAYERS  "NO_PLAYERS"
#define PO_CENSUS_NO_LP       "NO_LOCALPLAYER"
#define PO_CENSUS_LP_UNVERIF  "LOCALPLAYER_UNVERIFIED"
#define PO_CENSUS_GO          "GO"

struct PoCensusReport {
    int attempted, go;
    char status[28];
    unsigned long long state, gt, dm, players, localplayer;
    int game_tt;
    int n_children_dm, n_children_players;
    char dm_class[32], players_name[32], lp_name[32], lp_class[40];
    // servicos de CONTEXTO MINIMO (varridos na MESMA passada do DM, custo ~0):
    unsigned long long workspace, replicated;
    char ws_class[24], rs_class[24];
    int min_context;                                   // dm && workspace && replicated validos
    // metricas do debounce (preenchidas por quem chama; 1 tentativa = censo unico)
    int attempts;
        unsigned long long validation_ms;
        unsigned long long validation_us;                  // soma REAL (QPC): GetTickCount tem passo de 15,6 ms
    int promoted;                                      // 1 = ALLOW_BY_VM_STATUS virou ALLOW_GO
    unsigned long long debounce_ms;
    unsigned long long parent_off, user_off;          // offsets MEDIDOS nesta sessao (0 = nao medido)
        int parent_ok, parent_unique, user_ok;
        int parent_hits, user_hits;                        // quantas vezes o valor apareceu na janela
        int scan_window;                                   // bytes varridos no objeto (publicado)
    unsigned long long expect_user_id;
    unsigned char dump[64];                            // 64 B do LocalPlayer
    char dump_hex[3 * 64 + 1];
    unsigned long long place_id;                       // 0 = nao medido (offset nao e' assumido)
    unsigned long long ms;
    char why[192];
};
int po_census_validation(DWORD pid, const char* module, unsigned long long state_va,
                         unsigned long long gt_in, unsigned long long expect_user_id, PoCensusReport* out);

struct PoCensusGate { int allow; char status[32]; char why[192]; };
// allow = GO do censo OU vm_status == "VM_COM_ANCORA" (contexto de jogo confirmado por outro caminho).
// Em qualquer outro caso allow=0 com motivo nomeado — e' o gate que o --run consulta.
int po_census_gate(const PoCensusReport* rep, const char* vm_status, PoCensusGate* out);

// Contexto minimo sem LocalPlayer: DataModel + Workspace + ReplicatedStorage todos resolvidos na
// caminhada. Serve para scripts que nao dependem do jogador (UI, ReplicatedStorage). NAO e' prova de
// identidade: e' o degrau ABAIXO do GO e so' vale com a flag explicita --no-player-dep.
int po_census_min_context(const PoCensusReport* rep);

// ---- place_id da sessao viva + politica de timeout do debounce ----
// O place_id vem do LOG do cliente (ultima ocorrencia de "game_join_loadtime: placeid:"), porque o
// censo pode nao ter lua_State e o log e' o unico observavel valido nos DOIS estados (lobby e join).
// `found`=1 quando uma linha foi lida; lobby/teardown devolve 0 com motivo.
unsigned long long po_place_id_from_log(const char* log_dir, int* found, char* why, size_t cap);

// Timeout do debounce em funcao do estado: 0 (lobby/boot) = 5000 ms; >0 (join iniciado) = 2000 ms;
// desconhecido = 5000 ms (conservador). A regra existe porque no lobby o LocalPlayer pode demorar
// mais que num join ja iniciado, onde o servidor ja mandou o Player.
unsigned long long po_debounce_timeout_for(unsigned long long place_id, int place_known);

// ---- place_id lido da MEMORIA do DataModel (fonte de verdade) ----
// Descoberta do offset: quando ha' um valor de referencia (log), varre os primeiros 0x400 B do
// DataModel e mede em que offset ele aparece — e' o unico jeito de PROVAR o offset sem tabela por
// build. Depois de medido, `po_set_place_off()` guarda o offset e as leituras seguintes vao direto
// nele, sem log. Sem referencia e sem offset medido, devolve 0 com motivo (nao inventa offset).
int po_place_id_from_memory(DWORD pid, const char* module, unsigned long long dm, unsigned long long hint,
                            unsigned long long* out_value, unsigned int* out_off, char* why, size_t cap);
void po_set_place_off(unsigned int off);
unsigned int po_get_place_off(void);

// ---- DM_FUNCIONAL (aceitacao por CONTEUDO, nao por classe) ----
// Critérios operacionais medidos no cliente (build 0.746.0.55699):
//   (a) qword em dm+off_place == place_id da sessao;
//   (b) vetor de filhos em dm+off_children com contagem plausivel;
//   (c) entre os filhos, um objeto cujo NOME (std::string em +0x68) e' o nome do servico.
// A classe NAO entra: nesta build o class id do bloco "DataModel" (0xCBE) nao aparece no objeto,
// e exigir classe foi o que travou a rodada anterior. Offset medido != offset herdado: os valores
// usados vao publicados no relatorio (off_place/off_children), nunca escondidos.
struct PoDmReport {
    int functional;
    unsigned long long dm, place_id, place_expected, service;
    unsigned int off_place, off_children;
    int n_children, service_index, name_ok, place_ok, vec_ok, vec_model;   // vec_model: 1=inline, 2=ponteiro
    char service_name[32];
    char why[192];
};
int dm_is_functional(DWORD pid, unsigned long long dm, unsigned long long place_expected,
                     unsigned int off_place, unsigned int off_children,
                     const char* service_name, PoDmReport* out);

// ---- LocalPlayer por REGISTRO DE INSTANCIAS (varredura do PlayerList), nunca por offset fixo ----
// Algoritmo: no objeto do servico (Players) procura vetores {start,end} plausiveis; para cada elemento
// do vetor, varre a janela do objeto procurando o qword do UserId (o SELO) e o qword do ponteiro de
// volta para o Players (o Parent). Certifica quando o MESMO objeto casa os dois. Nome/classe sao
// publicados como informacao, nao como criterio: o teste de classe ja' se refutou nesta build.
struct PoPlayerReport {
    int certified;
    unsigned long long players_va, player_va, uid;
    unsigned int off_playerlist, off_parent, off_uid, off_player_field;
    int playerlist_size, candidates, attempts, vectors_seen, uid_only, parent_only;
    unsigned long long uid_va_probe; unsigned int uid_off_probe;
    char name[48];
    char why[224];
};
int dm_find_local_player(DWORD pid, unsigned long long players_va, unsigned long long uid,
                         unsigned long long window, PoPlayerReport* out);

// ================== Sistema de Gestao de Assinaturas (dirigido por dados) ==================
// O mapa (build_signatures.json) e' a fonte dos offsets e das AOBs por build. Nada de offset fixo no
// codigo: build ausente -> ERROR_UNKNOWN_BUILD; campo necessario ausente -> ERROR_INCOMPLETE_SIGNATURE.
struct PoBuildSig {
    char build_id[40], hash[40], measured[256];
    int has_hash, has_place_id, has_children, has_uid, has_parent, has_throw, has_rawrun, has_f_call, has_delta;
    unsigned long long off_place_id, off_children, off_uid, off_parent;
    unsigned long long throw_rva, rawrun_rva, f_call_rva;
    long long delta_rawrun_throw;
    unsigned char aob_throw[32], aob_rawrun[32], aob_f_call[32];
    int aob_throw_len, aob_rawrun_len, aob_f_call_len;
};
int po_load_build_signatures(const char* path, PoBuildSig* out, int max);
const PoBuildSig* po_build_sig_find(const PoBuildSig* list, int n, const char* build_id);

// Derivacao por ancora: throw (AOB unica) -> rawrun (AOB unica + delta do mapa) -> f_call (AOB pode
// repetir: desambigua por XREF ao luaD_rawrunprotected, exigindo UM unico site).
struct PoDeriveReport {
    int ok;
    unsigned long long base, scanned, throw_rva, rawrun_rva, f_call_rva;
    int throw_hits, rawrun_hits, fcall_aob_hits, fcall_xref_sites, rawrun_disambiguated_by_delta;
    long long delta_rawrun_throw;
    char error[48], verdict[360];
};
int po_derive_vm_functions(DWORD pid, const char* module, const PoBuildSig* ref, PoDeriveReport* out);
int po_update_signatures(const char* path, const PoBuildSig* list, int n, const char* build_id,
                         const PoDeriveReport* d, char* why, size_t cap);

// UID da sessao: o LocalPlayer e' certificado pelo Parent e o UserId vem DA MEMORIA (o --uid e' hint).
struct PoSessionUid {
    int ok, mismatch;
    unsigned long long uid_memory, uid_hint, player_va, players_va;
    unsigned int off_uid, off_parent;
    int candidates;
    char why[200];
};
int po_extract_session_uid(DWORD pid, unsigned long long players_va, unsigned long long uid_hint,
                           unsigned int off_uid, unsigned int off_parent, PoSessionUid* out);


// ---- DRIFT TOLERANCE (certificacao por CONTEUDO numa janela) ----
struct PoFuzzyReport {
    int ok, drifted, span, candidates, matched;
    unsigned long long player_va, uid_memory, uid_hint, players_va;
    unsigned int off_uid, off_parent, off_uid_hint, off_parent_hint;
    char why[224];
};
int po_extract_session_uid_fuzzy(DWORD pid, unsigned long long players_va, unsigned long long uid_hint,
                                 unsigned int off_uid_hint, unsigned int off_parent_hint, int span,
                                 PoFuzzyReport* out);

// ---- SESSION STATE MACHINE (mudanca de mundo) ----
struct PoSessionState {
    int state, stable_ticks, resets, recerts, reinjects, anchors_cleared;
    unsigned long long place_id, last_place;
};
int po_session_step(PoSessionState* st, unsigned long long place_now,
                    int (*recert)(void*), int (*reinject)(void*), int (*clear_anchors)(void*),
                    void* ctx, char* why, size_t cap);

// ---- ZERO-CONFIG: o script do usuario ja traz o Core Runtime? ----
struct PoPreprocReport {
    int has_target, has_lock, has_resolver, core_injected, sites;
    char why[200];
};
int po_preproc_script(const unsigned char* blob, int len, PoPreprocReport* out);

// ---- SIGNATURE FALLBACK CHAIN (AOB exata -> estrutural -> anchored guess) ----
struct PoSigChain {
    int tier, hits, guessed;
    unsigned long long value;
    char detail[240];
};
int po_sig_chain(DWORD pid, const char* module, unsigned long long last_known, PoSigChain* out);

// ---- SIGNATURE DRIFT DETECTOR (auto-healing) ----
struct PoDriftReport {
    int detected, fields_checked, fields_drifted, fields_failed;
    long long d_place, d_children, d_uid, d_parent, max_delta;
    char why[256];
};
int po_detect_signature_drift(DWORD pid, unsigned long long dm_va, unsigned long long place_id,
                              unsigned long long players_va, unsigned long long uid,
                              const PoBuildSig* sig, PoDriftReport* out);
int po_overlay_save(const char* path, const char* build_id, const PoDriftReport* d, const PoBuildSig* base);
int po_overlay_load(const char* path, const char* build_id, PoBuildSig* out);

// cache do OFFSET (nunca do valor): a chave e' o modulo, e o offset so' entra depois de MEDIDO com
// referencia. Sem esse cache, cada processo novo precisaria de um hint e a divergencia memoria-vs-log
// ficaria indetectavel (medido: 2a execucao sem hint caia no log).
int  po_place_off_save(const char* module, unsigned int off);
int  po_place_off_load(const char* module, unsigned int* off);