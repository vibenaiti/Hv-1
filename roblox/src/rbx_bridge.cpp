// rbx_bridge.cpp — Ponte de Execucao In-Process (v1.9): aresta 4 do Wave Adapter.
//
// LEIA ISTO ANTES DE MEXER (o desenho e' consequencia de medicao, nao de preferencia):
//
// 1. "In-process" neste produto significa DENTRO DO RUNTIME hv-1 (mo-rbx-host.exe / mo-rbx-ui.exe),
//    que e' o processo dono da VM, dos modulos e do canal de memoria para o cliente. O hv-1 NAO
//    injeta codigo no RobloxPlayerBeta.exe: a primitiva esta' provada e o carregamento esta' BLOQUEADO
//    por medicao (roblox/docs/analysis/inprocess-primitive.md: 0xC000071C por LoadLibrary, por shellcode
//    sRDI E por syscall direta; 416.455 bytes de code_scan divergentes do arquivo em disco; 28 funcoes
//    da ntdll hookadas). Por isso todo objeto criado pela Ponte tem contraparte no heap DESTE processo,
//    e a contraparte no heap do cliente existe para os objetos que JA' estao la (offset + readback).
//
// 2. Toda propriedade escrita pela Ponte e' ESCRITA DE MEMORIA com READBACK. Modo host: alvo = BrSlot
//    (endereco real deste processo). Modo cliente: alvo = VA do objeto no hospedeiro do jogo. Sem
//    readback o log diria write_ok=true sem prova — que e' o que o briefing proibe.
//
// 3. `Instance.new` NAO e' sequestrado por padrao. A porta de falha nomeada do mod_instance e' contrato
//    medido que o gate do v1.8 assere (`run_b.falha_esperada_no_instance`). O seqüestro existe e e'
//    explicito: `hv1.bridge.install_factory()`. O gate antigo segue valido e o novo prova a criacao por
//    factory — as duas coisas, sem mentir em nenhuma.
#include "rbx_core.h"
#include "rbx_bridge.h"
#include "rbx_bridge_api.h"
#include "rbx_waves.h"
#include "rbx_offsets.h"
#include "rbx_instance.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace rbx {

#define BR_MAGIC    0x42524856u          // 'HVRB'
#define BR_MAX      256
#define BR_TEXT     128
#define BR_MAX_EV   32

// CFrame no layout do primitivo: 9 floats de rotacao (OFF_PRIM_ROT) + 3 de posicao (OFF_PRIM_POS).
// O briefing pede "16 floats"; o container real do engine guarda 12 (R00..R22 + X,Y,Z) — os 4 restantes
// sao a 4a coluna da matriz, que o primitivo NAO persiste. Escrever 16 sobrescreveria o campo vizinho.
// Medido e corrigido aqui: 12 floats, 48 bytes.
#define BR_CF_FLOATS 12

// ---------------- slot no heap do hospedeiro ----------------
// v2.0: o slot tem CACHE DE FILHOS proprio (lazy) e contador de proxies vivos. O dtor do userdata
// (lua_newuserdatadtor) e' o gancho de GC disponivel no Luau: nao existe callback de GC, mas o
// finalizador de userdata roda quando o coletor recolhe o proxy.
#define BR_MAX_CACHE 64          // filhos por pai no cache (o cenario do briefing usa 50); acima
                                 // disso o pai fica "overflow" e a consulta cai na varredura direta
struct BrSlot {
    uint32_t magic;
    uint32_t live;            // 1 = espelhado no heap do cliente (remote_ref = VA do objeto)
    uint32_t enabled;
    uint32_t visible;
    float    sizex, sizey;
    float    cf[BR_CF_FLOATS];
    char     text[BR_TEXT];
    char     name[48];
    char     cls[48];
    uint64_t remote_ref;      // VA no cliente (live) | endereco DESTE slot (host)
    uint64_t parent_ref;
    int      cache[BR_MAX_CACHE];   // indices 1-based dos filhos (cache do Parent)
    int      ncache;
    int      cache_dirty;           // 1 = reconstruir sob demanda (lazy load)
    int      cache_overflow;
    int      proxies;               // userdata vivos apontando para este slot
    // ---- v1.14: idempotencia de UI + lifecycle ----
    uint32_t owner;                 // hash do lua_State dono (idempotencia POR ESTADO)
    uint8_t  script_owned;          // 1 = criado pelo factory de um script -> candidato ao reap
    uint8_t  orphan;                // 1 = ultimo proxy foi coletado (sem alca Lua)
    uint8_t  is_ui;                 // 1 = classe de UI (ScreenGui/StarterGui/...)
    // ---- v1.15: polyfill syn.* ----
    uint8_t  protected_gui;         // 1 = syn.protect_gui -> Destroy/reap RECUSAM liberar o slot
    uint8_t  nprot;                 // chaves bloqueadas p/ ESCRITA de outro lua_State
    uint32_t prot_owner;            // dono que registrou as chaves protegidas
    char     prot_keys[4][24];
    // ---- v1.59: o que o RENDERER desenha (fonte de verdade: o slot) ----
    float    posx, posy, scale_x, scale_y, textsize;
    uint32_t bgcol, txtcol, stroke_col; float corner_radius;
};

static BrSlot     g_slot[BR_MAX];
static int        g_nslot = 0;            // posicoes ja' usadas (monotonico, teto BR_MAX)
static lua_State* g_L     = NULL;

// contadores do laudo (hv1.bridge.stats / memory / gate)
static int g_created = 0, g_services = 0, g_cache_hits = 0, g_cfwrites = 0, g_rbfail = 0, g_events = 0;
static int g_factory = 0;
static int g_slot_used = 0, g_high_water = 0, g_recycled = 0;
static int g_proxies = 0, g_proxy_gc = 0;
static int g_dedup_hits = 0, g_dedup_merged = 0, g_reaped = 0, g_adopted = 0;
static int g_syn_protected = 0, g_syn_index = 0, g_syn_refused = 0;   // v1.15
static int g_sig_connects = 0, g_sig_disconnects = 0;                 // v1.16
// v1.17: varredura do Event Bus com intervalo configuravel + deduplicacao de rajada
static int    g_sig_interval_ms = 16;      // padrao 16 ms (~60 FPS); hv1.signal.set_interval(ms)
static double g_sig_last_scan_us = 0;
static int g_sig_dedup = 0;
static double qpc_us();      // v1.17 (definida mais abaixo; a deduplicacao do Event Bus usa o mesmo relogio)
// v1.18: cronometragem da entrega (pedido: LATENCY: signal=... delta_ms=...) e diff de PlayerRemoving
static double g_scan_t0_us = 0;
static double g_lat_max_ms = 0, g_lat_sum_ms = 0;
static int    g_lat_n = 0;
struct BrDedup { char sig[32]; uint64_t va; double t_us; };
static BrDedup g_dedup[32];
static int     g_ndedup = 0;
// true = a rajada deve ser IGNORADA (mesmo sinal+VA disparado ha' menos de 10 ms)
static int dedup_block(const char* sig, uint64_t va) {
    double now = qpc_us();
    for (int i = 0; i < g_ndedup; i++) {
        if (!_stricmp(g_dedup[i].sig, sig) && g_dedup[i].va == va) {
            if (now - g_dedup[i].t_us < 10000.0) { g_sig_dedup++; return 1; }
            g_dedup[i].t_us = now;
            return 0;
        }
    }
    if (g_ndedup < 32) { strncpy_s(g_dedup[g_ndedup].sig, sizeof(g_dedup[0].sig), sig, _TRUNCATE);
                         g_dedup[g_ndedup].va = va; g_dedup[g_ndedup].t_us = now; g_ndedup++; }
    return 0;
}

// ---- v1.14: idempotencia de UI por lua_State ----
// Assinatura = (dono, ClassName, Name). O dono e' o lua_State que criou: dois scripts em estados
// diferentes tem "seus" MyHUD (decisao do pedido). A dedupe so' dispara quando ha' PARENT (criacao com
// pai, ou escrita de Parent num slot de UI) — sem isso, N ScreenGuis sem pai num laco colapsariam num
// so' (e a suite do v1.10 depende de 100 slots distintos nesse cenario).
static uint32_t owner_of(lua_State* S) { return (uint32_t)(((uintptr_t)S >> 4) & 0xFFFFFF); }
static int is_ui_class(const char* cls) {
    if (!cls) return 0;
    static const char* k[] = { "ScreenGui", "StarterGui", "BillboardGui", "SurfaceGui", "TextLabel",
                               "Frame", "TextButton", "ImageLabel", "ScrollingFrame", NULL };
    for (int i = 0; k[i]; i++) if (!_stricmp(cls, k[i])) return 1;
    return 0;
}
static int ui_is_owner_slot(BrSlot* s, uint32_t owner, const char* cls, const char* name);
static BrSlot* find_ui_twin(uint32_t owner, const char* cls, const char* name, int require_parent) {
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC || !s->is_ui || s->owner != owner) continue;
        if (_stricmp(s->cls, cls) != 0) continue;
        if (_stricmp(s->name, name) != 0) continue;
        if (require_parent && !s->parent_ref) continue;
        return s;
    }
    return NULL;
}
static int ui_is_owner_slot(BrSlot* s, uint32_t owner, const char* cls, const char* name) {
    return s && s->magic == BR_MAGIC && s->is_ui && s->owner == owner &&
           !_stricmp(s->cls, cls) && !_stricmp(s->name, name);
}

// ---------------- atividade (Adaptive Pumping) ----------------
// QPC: GetTickCount64 tem passo de 15,6 ms e mediria zero em tudo que o pump adaptativo mede.
// A frequencia e' inicializada NA PROPRIA leitura: com o init dentro de qpc_ticks(), a 1a chamada a
// qpc_us() lia g_qpc_freq==0 e devolvia 0.0 para sempre — o deadline do pump_adaptive nunca vencia e
// o modo travava num laco apertado (medido: timeout de 180 s na bancada).
static unsigned long long g_qpc_freq = 0;
static double qpc_us() {
    LARGE_INTEGER c;
    if (!g_qpc_freq) QueryPerformanceFrequency((LARGE_INTEGER*)&g_qpc_freq);
    QueryPerformanceCounter(&c);
    return g_qpc_freq ? (double)c.QuadPart * 1000000.0 / (double)g_qpc_freq : 0.0;
}

static int g_api_calls = 0;                          // total (informativo)
static int g_win_calls = 0;
static double g_win_t0 = 0.0;

static void api_tick() { g_api_calls++; g_win_calls++; }

double bridge_activity_rate() {
    double now = qpc_us();
    if (g_win_t0 <= 0.0) { g_win_t0 = now; g_win_calls = 0; return 0.0; }
    double dt = (now - g_win_t0) / 1000.0;            // ms
    if (dt < 1000.0) return (double)g_win_calls * 1000.0 / (dt > 0.0 ? dt : 1.0);
    double rate = (double)g_win_calls * 1000.0 / dt;  // fecha a janela de 1 s
    g_win_t0 = now;
    g_win_calls = 0;
    return rate;
}

int bridge_live() { return attached() ? 1 : 0; }

// ---------------- forward decls ----------------
static int br_push(lua_State* S, int idx);
static int br_index(lua_State* S);
static int br_newindex(lua_State* S);
static int br_tostring(lua_State* S);
static int br_findfirstchild(lua_State* S);
static int br_getchildren(lua_State* S);
static int br_isa(lua_State* S);
static int br_destroy(lua_State* S);
extern "C" int rbx_cf_from_ud(lua_State* S, int i, float cf[12]);   // v1.15 (mod_instance.cpp: dono do tipo)
static uint64_t bridge_playergui();          // v1.15 (definida mais abaixo; usada nos diagnosticos de UI)
static int br_getfullname(lua_State* S);
static int bridge_fire(lua_State* S, const char* sig, uint64_t arg_inst, int has_arg);
static int bridge_tick_impl(lua_State* S);

// ---------------- helpers (o Luau nao tem luaL_testudata) ----------------
static int is_meta(lua_State* S, int i, const char* tname) {
    if (!lua_getmetatable(S, i)) return 0;
    luaL_getmetatable(S, tname);
    int eq = lua_rawequal(S, -1, -2);
    lua_pop(S, 2);
    return eq;
}

// ---------------- cache de filhos (Parent Cache Reconciler, v2.0) ----------------
// O cache vive no PAI (indices 1-based dos filhos). Ele e' LAZY: create/reparenteio/destroy apenas
// marcam o pai como sujo; a lista e' reconstruida na primeira consulta (FindFirstChild/GetChildren/
// reconcile). Sem isso, cada consulta varria os 256 slots.
static void br_parent_dirty(uint64_t parent_ref) {
    if (!parent_ref) return;
    for (int i = 0; i < g_nslot; i++)
        if (g_slot[i].magic == BR_MAGIC && g_slot[i].remote_ref == parent_ref) { g_slot[i].cache_dirty = 1; return; }
}
static int br_cache_rebuild(BrSlot* s) {          // devolve ncache; marca overflow se passar do teto
    s->ncache = 0; s->cache_overflow = 0; s->cache_dirty = 0;
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* c = &g_slot[i];
        if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
        if (s->ncache < BR_MAX_CACHE) s->cache[s->ncache++] = i + 1;
        else { s->cache_overflow = 1; break; }
    }
    return s->ncache;
}

static BrSlot* slotof(int idx) {
    return (idx > 0 && idx <= g_nslot && g_slot[idx - 1].magic == BR_MAGIC) ? &g_slot[idx - 1] : NULL;
}
struct BrProxy { int idx; };
static BrProxy* toprox(lua_State* S, int i) { return (BrProxy*)luaL_checkudata(S, i, "RBX.BridgeInst"); }

// dtor do userdata = gancho de GC do Luau (v2.0). Roda quando o coletor recolhe o proxy: decrementa a
// contagem de proxies do slot e o contador global. O slot NAO e' liberado aqui — o objeto do heap do
// host continua existindo (o proxy e' so' a alca); quem libera o slot e' Destroy().
static void br_proxy_dtor(lua_State* /*L*/, void* ud) {
    BrProxy* p = (BrProxy*)ud;
    if (p && p->idx > 0 && p->idx <= g_nslot) {
        BrSlot* s = &g_slot[p->idx - 1];
        if (s->magic == BR_MAGIC && s->proxies > 0) s->proxies--;
        // v1.14: ultimo proxy de um objeto criado por SCRIPT -> slot fica ORFAO (sem alca Lua). O
        // reap do reconcile() libera. O dtor e' C-safe: so' mexe em estado C++ (nunca chama Lua).
        if (s->magic == BR_MAGIC && s->script_owned && s->proxies == 0) s->orphan = 1;
    }
    g_proxies--;
    g_proxy_gc++;
}

// ---------------- memoria: slot do host OU memoria do cliente ----------------
// live=1 -> canal do cliente (rbx::mem_read/mem_write, fail-closed)
// live=0 -> memoria DESTE processo (ponteiro direto; igualmente memoria, com readback)
static int br_rd(uint64_t va, int live, void* out, uint32_t n) {
    if (!va) return 0;
    if (live) return mem_read(va, out, n) ? 1 : 0;
    memcpy(out, (const void*)(uintptr_t)va, n);
    return 1;
}
static int br_wr(uint64_t va, int live, const void* in, uint32_t n) {
    if (!va) return 0;
    if (live) return mem_write(va, in, n) ? 1 : 0;
    memcpy((void*)(uintptr_t)va, in, n);
    return 1;
}

// ---------------- CFrame (12 floats) ----------------
static void cf_ident(float cf[BR_CF_FLOATS]) {
    static const float ident[BR_CF_FLOATS] = {1,0,0, 0,1,0, 0,0,1, 0,0,0};
    memcpy(cf, ident, sizeof(ident));
}
static int cframe_get(uint64_t ref, int live, float cf[BR_CF_FLOATS]) {
    if (!live) {
        BrSlot* t = (BrSlot*)(uintptr_t)ref;
        if (!t || t->magic != BR_MAGIC) return 0;
        return br_rd((uint64_t)(uintptr_t)&t->cf[0], 0, cf, 48);
    }
    // v1.13: a Camera NAO tem primitivo — o engine guarda a posicao dela em OFF_CAM_POS. Sem esta
    // ramo, ler `camera.CFrame` depois de escrever devolvia nil (medido no smoke: readback_ok=0).
    {
        char cls[64] = {0};
        classname_of(ref, cls, sizeof(cls));
        if (!_stricmp(cls, "Camera")) {
            float p[3] = {0, 0, 0};
            if (!mem_read(ref + OFF_CAM_POS, p, 12)) return 0;
            cf_ident(cf);
            cf[9] = p[0]; cf[10] = p[1]; cf[11] = p[2];
            return 1;
        }
    }
    uint64_t prim = r64(ref + OFF_PART_PRIM);
    if (!is_ptr(prim)) return 0;
    if (!mem_read(prim + OFF_PRIM_ROT, cf, 36)) return 0;
    if (!mem_read(prim + OFF_PRIM_POS, cf + 9, 12)) return 0;
    return 1;
}
static int cframe_write(uint64_t ref, int live, const float cf[BR_CF_FLOATS]) {
    float rb[BR_CF_FLOATS] = {0};
    if (!live) {
        BrSlot* t = (BrSlot*)(uintptr_t)ref;
        if (!t || t->magic != BR_MAGIC) { g_rbfail++; return 0; }
        if (!br_wr((uint64_t)(uintptr_t)&t->cf[0], 0, cf, 48)) { g_rbfail++; return 0; }
        if (!br_rd((uint64_t)(uintptr_t)&t->cf[0], 0, rb, 48))  { g_rbfail++; return 0; }
    } else {
        uint64_t prim = r64(ref + OFF_PART_PRIM);
        if (!is_ptr(prim)) { g_rbfail++; return 0; }
        if (!mem_write(prim + OFF_PRIM_ROT, cf, 36))     { g_rbfail++; return 0; }
        if (!mem_write(prim + OFF_PRIM_POS, cf + 9, 12)) { g_rbfail++; return 0; }
        if (!mem_read(prim + OFF_PRIM_ROT, rb, 36) || !mem_read(prim + OFF_PRIM_POS, rb + 9, 12)) { g_rbfail++; return 0; }
    }
    for (int i = 0; i < BR_CF_FLOATS; i++) if (rb[i] != cf[i]) { g_rbfail++; return 0; }
    return 1;
}

// ---------------- proxy Lua ----------------
static int br_push(lua_State* S, int idx) {
    BrProxy* p = (BrProxy*)lua_newuserdatadtor(S, sizeof(BrProxy), br_proxy_dtor);
    p->idx = idx;
    luaL_getmetatable(S, "RBX.BridgeInst");
    lua_setmetatable(S, -2);
    BrSlot* s = slotof(idx);
    if (s) { s->proxies++; g_proxies++; }
    return 1;
}

// resolve proxy da Ponte OU instancia viva -> (ref, live)
static int resolve_target(lua_State* S, int i, uint64_t* ref, int* live) {
    if (is_meta(S, i, "RBX.BridgeInst")) {
        BrSlot* s = slotof(toprox(S, i)->idx);
        if (!s) return 0;
        *ref = s->remote_ref; *live = (int)s->live;
        return 1;
    }
    if (is_meta(S, i, "RBX.Instance")) { *ref = instance_va(S, i); *live = 1; return 1; }
    return 0;
}

static int br_alloc(const char* cls, uint64_t parent_ref, int live, uint64_t client_ref, uint32_t owner, int script_owned) {
    int idx = -1;
    for (int i = 0; i < g_nslot; i++) if (g_slot[i].magic != BR_MAGIC) { idx = i; g_recycled++; break; }
    if (idx < 0) {
        if (g_nslot >= BR_MAX) return 0;
        idx = g_nslot++;
    }
    BrSlot* s = &g_slot[idx];
    memset(s, 0, sizeof(*s));
    s->magic      = BR_MAGIC;
    s->live       = (uint32_t)live;
    s->remote_ref = (live && is_ptr(client_ref)) ? client_ref : (uint64_t)(uintptr_t)s;
    s->parent_ref = parent_ref;
    s->enabled    = 1;
    s->visible    = 1;
    s->owner      = owner;
    s->script_owned = (uint8_t)(script_owned ? 1 : 0);
    s->is_ui      = (uint8_t)(is_ui_class(cls) ? 1 : 0);
    cf_ident(s->cf);
    strncpy_s(s->cls, sizeof(s->cls), cls ? cls : "Instance", _TRUNCATE);
    strncpy_s(s->name, sizeof(s->name), cls ? cls : "Instance", _TRUNCATE);
    g_created++;
    g_slot_used++;
    if (g_slot_used > g_high_water) g_high_water = g_slot_used;
    br_parent_dirty(parent_ref);
    return idx + 1;                        // indice 1-based
}

static uint64_t parent_ref_of(lua_State* S, int i) {
    if (lua_isnil(S, i)) return 0;
    if (is_meta(S, i, "RBX.BridgeInst")) { BrSlot* ps = slotof(toprox(S, i)->idx); return ps ? ps->remote_ref : 0; }
    if (is_meta(S, i, "RBX.Instance"))   { return instance_va(S, i); }
    return 0;
}

static int br_create(lua_State* S, const char* cls, uint64_t parent_ref) {
    api_tick();
    if (!cls || !cls[0]) { lua_pushnil(S); lua_pushstring(S, "BRIDGE_BAD_CLASS"); return 2; }
    uint32_t owner = owner_of(S);
    // v1.14: IDEMPOTENCIA DE UI. Assinatura = (dono, ClassName, Name). So' deduplica quando ha' PAI
    // (criacao com pai): sem isso N ScreenGuis sem pai num laco virariam um so' — e a suite do v1.10
    // depende de 100 slots distintos nesse cenario.
    if (is_ui_class(cls) && parent_ref) {
        BrSlot* twin = find_ui_twin(owner, cls, cls, 1);
        if (twin) {
            g_dedup_hits++;
            log("UI_DEDUP: class=%s name=%s parent_ref=0x%llX -> slot existente 0x%llX (idempotente, sem alocar)",
                cls, twin->name, (unsigned long long)parent_ref, (unsigned long long)twin->remote_ref);
            return br_push(S, (int)(twin - g_slot) + 1);
        }
    }
    int idx = br_alloc(cls, parent_ref, 0, 0, owner, 1);
    if (!idx) { lua_pushnil(S); lua_pushstring(S, "BRIDGE_SLOT_LIMIT"); return 2; }
    BrSlot* s = slotof(idx);
    log("INSTANCE_CREATED: class=%s, remote_ref=0x%llX, parent_ref=0x%llX, heap=host",
        cls, (unsigned long long)s->remote_ref, (unsigned long long)parent_ref);
    // v1.15: diagnostico de UI no cliente REAL (pedido): cada criacao de classe de UI imprime o slot, o
    // Parent PEDIDO e o PlayerGui que a Ponte esta' achando AGORA no alvo. Sem este par de linhas, "a UI
    // nao apareceu" nao diz se o problema e' o PlayerGui (nil/VA errada) ou o attach.
    if (s->is_ui) {
        uint64_t pg = bridge_playergui();
        log("UI_CREATE: class=%s name=%s parent_va=0x%llX", cls, s->name, (unsigned long long)parent_ref);
        log("UI_PARENT_CHECK: player_gui_found=%s va=0x%llX (parent_pedido=0x%llX)",
            is_ptr(pg) ? "true" : "false", (unsigned long long)pg, (unsigned long long)parent_ref);
    }
    br_push(S, idx);
    return 1;
}

// v1.57: identidade canonica de um objeto criado pela Ponte (usada pela camada de instancia).
bool bridge_ref_of(lua_State* S, int idx, uint64_t* out) {
    if (!S || !out) return false;
    if (!is_meta(S, idx, "RBX.BridgeInst")) return false;
    BrSlot* s = slotof(toprox(S, idx)->idx);
    if (!s) return false;
    *out = s->remote_ref ? s->remote_ref : (0x8000000000000000ULL | (uint64_t)(s - g_slot + 1));
    return true;
}

static int l_br_create_instance(lua_State* S) {
    const char* cls = luaL_checkstring(S, 1);
    return br_create(S, cls, lua_gettop(S) >= 2 ? parent_ref_of(S, 2) : 0);
}

static int l_br_factory_new(lua_State* S) {
    const char* cls = luaL_checkstring(S, 1);
    return br_create(S, cls, lua_gettop(S) >= 2 ? parent_ref_of(S, 2) : 0);
}

static int l_br_install_factory(lua_State* S) {
    lua_getglobal(S, "Instance");
    if (!lua_istable(S, -1)) {
        lua_pop(S, 1);
        lua_newtable(S);
        lua_pushvalue(S, -1);
        lua_setglobal(S, "Instance");
    }
    lua_pushcclosurek(S, l_br_factory_new, "new", 0, NULL);
    lua_setfield(S, -2, "new");
    lua_pop(S, 1);
    g_factory = 1;
    log("FACTORY_INSTALLED: Instance.new -> bridge.create_instance (opt-in; a porta de falha do v1.8 segue sendo o padrao)");
    lua_pushboolean(S, 1);
    return 1;
}

// ---------------- Service Router ----------------
struct BrSvc { char name[48]; uint64_t live_ref; int idx; };
static BrSvc g_svc[64];
static int   g_nsvc = 0;

static int l_br_get_service(lua_State* S) {
    api_tick();
    const char* name = luaL_checkstring(S, 1);
    uint64_t dm = datamodel();
    uint64_t live_ref = 0;
    if (is_ptr(dm)) {
        live_ref = find_child(dm, name);
        if (!is_ptr(live_ref)) live_ref = find_child_by_class(dm, name);
        if (!is_ptr(live_ref) && name_loose_eq(name, "Workspace")) live_ref = r64(dm + OFF_DM_WORKSPACE);
    }
    for (int i = 0; i < g_nsvc; i++) {                 // cache: serve sem tocar a memoria do cliente
        if (_stricmp(g_svc[i].name, name)) continue;
        g_cache_hits++;
        uint64_t shown = g_svc[i].live_ref;
        if (is_ptr(live_ref)) shown = live_ref;
        else if (!shown && g_svc[i].idx) { BrSlot* s = slotof(g_svc[i].idx); if (s) shown = s->remote_ref; }
        log("SERVICE_RESOLVED: name=%s, remote_ref=0x%llX, cached=1, reason=cache_hit", name, (unsigned long long)shown);
        if (g_svc[i].idx) return br_push(S, g_svc[i].idx);
        return push_instance(S, live_ref);
    }
    if (is_ptr(live_ref)) {
        if (g_nsvc < 64) { strncpy_s(g_svc[g_nsvc].name, sizeof(g_svc[0].name), name, _TRUNCATE); g_svc[g_nsvc].live_ref = live_ref; g_svc[g_nsvc].idx = 0; g_nsvc++; }
        g_services++;
        log("SERVICE_RESOLVED: name=%s, remote_ref=0x%llX, cached=0 (heap=client), reason=datamodel_walk", name, (unsigned long long)live_ref);
        return push_instance(S, live_ref);
    }
    // cliente ausente/menu: o servico existe no heap do HOSPEDEIRO — nunca nil silencioso
    int idx = br_alloc(name, 0, 0, 0, 0, 0);   // slot de servico NAO e' de script (nao sofre reap)
    if (idx) {
        if (g_nsvc < 64) { strncpy_s(g_svc[g_nsvc].name, sizeof(g_svc[0].name), name, _TRUNCATE); g_svc[g_nsvc].live_ref = 0; g_svc[g_nsvc].idx = idx; g_nsvc++; }
        g_services++;
        log("SERVICE_RESOLVED: name=%s, remote_ref=0x%llX, cached=0 (heap=host), reason=%s", name,
            (unsigned long long)g_slot[idx-1].remote_ref,
            is_ptr(dm) ? "resolve_falhou" : "absent_no_datamodel");
        return br_push(S, idx);
    }
    log("SERVICE_UNRESOLVED: name=%s (nem no DataModel do cliente, nem no heap do host)", name);
    lua_pushnil(S);
    return 1;
}

// ---------------- CFrame Bridge ----------------
static struct { uint64_t live_ref; int live; int locked; float tx, ty, tz; } g_tgt = { 0, 1, 0, 0.0f, 100.0f, 0.0f };

static int push_cframe(lua_State* S, const float cf[BR_CF_FLOATS]) {
    lua_getglobal(S, "CFrame");                        // metatable RBX.CFrame do mod_instance (3 floats)
    if (!lua_istable(S, -1)) { lua_pop(S, 1); lua_pushnil(S); return 1; }
    lua_getfield(S, -1, "new");
    lua_remove(S, -2);
    lua_pushnumber(S, cf[9]); lua_pushnumber(S, cf[10]); lua_pushnumber(S, cf[11]);
    if (lua_pcall(S, 3, 1, 0) != 0) { lua_pop(S, 1); lua_pushnil(S); return 1; }
    return 1;
}

static void log_cframe(uint64_t ref, int live, const float cf[BR_CF_FLOATS], int ok) {
    log("CFRAME_BRIDGE: target=%.0f,%.0f,%.0f, remote_ref=0x%llX, write_ok=%s (mode=%s, %d floats, readback=%s)",
        cf[9], cf[10], cf[11], (unsigned long long)ref, ok ? "true" : "false",
        live ? "client" : "host", BR_CF_FLOATS, ok ? "ok" : "FAIL");
}

static int l_br_set_cframe(lua_State* S) {
    api_tick();
    uint64_t ref = 0; int live = 0;
    if (!resolve_target(S, 1, &ref, &live)) return RBX_ERR(S, "set_cframe espera BridgeInst ou Instance");
    float cf[BR_CF_FLOATS];
    if (lua_istable(S, 2)) {
        cf_ident(cf);
        for (int i = 0; i < BR_CF_FLOATS; i++) { lua_rawgeti(S, 2, i + 1); if (lua_isnumber(S, -1)) cf[i] = (float)lua_tonumber(S, -1); lua_pop(S, 1); }
    } else {
        cf_ident(cf);
        cf[9]  = (float)luaL_checknumber(S, 2);
        cf[10] = (float)luaL_optnumber(S, 3, 0);
        cf[11] = (float)luaL_optnumber(S, 4, 0);
    }
    int ok = cframe_write(ref, live, cf);
    g_cfwrites++;
    log_cframe(ref, live, cf, ok);
    lua_pushboolean(S, ok);
    return 1;
}

static int l_br_get_cframe(lua_State* S) {
    uint64_t ref = 0; int live = 0;
    if (!resolve_target(S, 1, &ref, &live)) return RBX_ERR(S, "get_cframe espera BridgeInst ou Instance");
    float cf[BR_CF_FLOATS] = {0};
    if (!cframe_get(ref, live, cf)) { lua_pushnil(S); return 1; }
    return push_cframe(S, cf);
}

static int l_br_set_target(lua_State* S) {
    g_tgt.tx = (float)luaL_checknumber(S, 1);
    g_tgt.ty = (float)luaL_checknumber(S, 2);
    g_tgt.tz = (float)luaL_optnumber(S, 3, 0);
    lua_pushboolean(S, 1);
    return 1;
}
static int l_br_lock(lua_State* S) { g_tgt.locked = lua_toboolean(S, 1) ? 1 : 0; lua_pushboolean(S, 1); return 1; }

static int l_br_bind_target(lua_State* S) {          // sem cliente: o wave aponta o alvo do lock
    uint64_t ref = 0; int live = 0;
    if (!resolve_target(S, 1, &ref, &live)) return RBX_ERR(S, "bind_target espera BridgeInst ou Instance");
    g_tgt.live_ref = ref;
    g_tgt.live     = live;
    log("CFRAME_TARGET_BOUND: remote_ref=0x%llX (%s)", (unsigned long long)ref, live ? "client" : "host");
    lua_pushboolean(S, 1);
    return 1;
}

static int find_hrp(uint64_t* ref, int* live) {
    if (is_ptr(g_tgt.live_ref)) { *ref = g_tgt.live_ref; *live = g_tgt.live; return 1; }
    uint64_t dm = datamodel();
    if (!is_ptr(dm)) return 0;
    uint64_t players = find_child(dm, "Players");
    if (!is_ptr(players)) players = find_child_by_class(dm, "Players");
    if (!is_ptr(players)) return 0;
    uint64_t lp = r64(players + OFF_PLAYERS_LOCAL);
    if (!is_ptr(lp)) return 0;
    uint64_t ch = r64(lp + OFF_PLAYER_CHAR);
    if (!is_ptr(ch)) return 0;
    uint64_t hrp = find_child(ch, "HumanoidRootPart");
    if (!is_ptr(hrp)) return 0;
    *ref = hrp; *live = 1;
    return 1;
}

// ---------------- Event Bus ----------------
struct BrEv { char sig[32]; int ref; int dead; uint64_t va; int once; };   // v1.16: va = chave de origem
static BrEv     g_ev[BR_MAX_EV];
static int      g_nev = 0;
static uint64_t g_seen[64];
static int      g_nseen = 0;

// v1.16: rastro de filhos ja' vistos, por PAI (VA) — base do ChildAdded/CharacterAdded chaveados.
struct BrSeen { uint64_t parent; uint64_t child; };
static BrSeen g_cseen[256];
static int    g_ncseen = 0;
static int seen_child_add(uint64_t parent, uint64_t child) {
    for (int i = 0; i < g_ncseen; i++) if (g_cseen[i].parent == parent && g_cseen[i].child == child) return 0;
    if (g_ncseen < 256) { g_cseen[g_ncseen].parent = parent; g_cseen[g_ncseen].child = child; g_ncseen++; }
    return 1;
}

// v1.23 (D.3): o delta e' medido a partir do instante de EMISSAO do evento (QPC capturado no ponto em
// que o evento nasce: fim da varredura no alvo, ou a propria chamada de fire no caminho local).
// Antes: lat_ms usava g_scan_t0_us, que e' 0.0 no caminho local (delta=0 sempre) e FICAVA VELHO
// quando um scan antigo tinha rodado (delta inflado).
static int bridge_fire_keyed(lua_State* S, const char* sig, uint64_t src_va, uint64_t arg_inst, int has_arg, double t_emit_us);
static int bridge_fire(lua_State* S, const char* sig, uint64_t arg_inst, int has_arg) {
    return bridge_fire_keyed(S, sig, 0, arg_inst, has_arg, qpc_us());
}
static int bridge_fire_keyed(lua_State* S, const char* sig, uint64_t src_va, uint64_t arg_inst, int has_arg, double t_emit_us) {
    if (!S || !sig) return 0;
    int invoked = 0;
    for (int i = 0; i < g_nev; i++) {
        if (g_ev[i].dead || _stricmp(g_ev[i].sig, sig)) continue;
        // v1.16: registro POR VIRTUAL ADDRESS da origem (pedido: "usando a VA como chave"). va==0 no
        // handler = qualquer origem (o hv1.bridge.on de sempre).
        if (g_ev[i].va && src_va && g_ev[i].va != src_va) continue;
        // v1.17: deduplicacao de rajada — o engine pode disparar o mesmo sinal varias vezes por frame
        if (dedup_block(sig, src_va)) continue;
        push_ref_value(S, g_ev[i].ref);
        if (!lua_isfunction(S, -1)) { lua_pop(S, 1); continue; }
        int nargs = 0;
        if (has_arg) { push_instance(S, arg_inst); nargs = 1; }
        if (lua_pcall(S, nargs, 0, 0) != 0) {
            const char* e = lua_tostring(S, -1);
            log("[erro] bridge handler %s: %s", sig, e ? e : "?");
            lua_pop(S, 1);
        } else {
            invoked++;
            if (g_ev[i].once) g_ev[i].dead = 1;
        }
    }
    g_events++;
    // v1.20: DEBUG_DISPATCH — mostra a chave usada no DISPARO e todas as chaves registradas para o sinal.
    // Era isso que faltava para provar a hipotese do pedido (connect com VA diferente do diff).
    {
        char regs[160] = "";
        char tmp[40];
        for (int i = 0; i < g_nev && i < 8; i++) {
            if (g_ev[i].dead || _stricmp(g_ev[i].sig, sig)) continue;
            _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "0x%llX ", (unsigned long long)g_ev[i].va);
            strncat_s(regs, sizeof(regs), tmp, _TRUNCATE);
        }
        log("DEBUG_DISPATCH: signal=%s key=0x%llX registrados=[%s] handlers=%d", sig,
            (unsigned long long)src_va, regs, invoked);
    }
    // v1.18: latencia = do inicio da varredura (quando o evento foi DETECTADO no alvo) ate' a chamada do
    // handler Lua. E' o numero do pedido: LATENCY: signal=... delta_ms=...
    double t_emit = (t_emit_us > 0.0) ? t_emit_us : g_scan_t0_us;
    double lat_ms = (t_emit > 0.0) ? (qpc_us() - t_emit) / 1000.0 : 0.0;
    if (lat_ms < 0.0) lat_ms = 0.0;
    if (invoked) {
        g_lat_sum_ms += lat_ms; g_lat_n++;
        if (lat_ms > g_lat_max_ms) g_lat_max_ms = lat_ms;
    }
    log("LATENCY: signal=%s, src=0x%llX, delta_ms=%.3f, handler_invoked=%s",
        sig, (unsigned long long)src_va, lat_ms, invoked ? "true" : "false");
    log("EVENT_BRIDGED: signal=%s, src=0x%llX, payload=%s, handler_invoked=%s",
        sig, (unsigned long long)src_va, has_arg ? "instance" : "none", invoked ? "true" : "false");
    return invoked;
}

// ---------------- tick (CFrame Lock + PlayerAdded do cliente) ----------------
static int g_pg_cache = 0;
static uint64_t g_pg_last = 0;

static int bridge_tick_impl(lua_State* S) {
    int acts = 0;
    // v1.15: REBIND AUTOMATICO do PlayerGui. No cliente real o PlayerGui troca de endereco no respawn; o
    // pedido exige que a UI criada pela Ponte seja re-ancorada SEM o usuario rodar o script de novo.
    // Varredura a cada 120 ticks (barata) e so' quando ha' slot de UI vivo.
    if (attached() && ++g_pg_cache >= 120) {
        g_pg_cache = 0;
        int ui = 0;
        for (int i = 0; i < g_nslot; i++) if (g_slot[i].magic == BR_MAGIC && g_slot[i].is_ui) ui++;
        if (ui) {
            uint64_t pg = bridge_playergui();
            if (is_ptr(pg) && pg != g_pg_last) {
                int moved = 0;
                for (int i = 0; i < g_nslot; i++) {
                    BrSlot* s = &g_slot[i];
                    if (s->magic != BR_MAGIC || !s->is_ui) continue;
                    if (s->parent_ref == g_pg_last || !is_ptr(s->parent_ref)) {   // estava no PlayerGui antigo
                        br_wr((uint64_t)(uintptr_t)&s->parent_ref, 0, &pg, 8);
                        br_parent_dirty(pg);
                        moved++;
                    }
                }
                log("UI_REBIND: playergui 0x%llX -> 0x%llX (respawn), ui_slots=%d reancorados=%d",
                    (unsigned long long)g_pg_last, (unsigned long long)pg, ui, moved);
                g_pg_last = pg;
                acts++;
            } else if (is_ptr(pg)) {
                g_pg_last = pg;
            }
        }
    }
    if (g_tgt.locked) {
        uint64_t ref = 0; int live = 1;
        if (find_hrp(&ref, &live)) {
            float cf[BR_CF_FLOATS] = {0};
            if (cframe_get(ref, live, cf)) {
                float dx = cf[9] - g_tgt.tx, dy = cf[10] - g_tgt.ty, dz = cf[11] - g_tgt.tz;
                if (sqrtf(dx*dx + dy*dy + dz*dz) > 0.01f) {
                    cf_ident(cf);
                    cf[9] = g_tgt.tx; cf[10] = g_tgt.ty; cf[11] = g_tgt.tz;
                    int ok = cframe_write(ref, live, cf);
                    g_cfwrites++;
                    log_cframe(ref, live, cf, ok);
                    acts++;
                }
            }
        }
    }
    if (S && attached() && (qpc_us() - g_sig_last_scan_us) >= (double)g_sig_interval_ms * 1000.0) {
        g_sig_last_scan_us = qpc_us();            // v1.17: intervalo configuravel (padrao 16 ms)
        g_scan_t0_us = g_sig_last_scan_us;        // v1.18: marco zero da latencia deste ciclo
        uint64_t dm = datamodel();
        if (is_ptr(dm)) {
            uint64_t players = find_child(dm, "Players");
            if (!is_ptr(players)) players = find_child_by_class(dm, "Players");
            uint64_t arr = is_ptr(players) ? r64(players + OFF_INST_CHILDREN) : 0;
            if (is_ptr(arr)) {
                uint64_t st = 0, en = 0;
                mem_read(arr, &st, 8); mem_read(arr + 8, &en, 8);
                if (is_ptr(st) && is_ptr(en) && en > st) {
                    uint64_t n = (en - st) / 8; if (n > 128) n = 128;
                    for (uint64_t j = 0; j < n; j++) {
                        uint64_t c = r64(st + j * 8);
                        if (!is_ptr(c)) continue;
                        char cn[64] = {0};
                        if (!classname_of(c, cn, sizeof(cn)) || _stricmp(cn, "Player")) continue;
                        int seen = 0;
                        for (int k = 0; k < g_nseen; k++) if (g_seen[k] == c) { seen = 1; break; }
                        if (seen) continue;
                        if (g_nseen < 64) g_seen[g_nseen++] = c;
                        // v1.16: disparo CHAVEADO pela VA de Players (o proxy de sinal registra com a VA;
                        // handlers genericos do hv1.bridge.on tem va=0 e continuam recebendo tudo).
                        bridge_fire_keyed(S, "PlayerAdded", players, c, 1, g_scan_t0_us);
                        seen_child_add(players, c);                      // ChildAdded de Players tambem
                        bridge_fire_keyed(S, "ChildAdded", players, c, 1, g_scan_t0_us);
                        acts++;
                        // CharacterAdded: o Character do Player e' um filho novo deste Player
                        uint64_t carr = r64(c + OFF_INST_CHILDREN);
                        if (is_ptr(carr)) {
                            uint64_t cs = 0, ce = 0;
                            mem_read(carr, &cs, 8); mem_read(carr + 8, &ce, 8);
                            if (is_ptr(cs) && is_ptr(ce) && ce > cs) {
                                uint64_t cn2 = (ce - cs) / 8; if (cn2 > 32) cn2 = 32;
                                for (uint64_t q = 0; q < cn2; q++) {
                                    uint64_t ch = r64(cs + q * 8);
                                    if (!is_ptr(ch)) continue;
                                    char chc[64] = {0};
                                    if (!classname_of(ch, chc, sizeof(chc)) || _stricmp(chc, "Model")) continue;
                                    if (!seen_child_add(c, ch)) continue;
                                    bridge_fire_keyed(S, "CharacterAdded", c, ch, 1, g_scan_t0_us);
                                    acts++;
                                }
                            }
                        }
                    }
                }
            }
            // v1.18: PlayerRemoving por DIFF. O engine nao tem sinal de SAIDA: o Player simplesmente some
            // da lista. Mantemos o rastro (g_seen) e, a cada varredura, quem estava e nao esta' mais recebe
            // PlayerRemoving chaveado pela VA de Players.
            {
                uint64_t players2 = find_child(dm, "Players");
                if (!is_ptr(players2)) players2 = find_child_by_class(dm, "Players");
                uint64_t arr2 = is_ptr(players2) ? r64(players2 + OFF_INST_CHILDREN) : 0;
                uint64_t cur[128]; int ncur = 0;
                if (is_ptr(arr2)) {
                    uint64_t s2 = 0, e2 = 0;
                    mem_read(arr2, &s2, 8); mem_read(arr2 + 8, &e2, 8);
                    if (is_ptr(s2) && is_ptr(e2) && e2 > s2) {
                        uint64_t n2 = (e2 - s2) / 8; if (n2 > 128) n2 = 128;
                        for (uint64_t j = 0; j < n2; j++) {
                            uint64_t c = r64(s2 + j * 8);
                            if (!is_ptr(c)) continue;
                            char cn[64] = {0};
                            if (!classname_of(c, cn, sizeof(cn)) || _stricmp(cn, "Player")) continue;
                            if (ncur < 128) cur[ncur++] = c;
                        }
                    }
                }
                for (int i = 0; i < g_nseen; ) {
                    int still = 0;
                    for (int j = 0; j < ncur; j++) if (cur[j] == g_seen[i]) { still = 1; break; }
                    if (still) { i++; continue; }
                    // v1.19: a chave do Event Bus e' a VA de PLAYERS (a do jogador que saiu deixa de valer)
                    bridge_fire_keyed(S, "PlayerRemoving", players, g_seen[i], 1, g_scan_t0_us);
                    log("PLAYER_REMOVED: ref=0x%llX (diff da lista de Players)", (unsigned long long)g_seen[i]);
                    for (int k = i; k < g_nseen - 1; k++) g_seen[k] = g_seen[k + 1];
                    g_nseen--;
                    acts++;
                }
            }
            // ChildAdded em qualquer instancia VIVA com pai conhecido (varredura por slot)
            for (int i = 0; i < g_nslot; i++) {
                BrSlot* s = &g_slot[i];
                if (s->magic != BR_MAGIC || !is_ptr(s->parent_ref) || s->live) continue;
                uint64_t parr = r64(s->remote_ref + OFF_INST_CHILDREN);
                if (!is_ptr(parr)) continue;
                uint64_t ps = 0, pe = 0;
                mem_read(parr, &ps, 8); mem_read(parr + 8, &pe, 8);
                if (!is_ptr(ps) || !is_ptr(pe) || pe <= ps) continue;
                uint64_t pn = (pe - ps) / 8; if (pn > 32) pn = 32;
                for (uint64_t q = 0; q < pn; q++) {
                    uint64_t ch = r64(ps + q * 8);
                    if (!is_ptr(ch)) continue;
                    if (!seen_child_add(s->remote_ref, ch)) continue;
                    bridge_fire_keyed(S, "ChildAdded", s->remote_ref, ch, 1, g_scan_t0_us);
                    acts++;
                }
            }
        }
    }
    return acts;
}

static int l_br_pump(lua_State* S) {
    // pump([wait_ms]): sem espera, um passo. Com espera, POLL da memoria do hospedeiro ate' um evento
    // novo ou o prazo vencer — e' o que torna o Event Bus deterministico num teste sem laco de tick.
    int wait = (int)luaL_optinteger(S, 1, 0);
    if (wait < 0) wait = 0;
    int acts;
    unsigned long long t0 = GetTickCount64();
    for (;;) {
        // ORDEM: tick explicito da Ponte (da' o contador de acoes) -> task_step (scheduler task.* e
        // instance_pump) -> waves. O tick da Ponte roda 2x por iteracao (aqui e dentro do task_step,
        // via g_tick_hook2); e' idempotente: o lock so' escreve em desvio e a varredura de PlayerAdded
        // marca quem ja' foi visto.
        acts = bridge_tick_impl(S);
        task_step((double)GetTickCount64() / 1000.0);
        acts += waves_tick_step();
        if (acts > 0) break;
        if ((int)(GetTickCount64() - t0) >= wait) break;
        Sleep(20);
    }
    lua_pushinteger(S, acts);
    return 1;
}

static int l_br_on(lua_State* S) {
    api_tick();
    const char* sig = luaL_checkstring(S, 1);
    luaL_checktype(S, 2, LUA_TFUNCTION);
    if (g_nev >= BR_MAX_EV) return RBX_ERR(S, "bridge.on: limite de %d handlers", BR_MAX_EV);
    lua_pushvalue(S, 2);
    int ref = lua_ref(S, -1);
    lua_pop(S, 1);
    strncpy_s(g_ev[g_nev].sig, sizeof(g_ev[0].sig), sig, _TRUNCATE);
    g_ev[g_nev].ref = ref; g_ev[g_nev].dead = 0;
    g_ev[g_nev].va = 0; g_ev[g_nev].once = 0;
    g_nev++;
    lua_pushboolean(S, 1);
    return 1;
}

// ---------------- v1.16: Signal Dispatcher (VA como chave) ----------------
// hv1.bridge.sig_connect(nome, va, fn [, once]) -> handle {Disconnect}
// O pedido: `syn.connect(game.Players.PlayerAdded, fn)` deve registrar a funcao Lua no dispatcher da
// Ponte com a VA do objeto como chave, e o tick chama os handlers quando o sinal dispara no alvo.
static int g_sig_note[1] = {0};
static int l_br_sig_disconnect(lua_State* S);
static int sig_subscribe(lua_State* S, const char* sig, uint64_t va, int fnidx, int once) {
    if (g_nev >= BR_MAX_EV) return RBX_ERR(S, "sig_connect: limite de %d handlers", BR_MAX_EV);
    lua_pushvalue(S, fnidx);
    int ref = lua_ref(S, -1);
    lua_pop(S, 1);
    strncpy_s(g_ev[g_nev].sig, sizeof(g_ev[0].sig), sig, _TRUNCATE);
    g_ev[g_nev].ref = ref; g_ev[g_nev].dead = 0; g_ev[g_nev].va = va; g_ev[g_nev].once = once;
    int id = g_nev;
    g_nev++;
    g_sig_connects++;
    log("SIGNAL_CONNECT: signal=%s, va=0x%llX, once=%d, handlers=%d (dispatcher da Ponte)",
        sig, (unsigned long long)va, once, g_nev);
    lua_newtable(S);
    lua_pushinteger(S, id); lua_setfield(S, -2, "id");
    lua_pushinteger(S, id);                       // upvalue do Disconnect (lua_pushcclosurek exige o valor na pilha)
    lua_pushcclosurek(S, l_br_sig_disconnect, "Disconnect", 1, NULL);
    lua_setfield(S, -2, "Disconnect");
    lua_pushvalue(S, -1); lua_setfield(S, -2, "disconnect");
    return 1;
}
static int l_br_sig_connect(lua_State* S) {
    api_tick();
    const char* sig = luaL_checkstring(S, 1);
    uint64_t va = (uint64_t)luaL_optnumber(S, 2, 0);
    luaL_checktype(S, 3, LUA_TFUNCTION);
    return sig_subscribe(S, sig, va, 3, lua_toboolean(S, 4) ? 1 : 0);
}
static int l_br_sig_disconnect(lua_State* S) {
    int id = (int)lua_tointeger(S, lua_upvalueindex(1));
    if (id >= 0 && id < g_nev) { g_ev[id].dead = 1; g_sig_disconnects++; }
    lua_pushboolean(S, 1);
    return 1;
}
// metodo do proxy de sinal: `sig:Connect(fn)` / `sig:Once(fn)` — a chave (nome, VA) vem do proprio proxy
static int sig_proxy_connect(lua_State* S) {
    const char* name = NULL;
    uint64_t va = 0;
    if (lua_istable(S, 1)) {
        lua_getfield(S, 1, "__signal"); name = lua_tostring(S, -1); lua_pop(S, 1);
        lua_getfield(S, 1, "__va");     va = (uint64_t)lua_tonumber(S, -1); lua_pop(S, 1);
    }
    if (!name) return RBX_ERR(S, "Connect: proxy de sinal invalido");
    if (lua_type(S, 2) != LUA_TFUNCTION) return RBX_ERR(S, "Connect espera funcao");
    return sig_subscribe(S, name, va, 2, 0);
}
static int sig_proxy_wait(lua_State* S) {
    (void)S;
    return RBX_ERR(S, "RBXScriptSignal:Wait nao implementado (a Ponte nao bloqueia o tick; use Connect)");
}
// devolve um PROXY DE SINAL para as chaves conhecidas (Players.PlayerAdded, Player.CharacterAdded, ...)
static int push_signal_proxy(lua_State* S, const char* name, uint64_t va) {
    lua_newtable(S);
    lua_pushstring(S, name); lua_setfield(S, -2, "__signal");
    lua_pushnumber(S, (double)va); lua_setfield(S, -2, "__va");
    lua_pushstring(S, "RBXScriptSignal"); lua_setfield(S, -2, "__type");
    lua_pushcclosurek(S, sig_proxy_connect, "Connect", 0, NULL);
    lua_setfield(S, -2, "Connect");
    lua_pushcclosurek(S, sig_proxy_connect, "Once", 0, NULL);
    lua_setfield(S, -2, "Once");
    lua_pushcclosurek(S, sig_proxy_wait, "Wait", 0, NULL);
    lua_setfield(S, -2, "Wait");
    return 1;
}
// nome canonico do sinal para (classe, chave) — so' o que o tick SABE detectar no alvo
static const char* signal_name_for(const char* cls, const char* k) {
    if (!_stricmp(cls, "Players") && !_stricmp(k, "PlayerAdded"))     return "PlayerAdded";
    if (!_stricmp(cls, "Players") && !_stricmp(k, "PlayerRemoving"))  return "PlayerRemoving";
    if (!_stricmp(cls, "Player")  && !_stricmp(k, "CharacterAdded"))  return "CharacterAdded";
    if (!_stricmp(k, "ChildAdded"))      return "ChildAdded";
    if (!_stricmp(k, "ChildRemoved"))    return "ChildRemoved";
    if (!_stricmp(k, "AncestryChanged")) return "AncestryChanged";
    return NULL;
}

// ponte para o metamodelo do mod_instance: `game.Players.PlayerAdded` tambem devolve o proxy de sinal
extern "C" int rbx_bridge_signal_proxy(lua_State* S, unsigned long long va, const char* cls, const char* key) {
    const char* sn = signal_name_for(cls, key);
    if (!sn) return 0;
    push_signal_proxy(S, sn, (uint64_t)va);
    return 1;
}

// hv1.signal.set_interval(ms) -> ms anterior (v1.17). 0/negativo volta ao padrao 16 ms.
static int l_br_set_interval(lua_State* S) {
    int ms = (int)luaL_optinteger(S, 1, 16);
    int old = g_sig_interval_ms;
    g_sig_interval_ms = (ms <= 0) ? 16 : (ms > 1000 ? 1000 : ms);
    log("SIGNAL_INTERVAL: varredura do Event Bus de %d ms -> %d ms", old, g_sig_interval_ms);
    lua_pushinteger(S, old);
    return 1;
}
static int l_br_sig_stats(lua_State* S) {
    lua_newtable(S);
    lua_pushstring(S, "interval_ms"); lua_pushinteger(S, g_sig_interval_ms); lua_settable(S, -3);
    lua_pushstring(S, "dedup_skipped"); lua_pushinteger(S, g_sig_dedup); lua_settable(S, -3);
    lua_pushstring(S, "connects"); lua_pushinteger(S, g_sig_connects); lua_settable(S, -3);
    lua_pushstring(S, "disconnects"); lua_pushinteger(S, g_sig_disconnects); lua_settable(S, -3);
    // v1.18: latencia medida (do inicio da varredura ate' a chamada do handler)
    lua_pushstring(S, "latency_samples"); lua_pushinteger(S, g_lat_n); lua_settable(S, -3);
    lua_pushstring(S, "latency_max_ms"); lua_pushnumber(S, g_lat_max_ms); lua_settable(S, -3);
    lua_pushstring(S, "latency_avg_ms"); lua_pushnumber(S, g_lat_n ? g_lat_sum_ms / g_lat_n : 0.0); lua_settable(S, -3);
    return 1;
}

static int l_br_fire(lua_State* S) {               // (signal [, instancia|proxy])
    const char* sig = luaL_checkstring(S, 1);
    uint64_t arg = 0; int has = 0;
    if (lua_gettop(S) >= 2 && !lua_isnil(S, 2)) {
        if (is_meta(S, 2, "RBX.Instance")) { arg = instance_va(S, 2); has = 1; }
        else if (is_meta(S, 2, "RBX.BridgeInst")) { BrSlot* s = slotof(toprox(S, 2)->idx); if (s) { arg = s->remote_ref; has = 1; } }
    }
    lua_pushinteger(S, bridge_fire(S, sig, arg, has));
    return 1;
}

// ---------------- v1.13: rebind (resync) ----------------
// O cache de servicos e o alvo do lock guardam ENDERECOS capturados. Se o PlayerGui/Character mudar
// (respawn), o endereco antigo deixa de valer: `rebind()` limpa esses caches e o proximo uso re-resolve
// pela arvore do DataModel. Nao ha' hook automatico por frame — e' explicito e medido.
static int l_br_rebind(lua_State* S) {
    api_tick();
    int had_svc = g_nsvc;
    g_nsvc = 0;
    uint64_t old_ref = g_tgt.live_ref;
    g_tgt.live_ref = 0;
    // v1.14: os slots de UI SAO PRESERVADOS pelo rebind — o objeto do hv-1 nao morre quando o PlayerGui
    // muda de endereco; o que muda e' o parent_ref deles. Se o PlayerGui existir agora, os slots que
    // estavam no heap do host sao ADOTADOS por ele (adoption).
    uint64_t pg = bridge_playergui();
    int kept = 0, adopted = 0;
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC || !s->is_ui) continue;
        kept++;
        if (pg && s->parent_ref != pg) {
            br_wr((uint64_t)(uintptr_t)&s->parent_ref, 0, &pg, 8);
            br_parent_dirty(pg);
            adopted++;
            g_adopted++;
        }
    }
    log("BRIDGE_REBIND: service_cache=%d limpo, lock_target=0x%llX liberado, ui_slots_preservados=%d adotados=%d (playergui=0x%llX)",
        had_svc, (unsigned long long)old_ref, kept, adopted, (unsigned long long)pg);
    lua_pushinteger(S, had_svc);
    return 1;
}

// ---------------- stats ----------------
static int l_br_stats(lua_State* S) {
    api_tick();
    lua_newtable(S);
    lua_pushstring(S, "live");          lua_pushboolean(S, bridge_live());  lua_settable(S, -3);
    lua_pushstring(S, "created");       lua_pushinteger(S, g_created);      lua_settable(S, -3);
    lua_pushstring(S, "slots");         lua_pushinteger(S, g_nslot);        lua_settable(S, -3);
    lua_pushstring(S, "slots_used");    lua_pushinteger(S, g_slot_used);    lua_settable(S, -3);
    lua_pushstring(S, "high_water");    lua_pushinteger(S, g_high_water);   lua_settable(S, -3);
    lua_pushstring(S, "recycled");      lua_pushinteger(S, g_recycled);     lua_settable(S, -3);
    lua_pushstring(S, "proxies");       lua_pushinteger(S, g_proxies);      lua_settable(S, -3);
    lua_pushstring(S, "proxy_gc");      lua_pushinteger(S, g_proxy_gc);     lua_settable(S, -3);
    lua_pushstring(S, "dedup_hits");     lua_pushinteger(S, g_dedup_hits);   lua_settable(S, -3);
    lua_pushstring(S, "dedup_merged");   lua_pushinteger(S, g_dedup_merged); lua_settable(S, -3);
    lua_pushstring(S, "reaped_total");   lua_pushinteger(S, g_reaped);       lua_settable(S, -3);
    lua_pushstring(S, "adopted_total");  lua_pushinteger(S, g_adopted);      lua_settable(S, -3);
    lua_pushstring(S, "syn_protected");  lua_pushinteger(S, g_syn_protected); lua_settable(S, -3);
    lua_pushstring(S, "syn_protected_index"); lua_pushinteger(S, g_syn_index); lua_settable(S, -3);
    lua_pushstring(S, "syn_refused");    lua_pushinteger(S, g_syn_refused);  lua_settable(S, -3);
    lua_pushstring(S, "sig_connects");   lua_pushinteger(S, g_sig_connects);    lua_settable(S, -3);
    lua_pushstring(S, "sig_disconnects"); lua_pushinteger(S, g_sig_disconnects); lua_settable(S, -3);
    lua_pushstring(S, "activity_rate"); lua_pushnumber(S, bridge_activity_rate()); lua_settable(S, -3);
    lua_pushstring(S, "services");      lua_pushinteger(S, g_services);     lua_settable(S, -3);
    lua_pushstring(S, "cache_hits");    lua_pushinteger(S, g_cache_hits);   lua_settable(S, -3);
    lua_pushstring(S, "cframe_writes"); lua_pushinteger(S, g_cfwrites);     lua_settable(S, -3);
    lua_pushstring(S, "readback_fail"); lua_pushinteger(S, g_rbfail);       lua_settable(S, -3);
    lua_pushstring(S, "events");        lua_pushinteger(S, g_events);       lua_settable(S, -3);
    lua_pushstring(S, "handlers");      lua_pushinteger(S, g_nev);          lua_settable(S, -3);
    lua_pushstring(S, "factory");       lua_pushboolean(S, g_factory);      lua_settable(S, -3);
    return 1;
}

// ---------------- BridgeInst: metamodelo ----------------
#include "rbx_bridge_events.inc"   // v1.58: eventos host-side

// ---------------- v1.59: retrato para o RENDERER + render de teste ----------------
int bridge_ui_snapshot(BridgeUiSlot* out, int max) {
    if (!out || max <= 0) return -1;
    int n = 0;
    for (int i = 0; i < g_nslot && n < max; i++) {
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC || !s->is_ui) continue;
        BridgeUiSlot& d = out[n++];
        memset(&d, 0, sizeof(d));
        d.ref = s->remote_ref ? s->remote_ref : (0x8000000000000000ULL | (uint64_t)(i + 1));
        d.parent = s->parent_ref;
        strncpy_s(d.cls, sizeof(d.cls), s->cls, _TRUNCATE);
        strncpy_s(d.name, sizeof(d.name), s->name, _TRUNCATE);
        strncpy_s(d.text, sizeof(d.text), s->text, _TRUNCATE);
        d.x = s->posx; d.y = s->posy; d.w = s->sizex; d.h = s->sizey;
        d.scale_x = s->scale_x; d.scale_y = s->scale_y;
        d.textsize = s->textsize;
        d.visible = s->visible;
        d.bgcol = s->bgcol; d.txtcol = s->txtcol; d.stroke_col = s->stroke_col;
    }
    return n;
}
// v1.59: o renderer (GDI) so' e' linkado no host e na UI — o DLL nativo NAO importa GDI.
// Quem linka registra a funcao; sem registro a tool falha NOMEADA.
static int (*g_slot_render_fn)(void*, int, int, void*) = 0;
void bridge_set_slot_render(int (*fn)(void*, int, int, void*)) { g_slot_render_fn = fn; }

// hv1.bridge.slots_render(w, h) -> {nodes, classes, skipped, us, w, h}: desenha num DC de memoria.
static int l_br_slots_render(lua_State* S) {
    int w = (int)luaL_optinteger(S, 1, 1280), h = (int)luaL_optinteger(S, 2, 720);
    HDC screen = GetDC(NULL);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    struct { int nodes, classes, skipped; double us; int w, h; } st = {0,0,0,0.0,0,0};
    if (!g_slot_render_fn) { DeleteDC(mem); ReleaseDC(NULL, screen);
        return (luaL_error(S, "RENDERER_NAO_LIGADO: este binario nao tem o renderer host-side"), 0); }
    int n = g_slot_render_fn(mem, w, h, &st);
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(NULL, screen);
    lua_newtable(S);
    lua_pushinteger(S, n);              lua_setfield(S, -2, "nodes");
    lua_pushinteger(S, st.classes);     lua_setfield(S, -2, "classes");
    lua_pushinteger(S, st.skipped);     lua_setfield(S, -2, "skipped");
    lua_pushnumber(S, st.us);           lua_setfield(S, -2, "us");
    lua_pushinteger(S, st.w);           lua_setfield(S, -2, "w");
    lua_pushinteger(S, st.h);           lua_setfield(S, -2, "h");
    return 1;
}

static int br_index(lua_State* S) {
    api_tick();
    BrProxy* p = toprox(S, 1);
    BrSlot*  s = slotof(p->idx);
    const char* k = luaL_checkstring(S, 2);
    if (!s) { lua_pushnil(S); return 1; }
    // v1.58: EVENTO antes de qualquer leitura de propriedade. Medido: em objeto LIVE (servico do
    // cliente) o caminho de leitura devolve nil e nao cai no fallback (LogService.MessageOut=nil).
    if (bridge_event_signal(S, br_key_of(S, 1), k)) return 1;   // v1.58: InputBegan/MouseButton1Click/... 
    if (!strcmp(k, "ClassName")) { lua_pushstring(S, s->cls);  return 1; }
    if (!strcmp(k, "Name"))      { lua_pushstring(S, s->name); return 1; }
    if (!strcmp(k, "Enabled"))   { uint32_t v = 0; br_rd((uint64_t)(uintptr_t)&s->enabled, 0, &v, 4); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "Visible"))   { uint32_t v = 0; br_rd((uint64_t)(uintptr_t)&s->visible, 0, &v, 4); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "Text"))      { char t[BR_TEXT] = {0}; br_rd((uint64_t)(uintptr_t)s->text, 0, t, BR_TEXT); lua_pushstring(S, t); return 1; }
    if (!strcmp(k, "Size")) {
        float xy[2] = {0, 0};
        br_rd((uint64_t)(uintptr_t)&s->sizex, 0, xy, 8);
        return push_vector3(S, xy[0], xy[1], 0);
    }
    if (!strcmp(k, "CFrame") || !strcmp(k, "Position")) {
        float cf[BR_CF_FLOATS] = {0};
        if (!cframe_get(s->remote_ref, (int)s->live, cf)) { lua_pushnil(S); return 1; }
        if (!strcmp(k, "Position")) return push_vector3(S, cf[9], cf[10], cf[11]);
        return push_cframe(S, cf);
    }
    if (!strcmp(k, "Parent")) {
        for (int i = 0; i < g_nslot; i++)
            if (g_slot[i].magic == BR_MAGIC && g_slot[i].remote_ref == s->parent_ref) return br_push(S, i + 1);
        lua_pushnil(S);
        return 1;
    }
    if (!strcmp(k, "LocalPlayer") && !_stricmp(s->cls, "Players")) {   // mesma semantica do mod_instance
        for (int i = 0; i < g_nslot; i++) {
            BrSlot* c = &g_slot[i];
            if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
            if (!_stricmp(c->cls, "Player")) return br_push(S, i + 1);
        }
        lua_pushnil(S);
        return 1;
    }
    if (!strcmp(k, "Character") && !_stricmp(s->cls, "Player")) {
        for (int i = 0; i < g_nslot; i++) {
            BrSlot* c = &g_slot[i];
            if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
            if (!_stricmp(c->cls, "Model")) return br_push(S, i + 1);
        }
        lua_pushnil(S);
        return 1;
    }
    if (!strcmp(k, "FindFirstChild")) { lua_pushcfunction(S, br_findfirstchild); return 1; }
    // v1.16: chaves que SAO sinais -> proxy RBXScriptSignal com Connect/Once/Wait (o Connect registra no
    // dispatcher da Ponte com a VA como chave)
    {
        const char* sn = signal_name_for(s->cls, k);
        if (sn) {
            log("SIGNAL_PROXY: class=%s key=%s -> %s va=0x%llX", s->cls, k, sn, (unsigned long long)s->remote_ref);
            return push_signal_proxy(S, sn, s->remote_ref);
        }
    }
    if (!strcmp(k, "GetChildren"))    { lua_pushcfunction(S, br_getchildren); return 1; }
    if (!strcmp(k, "IsA"))            { lua_pushcfunction(S, br_isa); return 1; }
    if (!strcmp(k, "Destroy"))        { lua_pushcfunction(S, br_destroy); return 1; }
    if (!strcmp(k, "GetFullName"))    { lua_pushcfunction(S, br_getfullname); return 1; }
    if (!strcmp(k, "WaitForChild"))          { lua_pushcfunction(S, br_waitforchild);        return 1; }
    if (!strcmp(k, "FindFirstChildOfClass")) { lua_pushcfunction(S, br_findchildofclass);    return 1; }
    if (!strcmp(k, "GetDescendants"))        { lua_pushcfunction(S, br_getdescendants);      return 1; }
    if (!strcmp(k, "GetPropertyChangedSignal")) { lua_pushcfunction(S, br_getpropchanged); return 1; }   // v1.58
    lua_pushnil(S);
    return 1;
}

static int br_newindex(lua_State* S) {
    api_tick();
    BrProxy* p = toprox(S, 1);
    BrSlot*  s = slotof(p->idx);
    const char* k = luaL_checkstring(S, 2);
    if (!s) return 0;
    // v1.15: syn.protect_index -> chave protegida; escrita de OUTRO lua_State e' recusada e o fato vai
    // ao log. (Do proprio dono que protegeu a escrita passa: a protecao e' entre scripts, nao uma
    // trava para quem a instalou.)
    for (int i = 0; i < s->nprot; i++) {
        if (!strcmp(s->prot_keys[i], k) && owner_of(S) != s->prot_owner) {
            g_syn_refused++;
            log("SYN_PROTECTED_INDEX: write refused class=%s key=%s owner=0x%X (protegida por 0x%X)",
                s->cls, k, owner_of(S), s->prot_owner);
            return 0;
        }
    }
    if (!strcmp(k, "Enabled")) { uint32_t v = lua_toboolean(S, 3) ? 1u : 0u; br_wr((uint64_t)(uintptr_t)&s->enabled, 0, &v, 4); return 0; }
    if (!strcmp(k, "Visible")) { uint32_t v = lua_toboolean(S, 3) ? 1u : 0u; br_wr((uint64_t)(uintptr_t)&s->visible, 0, &v, 4); return 0; }
    if (!strcmp(k, "Name"))    { const char* n = luaL_checkstring(S, 3); br_wr((uint64_t)(uintptr_t)s->name,  0, n, (uint32_t)strlen(n) + 1);
        // v1.14: escrita de Name num slot de UI -> a ASSINATURA mudou; se ja' existe um irmao vivo com
        // (dono, classe, nome), os dois viram UM (o pedido chama isso de idempotencia de UI).
        if (s->is_ui) {
            BrSlot* twin = find_ui_twin(s->owner, s->cls, s->name, 0);
            if (twin && twin != s) {
                // v1.14: o pedido define a assinatura como (classe, nome, Parent). Aqui o NOME acabou de
                // mudar: se ja' existe um irmao vivo com o mesmo (dono, classe, nome), e' o MESMO objeto
                // de UI — o proxy deste passa a apontar para o slot antigo e este slot e' liberado.
                p->idx = (int)(twin - g_slot) + 1;
                s->magic = 0;
                if (g_slot_used > 0) g_slot_used--;
                g_dedup_merged++;
                log("UI_DEDUP: merged class=%s name=%s -> 0x%llX (proxy re-apontado, sem objeto novo)",
                    s->cls, twin->name, (unsigned long long)twin->remote_ref);
            }
        }
        return 0;
    }
    if (!strcmp(k, "Parent")) {                                    // re-parenteia no heap do host
        uint64_t old_pref = s->parent_ref;
        uint64_t pref = parent_ref_of(S, 3);
        br_wr((uint64_t)(uintptr_t)&s->parent_ref, 0, &pref, 8);
        br_parent_dirty(old_pref);                                 // cache do pai ANTIGO e do NOVO
        br_parent_dirty(pref);
        log("INSTANCE_REPARENTED: class=%s, remote_ref=0x%llX, parent_ref=0x%llX",
            s->cls, (unsigned long long)s->remote_ref, (unsigned long long)pref);
        // v1.15: o veredito do attach de UI (pedido: UI_ATTACH / UI_ATTACH_FAIL: player_gui_nil). O que
        // se mede aqui e' o Parent que o script pediu CONTRA o PlayerGui que a Ponte acha no alvo.
        if (s->is_ui) {
            uint64_t pg = bridge_playergui();
            if (!pref) log("UI_ATTACH_FAIL: parent_nil class=%s name=%s", s->cls, s->name);
            else if (!is_ptr(pg)) log("UI_ATTACH_FAIL: player_gui_nil class=%s name=%s (parent_va=0x%llX NAO e' o PlayerGui)",
                                      s->cls, s->name, (unsigned long long)pref);
            else if (pref == pg) log("UI_ATTACH: success class=%s name=%s player_gui_va=0x%llX",
                                     s->cls, s->name, (unsigned long long)pg);
            else log("UI_ATTACH: success class=%s name=%s parent_va=0x%llX (PlayerGui corrente=0x%llX)",
                     s->cls, s->name, (unsigned long long)pref, (unsigned long long)pg);
        }
        // v1.14: ao GANHAR pai, um slot de UI com a mesma assinatura de um irmao vivo e' o MESMO objeto
        // (idempotencia): o proxy passa a apontar para o slot antigo e este e' liberado.
        if (s->is_ui && pref) {
            BrSlot* twin = find_ui_twin(s->owner, s->cls, s->name, 0);
            if (twin && twin != s && twin->parent_ref) {
                p->idx = (int)(twin - g_slot) + 1;
                s->magic = 0;
                if (g_slot_used > 0) g_slot_used--;
                g_dedup_merged++;
                log("UI_DEDUP: merged class=%s name=%s -> 0x%llX (proxy re-apontado ao slot com pai)",
                    s->cls, twin->name, (unsigned long long)twin->remote_ref);
            }
        }
        return 0;
    }
    if (!strcmp(k, "Text"))    { const char* t = luaL_checkstring(S, 3); br_wr((uint64_t)(uintptr_t)s->text,  0, t, (uint32_t)strlen(t) + 1); return 0; }
    if (!strcmp(k, "Size")) {
        float x = 0, y = 0;
        if (is_meta(S, 3, "RBX.Vector3")) {
            lua_getfield(S, 3, "X"); x = (float)lua_tonumber(S, -1); lua_pop(S, 1);
            lua_getfield(S, 3, "Y"); y = (float)lua_tonumber(S, -1); lua_pop(S, 1);
        }
        float xy[2] = {x, y};
        br_wr((uint64_t)(uintptr_t)&s->sizex, 0, xy, 8);
        return 0;
    }
    if (!strcmp(k, "CFrame") || !strcmp(k, "Position")) {
        float cf[BR_CF_FLOATS];
        cf_ident(cf);
        if (is_meta(S, 3, "RBX.CFrame") || is_meta(S, 3, "RBX.Vector3")) {
            // v1.15: PEDE OS 12 FLOATS ao shim do mod_instance (dono do tipo CFrame). Antes desta versao
            // a Ponte lia so' X/Y/Z e a rotacao ia em identidade — medido: `hrp.CFrame = cf` perdia a
            // rotacao mesmo com o caminho de escrita do C++ pronto para carregar 9 floats.
            if (!rbx_cf_from_ud(S, 3, cf)) {
                cf_ident(cf);
                lua_getfield(S, 3, "X"); cf[9]  = (float)lua_tonumber(S, -1); lua_pop(S, 1);
                lua_getfield(S, 3, "Y"); cf[10] = (float)lua_tonumber(S, -1); lua_pop(S, 1);
                lua_getfield(S, 3, "Z"); cf[11] = (float)lua_tonumber(S, -1); lua_pop(S, 1);
            }
        }
        int ok = cframe_write(s->remote_ref, (int)s->live, cf);
        g_cfwrites++;
        log_cframe(s->remote_ref, (int)s->live, cf, ok);
        return 0;
    }
    return 0;
}

static int br_tostring(lua_State* S) {
    BrProxy* p = toprox(S, 1);
    BrSlot*  s = slotof(p->idx);
    if (!s) { lua_pushstring(S, "BridgeInstance(invalid)"); return 1; }
    lua_pushfstring(S, "%s (%s, 0x%llX, heap=%s)", s->name, s->cls,
                    (unsigned long long)s->remote_ref, s->live ? "client" : "host");
    return 1;
}

static int br_findfirstchild(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    const char* want = luaL_checkstring(S, 2);
    if (!s) { lua_pushnil(S); return 1; }
    if (s->cache_dirty) br_cache_rebuild(s);            // lazy load
    for (int i = 0; i < s->ncache; i++) {
        BrSlot* c = slotof(s->cache[i]);
        if (!c) continue;                               // entrada morta: ignorada (reconcile limpa)
        if (!_stricmp(c->name, want) || !_stricmp(c->cls, want)) return br_push(S, s->cache[i]);
    }
    if (s->cache_overflow) {                            // acima do teto: varredura direta (correteza)
        for (int i = 0; i < g_nslot; i++) {
            BrSlot* c = &g_slot[i];
            if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
            if (!_stricmp(c->name, want) || !_stricmp(c->cls, want)) return br_push(S, i + 1);
        }
    }
    lua_pushnil(S);
    return 1;
}
static int br_getchildren(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    lua_newtable(S);
    int n = 1;
    if (!s) return 1;
    if (s->cache_dirty) br_cache_rebuild(s);            // lazy load (materializa o cache do pai)
    for (int i = 0; i < s->ncache; i++) {
        if (!slotof(s->cache[i])) continue;
        lua_pushinteger(S, n++); br_push(S, s->cache[i]); lua_settable(S, -3);
    }
    if (s->cache_overflow) {
        for (int i = 0; i < g_nslot; i++) {
            BrSlot* c = &g_slot[i];
            if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
            lua_pushinteger(S, n++); br_push(S, i + 1); lua_settable(S, -3);
        }
    }
    return 1;
}
static int br_isa(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    const char* want = luaL_checkstring(S, 2);
    lua_pushboolean(S, s && (!_stricmp(s->cls, want) || !_stricmp(want, "Instance") || !_stricmp(want, "Instance")));
    return 1;
}
static int br_destroy(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    if (s) {
        // v1.15: syn.protect_gui marcou este slot -> a bridge RECUSA e loga (pedido: "SYN_PROTECTED: gui
        // preserved"). Nao ha' metatable para impedir o script de chamar Destroy; o que existe e' a
        // recusa do lado da Ponte, com o fato registrado.
        if (s->protected_gui) {
            g_syn_refused++;
            log("SYN_PROTECTED: gui preserved class=%s remote_ref=0x%llX (Destroy recusado)",
                s->cls, (unsigned long long)s->remote_ref);
            lua_pushboolean(S, 0);
            return 1;
        }
        uint64_t pref = s->parent_ref;
        log("INSTANCE_DESTROYED: class=%s, remote_ref=0x%llX", s->cls, (unsigned long long)s->remote_ref);
        s->magic = 0;                 // libera o slot (volta para a lista livre)
        if (g_slot_used > 0) g_slot_used--;
        // NAO marca o pai como sujo de proposito: a entrada fica no cache (stale) e o Reconciler a
        // remove contando `removed` — e' exatamente o vazamento que o v2.0 fecha. A leitura nunca usa
        // a entrada morta (slotof() devolve NULL), entao a correteza nao depende do reconcile.
    }
    lua_pushboolean(S, 1);
    return 1;
}

// ---------------- v1.15: polyfill syn.* ----------------
// O PlayerGui corrente no alvo (0 quando nao ha': menu/loading/canal nulo). Usado pelo syn.addgui para
// garantir o Parent e pelo rebind (adoption) — mesma logica, um lugar so'.
static uint64_t bridge_playergui() {
    uint64_t dm = datamodel();
    if (!is_ptr(dm)) return 0;
    uint64_t players = find_child(dm, "Players");
    if (!is_ptr(players)) players = find_child_by_class(dm, "Players");
    if (!is_ptr(players)) return 0;
    uint64_t lp = r64(players + OFF_PLAYERS_LOCAL);
    if (!is_ptr(lp)) return 0;
    return find_child(lp, "PlayerGui");
}

// hv1.bridge.protect(gui) -> true|false  (marca protected=1: Destroy e reap recusam)
static int l_br_protect(lua_State* S) {
    api_tick();
    BrProxy* p = toprox(S, 1);
    BrSlot* s = p ? slotof(p->idx) : NULL;
    if (!s) { lua_pushboolean(S, 0); return 1; }
    s->protected_gui = 1;
    g_syn_protected++;
    log("SYN_PROTECTED: gui protected class=%s name=%s remote_ref=0x%llX (Destroy/reap recusam)",
        s->cls, s->name, (unsigned long long)s->remote_ref);
    lua_pushboolean(S, 1);
    return 1;
}

// hv1.bridge.protect_index(obj, key) -> true|false  (escrita de OUTRO lua_State e' recusada)
static int l_br_protect_index(lua_State* S) {
    api_tick();
    BrProxy* p = toprox(S, 1);
    BrSlot* s = p ? slotof(p->idx) : NULL;
    const char* k = luaL_checkstring(S, 2);
    if (!s || !k || !k[0]) { lua_pushboolean(S, 0); return 1; }
    for (int i = 0; i < s->nprot; i++) if (!strcmp(s->prot_keys[i], k)) { lua_pushboolean(S, 1); return 1; }
    if (s->nprot >= 4) { lua_pushboolean(S, 0); return 1; }
    strncpy_s(s->prot_keys[s->nprot], sizeof(s->prot_keys[0]), k, _TRUNCATE);
    s->nprot++;
    s->prot_owner = owner_of(S);
    g_syn_index++;
    log("SYN_PROTECTED_INDEX: class=%s key=%s owner=0x%X nprot=%d (escrita de outro estado e' recusada)",
        s->cls, k, s->prot_owner, (int)s->nprot);
    lua_pushboolean(S, 1);
    return 1;
}

// hv1.bridge.playergui() -> VA do PlayerGui no alvo, 0 quando nao existe (menu/canal nulo)
static int l_br_playergui(lua_State* S) {
    uint64_t pg = bridge_playergui();
    lua_pushnumber(S, (double)pg);
    return 1;
}

// hv1.bridge.adopt(gui) -> true|false  (garante o Parent no PlayerGui corrente; adoption do v1.14)
static int l_br_adopt(lua_State* S) {
    api_tick();
    BrProxy* p = toprox(S, 1);
    BrSlot* s = p ? slotof(p->idx) : NULL;
    if (!s) { lua_pushboolean(S, 0); return 1; }
    uint64_t pg = bridge_playergui();
    if (!is_ptr(pg)) {
        log("SYN_ADDGUI: class=%s name=%s sem PlayerGui no alvo (slot fica no heap do host)",
            s->cls, s->name);
        lua_pushboolean(S, 1);
        return 1;
    }
    uint64_t old = s->parent_ref;
    br_wr((uint64_t)(uintptr_t)&s->parent_ref, 0, &pg, 8);
    br_parent_dirty(old);
    br_parent_dirty(pg);
    g_adopted++;
    log("SYN_ADDGUI: class=%s name=%s parent_ref=0x%llX (PlayerGui)", s->cls, s->name, (unsigned long long)pg);
    log("UI_ATTACH: success class=%s name=%s player_gui_va=0x%llX (via syn.addgui)", s->cls, s->name, (unsigned long long)pg);
    lua_pushboolean(S, 1);
    return 1;
}
static int br_getfullname(lua_State* S) {
    int idx = toprox(S, 1)->idx;
    char out[256] = {0};
    for (int guard = 0; guard < 16 && idx > 0; guard++) {
        BrSlot* s = slotof(idx);
        if (!s) break;
        char tmp[256];
        _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s%s%s", s->name, out[0] ? "." : "", out);
        strncpy_s(out, sizeof(out), tmp, _TRUNCATE);
        uint64_t pref = s->parent_ref;
        idx = 0;
        for (int i = 0; i < g_nslot; i++) if (g_slot[i].magic == BR_MAGIC && g_slot[i].remote_ref == pref) { idx = i + 1; break; }
    }
    lua_pushstring(S, out);
    return 1;
}

// ---------------- Adaptive Pumping (v2.0) ----------------
// Latencia do pump = intervalo ENTRE iteracoes consecutivas, medido com QPC. O alvo vem da atividade:
// > 10 chamadas de API/s = ativo -> 1 ms; caso contrario -> 20 ms (economia).
//
// O Sleep(1) do Windows NAO dorme 1 ms: o timer padrao tem passo de ~15,6 ms. Por isso o modo ativo
// pede timeBeginPeriod(1) enquanto roda — sem isso o numero medido seria ~15 ms e o requisito de
// < 5 ms nao teria como ser cumprido. timeBeginPeriod/timeEndPeriod vem do winmm (linkado no build).
extern "C" __declspec(dllimport) unsigned int __stdcall timeBeginPeriod(unsigned int);
extern "C" __declspec(dllimport) unsigned int __stdcall timeEndPeriod(unsigned int);

// PROCESS_MEMORY_COUNTERS (evita depender de psapi.h; K32GetProcessMemoryInfo vive no kernel32)
struct PmCounters {
    unsigned long cb; unsigned long PageFaultCount;
    size_t PeakWorkingSetSize, WorkingSetSize;
    size_t QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage;
    size_t QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage;
    size_t PagefileUsage, PeakPagefileUsage;
};
extern "C" __declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void* h, PmCounters* p, unsigned long cb);

// ---------------- GC hook / forcar coleta (v2.0) ----------------
// `collectgarbage` NAO existe neste Luau (nem no host): a unica forma de pedir uma coleta e' `lua_gc`.
// A API e' deliberada e nomeada: sem ela o dtor de userdata (o gancho de GC) so' roda quando o
// coletor decidir, e nao haveria como MEDIR a remocao da referencia fraca num teste.
// gc_collect([wave]) -> coleta no estado do host ou no estado de um wave nomeado.
static int l_br_gc_collect(lua_State* S) {
    api_tick();
    lua_State* T = S;
    const char* wname = luaL_optstring(S, 1, NULL);
    if (wname) {
        lua_State* w = waves_state_of(wname);
        if (w) T = w;
    }
    int before = g_proxy_gc;
    lua_gc(T, LUA_GCCOLLECT, 0);
    int collected = g_proxy_gc - before;
    log("GC_COLLECT: target=%s, proxies_collected=%d, proxies_alive=%d",
        wname && T != S ? wname : "host", collected, g_proxies);
    lua_pushinteger(S, collected);
    return 1;
}

static double g_last_act_ms = 0.0, g_last_idle_ms = 0.0;

static int l_br_pump_adaptive(lua_State* S) {
    api_tick();
    int max_ms = (int)luaL_optinteger(S, 1, 1000);
    if (max_ms < 0) max_ms = 0;
    if (max_ms > 60000) max_ms = 60000;

    timeBeginPeriod(1);
    double t0 = qpc_us(), prev = 0.0;
    int ticks = 0, n_act = 0, n_idle = 0, transitions = 0;
    double sum_act = 0.0, sum_idle = 0.0;
    int last_active = -1;
    for (;;) {
        double now = qpc_us();
        double period = (prev > 0.0) ? (now - prev) / 1000.0 : 0.0;
        prev = now;
        double rate = bridge_activity_rate();
        int active = (rate > 10.0) ? 1 : 0;
        if (last_active >= 0 && active != last_active) transitions++;
        last_active = active;
        bridge_tick_impl(S);                       // tick explicito da Ponte (lock + event bus)
        task_step(now / 1000.0);                   // scheduler (task.*) + instance_pump
        waves_tick_step();                         // v2.0: os waves andam DENTRO do pump
        if (ticks > 0) {
            if (active) { sum_act  += period; n_act++;  }
            else        { sum_idle += period; n_idle++; }
        }
        ticks++;
        if ((now - t0) / 1000.0 >= (double)max_ms) break;
        double target = active ? 1.0 : 20.0;
        double work = (qpc_us() - now) / 1000.0;   // custo do proprio tick
        double wait = target - work;
        if (wait > 0.05) Sleep((DWORD)(wait + 0.5));
    }
    timeEndPeriod(1);

    double avg_act  = n_act  ? sum_act  / n_act  : 0.0;
    double avg_idle = n_idle ? sum_idle / n_idle : 0.0;
    g_last_act_ms = avg_act; g_last_idle_ms = avg_idle;
    log("PUMP_ADAPTIVE: latency=%.1fms (active) -> %.1fms (inactive) | ticks=%d active=%d idle=%d transitions=%d rate=%.1f/s target=1ms/20ms",
        avg_act, avg_idle, ticks, n_act, n_idle, transitions, bridge_activity_rate());

    lua_newtable(S);
    lua_pushstring(S, "active_ms");    lua_pushnumber(S, avg_act);    lua_settable(S, -3);
    lua_pushstring(S, "idle_ms");      lua_pushnumber(S, avg_idle);   lua_settable(S, -3);
    lua_pushstring(S, "ticks");        lua_pushinteger(S, ticks);     lua_settable(S, -3);
    lua_pushstring(S, "duration_ms");  lua_pushnumber(S, (qpc_us() - t0) / 1000.0); lua_settable(S, -3);
    lua_pushstring(S, "active_ticks"); lua_pushinteger(S, n_act);     lua_settable(S, -3);
    lua_pushstring(S, "idle_ticks");   lua_pushinteger(S, n_idle);    lua_settable(S, -3);
    lua_pushstring(S, "transitions");  lua_pushinteger(S, transitions); lua_settable(S, -3);
    lua_pushstring(S, "rate");         lua_pushnumber(S, bridge_activity_rate()); lua_settable(S, -3);
    return 1;
}

// ---------------- Parent Cache Reconciler (v2.0) ----------------
static int l_br_reconcile(lua_State* S) {
    api_tick();
    int removed = 0, rebuilt = 0, entries = 0, leak = 0, gc_refs = 0;
    for (int i = 0; i < g_nslot; i++) {                // 1) lazy load dos pais sujos
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC) continue;
        if (s->cache_dirty) { br_cache_rebuild(s); rebuilt++; }
    }
    for (int i = 0; i < g_nslot; i++) {                // 2) poda entradas cujo alvo caiu
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC) continue;
        int w = 0;
        for (int j = 0; j < s->ncache; j++) {
            BrSlot* t = slotof(s->cache[j]);
            if (!t || t->proxies == 0) {               // slot liberado OU proxy coletado pelo GC
                if (t && t->proxies == 0) gc_refs++;
                removed++;
                continue;
            }
            s->cache[w++] = s->cache[j];
        }
        s->ncache = w;
        entries += s->ncache;
    }
    for (int i = 0; i < g_nslot; i++) {                // 3) veredito: sobrou entrada invalida?
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC) continue;
        for (int j = 0; j < s->ncache; j++) if (!slotof(s->cache[j])) leak++;
    }
    // 4) v1.14: REAP — slots criados por SCRIPT que ficaram sem alca Lua (ultimo proxy coletado, o
    // finalizador marca `orphan`) sao liberados AQUI. E' o Destroy() do lado do hospedeiro: o objeto
    // do hv-1 sai da hierarquia porque o slot deixa de existir. Um slot espelhado no cliente nao pode
    // ser destruido sem injecao — isso vai ao log, nao e' fingido.
    int reaped = 0, reap_live = 0, reap_denied = 0;
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC || !s->script_owned || !s->orphan) continue;
        // v1.15: syn.protect_gui -> o reap tambem RECUSA (o pedido nomeia as duas vias: Destroy e
        // reconcile). O slot continua vivo e o fato vai ao log.
        if (s->protected_gui) {
            reap_denied++;
            g_syn_refused++;
            log("SYN_PROTECTED: gui preserved class=%s name=%s remote_ref=0x%llX (reap recusado)",
                s->cls, s->name, (unsigned long long)s->remote_ref);
            continue;
        }
        br_parent_dirty(s->parent_ref);
        if (s->live) reap_live++;
        log("SLOT_REAPED: class=%s name=%s remote_ref=0x%llX (orfao, sem alca Lua)%s", s->cls, s->name,
            (unsigned long long)s->remote_ref, s->live ? " [espelho no cliente: Destroy real exige injecao]" : "");
        s->magic = 0;
        if (g_slot_used > 0) g_slot_used--;
        reaped++;
    }
    g_reaped += reaped;
    log("CACHE_RECONCILED: removed=%d, active=%d, leak=%d (cache_entries=%d, rebuilt=%d, collected_by_gc=%d, proxies=%d, reaped=%d, reap_denied=%d)",
        removed, g_slot_used, leak, entries, rebuilt, gc_refs, g_proxies, reaped, reap_denied);

    lua_newtable(S);
    lua_pushstring(S, "removed");   lua_pushinteger(S, removed);  lua_settable(S, -3);
    lua_pushstring(S, "active");    lua_pushinteger(S, g_slot_used); lua_settable(S, -3);
    lua_pushstring(S, "leak");      lua_pushinteger(S, leak);     lua_settable(S, -3);
    lua_pushstring(S, "entries");   lua_pushinteger(S, entries);  lua_settable(S, -3);
    lua_pushstring(S, "rebuilt");   lua_pushinteger(S, rebuilt);  lua_settable(S, -3);
    lua_pushstring(S, "gc_refs");   lua_pushinteger(S, gc_refs);  lua_settable(S, -3);
    lua_pushstring(S, "proxies");   lua_pushinteger(S, g_proxies); lua_settable(S, -3);
    lua_pushstring(S, "proxy_gc");  lua_pushinteger(S, g_proxy_gc); lua_settable(S, -3);
    lua_pushstring(S, "reaped");    lua_pushinteger(S, reaped);   lua_settable(S, -3);
    lua_pushstring(S, "reap_live"); lua_pushinteger(S, reap_live); lua_settable(S, -3);
    lua_pushstring(S, "reap_denied"); lua_pushinteger(S, reap_denied); lua_settable(S, -3);
    return 1;
}

// ---------------- memoria (v2.0) ----------------
static int l_br_memory(lua_State* S) {
    api_tick();
    PmCounters pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    unsigned long long ws = 0, peak = 0;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) { ws = pmc.WorkingSetSize; peak = pmc.PeakWorkingSetSize; }
    int entries = 0;
    for (int i = 0; i < g_nslot; i++) if (g_slot[i].magic == BR_MAGIC) entries += g_slot[i].ncache;
    lua_newtable(S);
    lua_pushstring(S, "slots_capacity"); lua_pushinteger(S, BR_MAX);      lua_settable(S, -3);
    lua_pushstring(S, "slots_used");     lua_pushinteger(S, g_slot_used); lua_settable(S, -3);
    lua_pushstring(S, "slots_free");     lua_pushinteger(S, BR_MAX - g_slot_used); lua_settable(S, -3);
    lua_pushstring(S, "high_water");     lua_pushinteger(S, g_high_water); lua_settable(S, -3);
    lua_pushstring(S, "recycled");       lua_pushinteger(S, g_recycled);  lua_settable(S, -3);
    lua_pushstring(S, "created_total");  lua_pushinteger(S, g_created);   lua_settable(S, -3);
    lua_pushstring(S, "proxies");        lua_pushinteger(S, g_proxies);   lua_settable(S, -3);
    lua_pushstring(S, "proxy_gc");       lua_pushinteger(S, g_proxy_gc);  lua_settable(S, -3);
    lua_pushstring(S, "cache_entries");  lua_pushinteger(S, entries);     lua_settable(S, -3);
    lua_pushstring(S, "api_calls");      lua_pushinteger(S, g_api_calls); lua_settable(S, -3);
    lua_pushstring(S, "working_set_kb"); lua_pushnumber(S, (double)ws / 1024.0); lua_settable(S, -3);
    lua_pushstring(S, "working_set_peak_kb"); lua_pushnumber(S, (double)peak / 1024.0); lua_settable(S, -3);
    lua_pushstring(S, "slots_bytes");    lua_pushinteger(S, (int)(BR_MAX * sizeof(BrSlot))); lua_settable(S, -3);
    return 1;
}

int bridge_pump() { return g_L ? bridge_tick_impl(g_L) : 0; }

// v1.13: escrita de CFrame numa instancia viva (chamada pelo metamodelo do mod_instance, que e' quem
// recebe `part.CFrame = cf` do script). CFrame e' VALUE TYPE: o script entrega um valor, mas o engine
// guarda 12 floats contiguos no primitivo — escrevemos esses campos e LEMOS DE VOLTA para saber o que
// o motor aceitou (fisica/assembly podem reescrever no frame seguinte; o readback mede o aceite, nao
// a permanencia).
int bridge_write_live_cframe(uint64_t inst_va, const float cf[12], float* out_readback, const char** out_mode) {
    if (!is_ptr(inst_va)) return 0;
    char cls[64] = {0};
    classname_of(inst_va, cls, sizeof(cls));
    if (!_stricmp(cls, "Camera")) {                      // camera: posicao direta (sem primitivo)
        if (!mem_write(inst_va + OFF_CAM_POS, cf + 9, 12)) { g_rbfail++; if (out_mode) *out_mode = "camera"; return 0; }
        float rb[3] = {0};
        if (!mem_read(inst_va + OFF_CAM_POS, rb, 12)) { g_rbfail++; if (out_mode) *out_mode = "camera"; return 0; }
        if (out_readback) { for (int i = 0; i < 9; i++) out_readback[i] = cf[i]; for (int i = 0; i < 3; i++) out_readback[9 + i] = rb[i]; }
        if (out_mode) *out_mode = "camera";
        return (rb[0] == cf[9] && rb[1] == cf[10] && rb[2] == cf[11]) ? 1 : 0;
    }
    if (out_mode) *out_mode = "part";
    int ok = cframe_write(inst_va, 1, cf);
    if (ok && out_readback) cframe_get(inst_va, 1, out_readback);
    return ok;
}

// o tick hook tem assinatura void e o pump devolve o numero de acoes (a API Lua usa esse numero)
static void bridge_tick_void() { bridge_tick_impl(g_L); }

// ---------------- registro ----------------
// bridge_register_api: SO' as tabelas + metatable. Os waves rodam em lua_State PROPRIO e precisam da
// API; mas eles nao podem assumir o g_L nem o tick hook do host (um wave nao dirige o tick do host).
void bridge_register_api(lua_State* S) {
    luaL_newmetatable(S, "RBX.BridgeSignal");
    lua_pushcfunction(S, sig_index);   lua_setfield(S, -2, "__index");
    lua_pushstring(S, "RBXScriptSignal"); lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    luaL_newmetatable(S, "RBX.BridgeConn");
    lua_pushcfunction(S, conn_index);  lua_setfield(S, -2, "__index");
    lua_pushstring(S, "RBXScriptConnection"); lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    luaL_newmetatable(S, "RBX.BridgeInst");
    lua_pushcfunction(S, br_index);
    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, br_newindex);
    lua_setfield(S, -2, "__newindex");
    lua_pushcfunction(S, br_tostring);
    lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "Instance");
    lua_setfield(S, -2, "__type");
    lua_pop(S, 1);

    lua_getglobal(S, "hv1");
    if (!lua_istable(S, -1)) { lua_pop(S, 1); lua_newtable(S); lua_pushvalue(S, -1); lua_setglobal(S, "hv1"); }
    lua_newtable(S);
    RBX_REG(S, "create_instance", l_br_create_instance);
    RBX_REG(S, "install_factory", l_br_install_factory);
    RBX_REG(S, "get_service",     l_br_get_service);
    RBX_REG(S, "set_cframe",      l_br_set_cframe);
    RBX_REG(S, "get_cframe",      l_br_get_cframe);
    RBX_REG(S, "set_target",      l_br_set_target);
    RBX_REG(S, "bind_target",     l_br_bind_target);
    RBX_REG(S, "lock",            l_br_lock);
    RBX_REG(S, "pump",            l_br_pump);
    RBX_REG(S, "on",              l_br_on);
    RBX_REG(S, "fire",            l_br_fire);
    RBX_REG(S, "stats",           l_br_stats);
    RBX_REG(S, "pump_adaptive",   l_br_pump_adaptive);
    RBX_REG(S, "reconcile",       l_br_reconcile);
    RBX_REG(S, "memory",          l_br_memory);
    RBX_REG(S, "gc_collect",      l_br_gc_collect);
    RBX_REG(S, "rebind",          l_br_rebind);
    RBX_REG(S, "protect",         l_br_protect);
    RBX_REG(S, "protect_index",   l_br_protect_index);
    RBX_REG(S, "adopt",           l_br_adopt);
    RBX_REG(S, "playergui",       l_br_playergui);
    RBX_REG(S, "sig_connect",     l_br_sig_connect);
    RBX_REG(S, "fire_event",      l_br_fire_event);      // v1.58
    RBX_REG(S, "slots",           l_br_slots);           // v1.58: inventario autoritativo
    RBX_REG(S, "slots_render",    l_br_slots_render);    // v1.59: desenha num DC de memoria
    RBX_REG(S, "events_stats",    l_br_events_stats);    // v1.58
    lua_setfield(S, -2, "bridge");
    // v1.17: hv1.signal.set_interval(ms) / hv1.signal.stats() — o DONO do dispatcher e' a Ponte, entao a
    // configuracao mora aqui (mesmo motivo do factory/slots: um dono so' para o mesmo estado).
    lua_newtable(S);
    RBX_REG(S, "set_interval", l_br_set_interval);
    RBX_REG(S, "stats",        l_br_sig_stats);
    RBX_REG(S, "connect",      l_br_sig_connect);
    lua_setfield(S, -2, "signal");
    // v1.31: pid do processo na propria tabela hv1 — exigencia do dono: "toda medida com pid na linha".
    // Antes os baits imprimiam game.PlaceId (0 no host/bancada) no campo pid.
    lua_pushstring(S, "pid");
    lua_pushinteger(S, (lua_Integer)GetCurrentProcessId());
    lua_settable(S, -3);
    // v1.39 D4: `hv1.pid` e' o pid DESTE host; numa medicao com --attach o pid que interessa e' o do
    // ALVO. Publicar so' o do host deixa a linha "pid=30340" apontando para o processo errado (o dono
    // pede "pid por linha"). `hv1.target_pid` = pid do alvo anexado (rbx::pid()), ou o proprio host
    // quando nao ha' canal aberto — o par host/target e' explicito, sem inferencia.
    lua_pushstring(S, "target_pid");
    lua_pushinteger(S, (lua_Integer)pid());
    lua_settable(S, -3);
    lua_pop(S, 1);
}

void register_bridge(lua_State* S) {
    g_L = S;
    bridge_register_api(S);
    add_tick_hook(bridge_tick_void);   // 2o tick hook; o 1o e' o instance_pump do mod_instance
}

} // namespace rbx
